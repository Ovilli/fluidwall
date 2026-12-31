// Wayland, in two ways:
//  - compositors with wlr-layer-shell (Sway, Hyprland, niri, ...): a surface on
//    the background layer of every output, which also receives the mouse;
//  - GNOME: started by our shell extension, which puts our ordinary windows
//    behind everything and reports the mouse on stdin. FLUIDWALL_GNOME then
//    lists the monitors as "index:x:y:width:height:scale;...".
#include "backend.h"
#include "egl.h"
#include "fractional-scale-v1-client-protocol.h"
#include "viewporter-client-protocol.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"
#include <epoxy/gl.h>
#include <glib-unix.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wayland-client.h>
#include <wayland-cursor.h>
#include <wayland-egl.h>

typedef struct { struct wl_output *out; uint32_t id; char *name; int x, y, scale; } Head;
typedef struct {
    FwOutput *o;
    Head *head;
    int index;                      // GNOME monitor index
    struct wl_surface *surface;     // NULL while hidden
    struct zwlr_layer_surface_v1 *layer;
    struct xdg_surface *xdg;
    struct xdg_toplevel *top;
    struct wp_viewport *view;
    struct wp_fractional_scale_v1 *frac;
    struct wl_egl_window *win;
    EGLSurface egl;
    struct wl_callback *frame;      // pending: the last frame is not on screen yet
    double scale;
    int configured;
} Surface;

#define MAX_HEADS 16
static struct wl_display *dpy;
static struct wl_registry *registry;
static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct wl_seat *seat;
static struct wl_pointer *mouse;
static struct wl_touch *touch;
static struct xdg_wm_base *wm;
static struct zwlr_layer_shell_v1 *layers;
static struct wp_viewporter *viewporter;
static struct wp_fractional_scale_manager_v1 *scaler;
static struct wl_surface *cursor;
static Head heads[MAX_HEADS];
static int head_count, started;
static const char *gnome;
static EGLDisplay edpy;
static EGLContext ctx;
static EGLConfig config;
static FwPointer state;             // collected since the last look
static guint layout_timer;

// ---- outputs --------------------------------------------------------------
static gboolean outputs_due(gpointer u) { (void)u; fw_start_over("outputs changed"); return G_SOURCE_REMOVE; }
static void outputs_changed(void) {
    if (!started) return;
    if (layout_timer) g_source_remove(layout_timer);
    layout_timer = g_timeout_add(1000, outputs_due, NULL);
}

static void out_geometry(void *d, struct wl_output *w, int32_t x, int32_t y, int32_t pw, int32_t ph, int32_t sub,
                         const char *make, const char *model, int32_t transform) {
    (void)w; (void)pw; (void)ph; (void)sub; (void)make; (void)model; (void)transform;
    ((Head *)d)->x = x;
    ((Head *)d)->y = y;
}
static void out_mode(void *d, struct wl_output *w, uint32_t f, int32_t x, int32_t y, int32_t r) { (void)d; (void)w; (void)f; (void)x; (void)y; (void)r; }
static void out_done(void *d, struct wl_output *w) { (void)d; (void)w; }
static void out_scale(void *d, struct wl_output *w, int32_t s) { (void)w; ((Head *)d)->scale = s; }
static void out_name(void *d, struct wl_output *w, const char *n) { (void)w; Head *h = d; g_free(h->name); h->name = g_strdup(n); }
static void out_description(void *d, struct wl_output *w, const char *n) { (void)d; (void)w; (void)n; }
static const struct wl_output_listener output_events = { out_geometry, out_mode, out_done, out_scale, out_name, out_description };

static const struct wl_seat_listener seat_events;
static void ping(void *d, struct xdg_wm_base *b, uint32_t serial) { (void)d; xdg_wm_base_pong(b, serial); }
static const struct xdg_wm_base_listener wm_events = { ping };

static void global(void *d, struct wl_registry *r, uint32_t id, const char *i, uint32_t v) {
    (void)d;
#define IS(x) !strcmp(i, x##_interface.name)
    if (IS(wl_compositor)) compositor = wl_registry_bind(r, id, &wl_compositor_interface, MIN(v, 4));
    else if (IS(wl_shm)) shm = wl_registry_bind(r, id, &wl_shm_interface, 1);
    else if (IS(wl_seat) && !seat) {
        seat = wl_registry_bind(r, id, &wl_seat_interface, 1);
        wl_seat_add_listener(seat, &seat_events, NULL);   // at once: it is announced only once
    }
    else if (IS(xdg_wm_base)) {
        wm = wl_registry_bind(r, id, &xdg_wm_base_interface, 1);
        xdg_wm_base_add_listener(wm, &wm_events, NULL);
    } else if (IS(zwlr_layer_shell_v1)) layers = wl_registry_bind(r, id, &zwlr_layer_shell_v1_interface, 1);
    else if (IS(wp_viewporter)) viewporter = wl_registry_bind(r, id, &wp_viewporter_interface, 1);
    else if (IS(wp_fractional_scale_manager_v1)) scaler = wl_registry_bind(r, id, &wp_fractional_scale_manager_v1_interface, 1);
    else if (IS(wl_output)) {
        outputs_changed();
        if (started || head_count == MAX_HEADS) return;
        Head *h = &heads[head_count++];
        *h = (Head){ .id = id, .scale = 1, .out = wl_registry_bind(r, id, &wl_output_interface, MIN(v, 4)) };
        wl_output_add_listener(h->out, &output_events, h);
    }
}
static void global_gone(void *d, struct wl_registry *r, uint32_t id) {
    (void)d; (void)r;
    for (int i = 0; i < head_count; i++) if (heads[i].id == id) outputs_changed();
}
static const struct wl_registry_listener registry_events = { global, global_gone };

// ---- surfaces -------------------------------------------------------------
static void apply_size(Surface *s) {
    FwOutput *o = s->o;
    int w = MAX(1, (int)lround(o->lw * s->scale)), h = MAX(1, (int)lround(o->lh * s->scale));
    if (s->view) wp_viewport_set_destination(s->view, o->lw, o->lh);
    if (s->win) wl_egl_window_resize(s->win, w, h, 0, 0);
    if (w == o->w && h == o->h) return;
    o->w = w;
    o->h = h;
    fw_resized(o);
}

static void layer_configure(void *d, struct zwlr_layer_surface_v1 *l, uint32_t serial, uint32_t w, uint32_t h) {
    Surface *s = d;
    zwlr_layer_surface_v1_ack_configure(l, serial);
    if (w && h) { s->o->lw = w; s->o->lh = h; }
    s->configured = 1;
    apply_size(s);
}
static void layer_closed(void *d, struct zwlr_layer_surface_v1 *l) { (void)d; (void)l; outputs_changed(); }
static const struct zwlr_layer_surface_v1_listener layer_events = { layer_configure, layer_closed };

static void xdg_configure(void *d, struct xdg_surface *x, uint32_t serial) { xdg_surface_ack_configure(x, serial); ((Surface *)d)->configured = 1; }
static const struct xdg_surface_listener xdg_events = { xdg_configure };
// The extension places the window; its size is the monitor's whatever is suggested here.
static void top_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *a) { (void)d; (void)t; (void)w; (void)h; (void)a; }
static void top_close(void *d, struct xdg_toplevel *t) { (void)d; (void)t; }
static const struct xdg_toplevel_listener top_events = { .configure = top_configure, .close = top_close };

static void preferred_scale(void *d, struct wp_fractional_scale_v1 *f, uint32_t n) {
    (void)f;
    ((Surface *)d)->scale = n / 120.0;
    apply_size(d);
}
static const struct wp_fractional_scale_v1_listener scale_events = { preferred_scale };

static void hide(Surface *s) {
    if (!s->surface) return;
    eglMakeCurrent(edpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx);
    if (s->frame) wl_callback_destroy(s->frame);
    if (s->egl) eglDestroySurface(edpy, s->egl);
    if (s->win) wl_egl_window_destroy(s->win);
    if (s->frac) wp_fractional_scale_v1_destroy(s->frac);
    if (s->view) wp_viewport_destroy(s->view);
    if (s->layer) zwlr_layer_surface_v1_destroy(s->layer);
    if (s->top) xdg_toplevel_destroy(s->top);
    if (s->xdg) xdg_surface_destroy(s->xdg);
    wl_surface_destroy(s->surface);
    *s = (Surface){ .o = s->o, .head = s->head, .index = s->index, .scale = s->scale };
    wl_display_flush(dpy);
}

static void unhide(Surface *s) {
    if (s->surface) return;
    s->surface = wl_compositor_create_surface(compositor);
    wl_surface_set_user_data(s->surface, s);
    if (viewporter && scaler) {
        s->view = wp_viewporter_get_viewport(viewporter, s->surface);
        s->frac = wp_fractional_scale_manager_v1_get_fractional_scale(scaler, s->surface);
        wp_fractional_scale_v1_add_listener(s->frac, &scale_events, s);
    } else {
        wl_surface_set_buffer_scale(s->surface, (int)ceil(s->scale));
        s->scale = ceil(s->scale);
    }
    if (gnome) {   // the extension passes the mouse on; clicks must reach the desktop
        struct wl_region *none = wl_compositor_create_region(compositor);
        wl_surface_set_input_region(s->surface, none);
        wl_region_destroy(none);
        s->xdg = xdg_wm_base_get_xdg_surface(wm, s->surface);
        xdg_surface_add_listener(s->xdg, &xdg_events, s);
        s->top = xdg_surface_get_toplevel(s->xdg);
        xdg_toplevel_add_listener(s->top, &top_events, s);
        char title[32];
        snprintf(title, sizeof title, "fluidwall:%d", s->index);
        xdg_toplevel_set_title(s->top, title);
        xdg_toplevel_set_app_id(s->top, "fluidwall");
    } else {
        s->layer = zwlr_layer_shell_v1_get_layer_surface(layers, s->surface, s->head->out,
                                                         ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND, "wallpaper");
        zwlr_layer_surface_v1_set_anchor(s->layer, 15);
        zwlr_layer_surface_v1_set_exclusive_zone(s->layer, -1);
        zwlr_layer_surface_v1_add_listener(s->layer, &layer_events, s);
    }
    wl_surface_commit(s->surface);
    while (!s->configured && wl_display_roundtrip(dpy) >= 0) {}
    if (!s->configured) { fprintf(stderr, "fluidwall: the compositor went away\n"); exit(1); }
    struct wl_region *all = wl_compositor_create_region(compositor);
    wl_region_add(all, 0, 0, s->o->lw, s->o->lh);
    wl_surface_set_opaque_region(s->surface, all);
    wl_region_destroy(all);
    apply_size(s);
    s->win = wl_egl_window_create(s->surface, s->o->w, s->o->h);
    s->egl = eglCreateWindowSurface(edpy, config, (EGLNativeWindowType)s->win, NULL);
    eglMakeCurrent(edpy, s->egl, s->egl, ctx);
    eglSwapInterval(edpy, 0);   // app.c has its own timer, frame callbacks say when we are visible
}

static void show(FwOutput *o, int visible) { if (visible) unhide(o->window); else hide(o->window); }
static void current(FwOutput *o) {
    Surface *s = o->window;
    eglMakeCurrent(edpy, s->egl ? s->egl : EGL_NO_SURFACE, s->egl ? s->egl : EGL_NO_SURFACE, ctx);
}

static void frame_done(void *d, struct wl_callback *c, uint32_t t) {
    (void)t;
    wl_callback_destroy(c);
    ((Surface *)d)->frame = NULL;
    fw_wake();
}
static const struct wl_callback_listener frame_events = { frame_done };
static void present(FwOutput *o) {
    Surface *s = o->window;
    if (!s->egl) return;
    if (!s->frame) {
        s->frame = wl_surface_frame(s->surface);
        wl_callback_add_listener(s->frame, &frame_events, s);
    }
    eglSwapBuffers(edpy, s->egl);
    wl_display_flush(dpy);
}
static int ready(FwOutput *o) { return !((Surface *)o->window)->frame; }

// ---- mouse ----------------------------------------------------------------
static FwOutput *under;
static void at(double x, double y) {   // surface coordinates of `under`
    state.moved = 1;
    if ((state.over = under)) {
        state.x = (float)(x / under->lh);
        state.y = (float)(1 - y / under->lh);
    }
    fw_wake();
}
static void ptr_enter(void *d, struct wl_pointer *p, uint32_t serial, struct wl_surface *w, wl_fixed_t x, wl_fixed_t y) {
    (void)d;
    Surface *s = w ? wl_surface_get_user_data(w) : NULL;
    under = s ? s->o : NULL;
    if (!cursor && shm) {
        const char *size = getenv("XCURSOR_SIZE");
        struct wl_cursor_theme *t = wl_cursor_theme_load(getenv("XCURSOR_THEME"), size ? atoi(size) : 24, shm);
        struct wl_cursor *c = t ? wl_cursor_theme_get_cursor(t, "default") : NULL;
        if (t && !c) c = wl_cursor_theme_get_cursor(t, "left_ptr");
        if (c) {
            cursor = wl_compositor_create_surface(compositor);
            wl_surface_attach(cursor, wl_cursor_image_get_buffer(c->images[0]), 0, 0);
            wl_surface_damage(cursor, 0, 0, 512, 512);
            wl_surface_commit(cursor);
            wl_surface_set_user_data(cursor, NULL);
            wl_pointer_set_cursor(p, serial, cursor, c->images[0]->hotspot_x, c->images[0]->hotspot_y);
        }
    } else if (cursor) wl_pointer_set_cursor(p, serial, cursor, 0, 0);
    at(wl_fixed_to_double(x), wl_fixed_to_double(y));
}
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t serial, struct wl_surface *w) {
    (void)d; (void)p; (void)serial; (void)w;
    under = NULL;
    at(0, 0);
}
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
    (void)d; (void)p; (void)t;
    at(wl_fixed_to_double(x), wl_fixed_to_double(y));
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t b, uint32_t pressed) {
    (void)d; (void)p; (void)serial; (void)t;
    if (!pressed || b < 0x110 || b > 0x112 || !under) return;
    state.moved = state.clicked = 1;
    state.over = under;
    if (under->has_prev && !state.x && !state.y) { state.x = under->px; state.y = under->py; }
    fw_wake();
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) { (void)d; (void)p; (void)t; (void)a; (void)v; }
static const struct wl_pointer_listener pointer_events = { .enter = ptr_enter, .leave = ptr_leave, .motion = ptr_motion,
                                                           .button = ptr_button, .axis = ptr_axis };

// ---- touch ----------------------------------------------------------------
static FwOutput *touched[16];   // where each finger went down
static void finger(int id, double x, double y) {
    FwOutput *o = id >= 0 && id < 16 ? touched[id] : NULL;
    if (o) fw_finger(id, o, (float)(x / o->lh), (float)(1 - y / o->lh));
}
static void touch_down(void *d, struct wl_touch *t, uint32_t serial, uint32_t ms, struct wl_surface *w, int32_t id,
                       wl_fixed_t x, wl_fixed_t y) {
    (void)d; (void)t; (void)serial; (void)ms;
    Surface *s = w ? wl_surface_get_user_data(w) : NULL;
    if (s && id >= 0 && id < 16) touched[id] = s->o;
    finger(id, wl_fixed_to_double(x), wl_fixed_to_double(y));
}
static void touch_up(void *d, struct wl_touch *t, uint32_t serial, uint32_t ms, int32_t id) {
    (void)d; (void)t; (void)serial; (void)ms;
    if (id >= 0 && id < 16) touched[id] = NULL;
    fw_finger(id, NULL, 0, 0);
}
static void touch_motion(void *d, struct wl_touch *t, uint32_t ms, int32_t id, wl_fixed_t x, wl_fixed_t y) {
    (void)d; (void)t; (void)ms;
    finger(id, wl_fixed_to_double(x), wl_fixed_to_double(y));
}
static void touch_frame(void *d, struct wl_touch *t) { (void)d; (void)t; }
static void touch_cancel(void *d, struct wl_touch *t) { for (int i = 0; i < 16; i++) touch_up(d, t, 0, 0, i); }
static const struct wl_touch_listener touch_events = { .down = touch_down, .up = touch_up, .motion = touch_motion,
                                                       .frame = touch_frame, .cancel = touch_cancel };

static uint32_t seat_caps;
static int listening;
static void update_mouse(void) {
    int want = listening && (seat_caps & WL_SEAT_CAPABILITY_POINTER) && !gnome;
    if (want && !mouse) {
        mouse = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(mouse, &pointer_events, NULL);
    } else if (!want && mouse) {
        wl_pointer_destroy(mouse);
        mouse = NULL;
        under = NULL;
    }
    want = listening && (seat_caps & WL_SEAT_CAPABILITY_TOUCH) && !gnome;
    if (want && !touch) {
        touch = wl_seat_get_touch(seat);
        wl_touch_add_listener(touch, &touch_events, NULL);
    } else if (!want && touch) {
        touch_cancel(NULL, touch);
        wl_touch_destroy(touch);
        touch = NULL;
    }
    wl_display_flush(dpy);
}
static void seat_has(void *d, struct wl_seat *s, uint32_t caps) { (void)d; (void)s; seat_caps = caps; update_mouse(); }
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_events = { seat_has, seat_name };

static void listen_wayland(int on) {
    listening = on;
    memset(&state, 0, sizeof state);
    update_mouse();
}

static void pointer(FwPointer *p) {
    *p = state;
    state.moved = state.clicked = 0;
    state.over = NULL;
}

// From the GNOME extension: "m index x y", "c index x y" or "l" (left the wallpaper);
// for touch "t finger index x y" and "e finger" (lifted); for a window being dragged
// "w id x y width height" in the desktop layout and "x id" (let go).
static gboolean on_stdin(gint fd, GIOCondition c, gpointer u) {
    (void)c; (void)u;
    static char buf[4096];
    static size_t have;
    ssize_t n = read(fd, buf + have, sizeof buf - 1 - have);
    if (n <= 0) fw_quit("the GNOME extension stopped");
    have += n;
    buf[have] = 0;
    char *line = buf, *end;
    for (; (end = strchr(line, '\n')); line = end + 1) {
        *end = 0;
        int i;
        double x, y;
        char kind;
        if (!listening) continue;
        int id;
        if (sscanf(line, "t %d %d %lf %lf", &id, &i, &x, &y) == 4) {
            for (int k = 0; k < fw_output_count; k++)
                if (((Surface *)fw_outputs[k]->window)->index == i && id >= 0 && id < 16) touched[id] = fw_outputs[k];
            finger(id, x, y);
            continue;
        }
        unsigned long win;
        double w, h;
        if (sscanf(line, "w %lu %lf %lf %lf %lf", &win, &x, &y, &w, &h) == 5) { fw_window(win, x, y, w, h); continue; }
        if (sscanf(line, "x %lu", &win) == 1) { fw_window_gone(win); continue; }
        if (sscanf(line, "e %d", &id) == 1) { touch_up(NULL, NULL, 0, 0, id); continue; }
        under = NULL;
        if (sscanf(line, "%c %d %lf %lf", &kind, &i, &x, &y) == 4)
            for (int k = 0; k < fw_output_count; k++)
                if (((Surface *)fw_outputs[k]->window)->index == i) under = fw_outputs[k];
        if (under && kind == 'c') state.clicked = 1;
        at(under ? x : 0, under ? y : 0);
    }
    have = strlen(line);
    if (have == sizeof buf - 1) have = 0;   // not our extension
    memmove(buf, line, have);
    return G_SOURCE_CONTINUE;
}

// ---- main loop ------------------------------------------------------------
typedef struct { GSource base; gpointer fd; int reading; } Source;
static gboolean src_prepare(GSource *g, gint *timeout) {
    Source *s = (Source *)g;
    *timeout = -1;
    if (s->reading) return FALSE;
    if (wl_display_prepare_read(dpy)) return TRUE;   // events are already waiting
    s->reading = 1;
    wl_display_flush(dpy);
    return FALSE;
}
static gboolean src_check(GSource *g) {
    Source *s = (Source *)g;
    GIOCondition c = g_source_query_unix_fd(g, s->fd);
    if (s->reading) {
        if (c & G_IO_IN) wl_display_read_events(dpy);
        else wl_display_cancel_read(dpy);
        s->reading = 0;
    }
    return c != 0;
}
static gboolean src_dispatch(GSource *g, GSourceFunc f, gpointer u) {
    (void)f; (void)u;
    GIOCondition c = g_source_query_unix_fd(g, ((Source *)g)->fd);
    if (wl_display_dispatch_pending(dpy) < 0 || (c & (G_IO_HUP | G_IO_ERR))) {
        fprintf(stderr, "fluidwall: the compositor went away\n");
        exit(1);
    }
    return G_SOURCE_CONTINUE;
}
static GSourceFuncs src_funcs = { .prepare = src_prepare, .check = src_check, .dispatch = src_dispatch };

static void add(Head *h, int index, int x, int y, int w, int hgt, double scale) {
    FwOutput *o = fw_add_output(h && h->name ? h->name : "", x, y, w, hgt, (int)lround(w * scale), (int)lround(hgt * scale));
    if (!o) return;
    Surface *s = g_new0(Surface, 1);
    *s = (Surface){ .o = o, .head = h, .index = index, .scale = scale };
    o->window = s;
}

static int open_wayland(const char **why) {
    gnome = getenv("FLUIDWALL_GNOME");
    if (!(dpy = wl_display_connect(NULL))) return 0;
    registry = wl_display_get_registry(dpy);
    wl_registry_add_listener(registry, &registry_events, NULL);
    wl_display_roundtrip(dpy);
    wl_display_roundtrip(dpy);
    if (gnome ? !wm : !layers)   // never fall back to X11 windows on top of a Wayland desktop
        fw_quit("this Wayland desktop has no layer shell; on GNOME enable the Fluidwall extension instead");
    if (!compositor) { *why = "the compositor is unusable"; return 0; }
    if (!(edpy = fw_egl_display(EGL_PLATFORM_WAYLAND_KHR, dpy)) ||
        !(ctx = fw_egl_context(edpy, EGL_WINDOW_BIT, &config)) ||
        !eglMakeCurrent(edpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx))
        fw_quit("OpenGL 4.3 is not available, leaving the normal wallpaper alone");

    if (gnome) {
        char **list = g_strsplit(gnome, ";", 0);
        for (char **m = list; *m; m++) {
            int i, x, y, w, h;
            double scale;
            if (sscanf(*m, "%d:%d:%d:%d:%d:%lf", &i, &x, &y, &w, &h, &scale) != 6 || w < 1 || h < 1) continue;
            Head *head = NULL;
            for (int k = 0; k < head_count; k++) if (heads[k].x == x && heads[k].y == y) head = &heads[k];
            add(head, i, x, y, w, h, scale);
        }
        g_strfreev(list);
        g_unix_fd_add(0, G_IO_IN | G_IO_HUP, on_stdin, NULL);
    } else {
        // The real size only comes with a mapped surface, so create them now.
        for (int i = 0; i < head_count; i++) {
            add(&heads[i], i, heads[i].x, heads[i].y, 1, 1, heads[i].scale);
            unhide(fw_outputs[i]->window);
        }
        if (!head_count) { started = 1; while (!layout_timer) wl_display_dispatch(dpy); }
    }
    if (!fw_output_count) { *why = "no outputs"; return 0; }
    started = 1;
    Source *s = (Source *)g_source_new(&src_funcs, sizeof(Source));
    s->fd = g_source_add_unix_fd(&s->base, wl_display_get_fd(dpy), G_IO_IN | G_IO_HUP | G_IO_ERR);
    g_source_attach(&s->base, NULL);
    return 1;
}

static void close_wayland(void) { eglTerminate(edpy); wl_display_disconnect(dpy); }
static int covered(FwOutput *o) { return !ready(o); }   // frame callbacks stop while invisible

const FwBackend fw_wayland = { "wayland", open_wayland, close_wayland, show, current, present, ready, covered,
                               listen_wayland, pointer };
