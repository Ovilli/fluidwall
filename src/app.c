// Decides when to draw what. Nothing is drawn while the fluid is at rest: the
// main loop then sleeps until the backend reports the mouse.
#include "backend.h"
#include "config.h"
#include "image.h"
#include "music.h"
#include "session.h"
#include "selftest.h"
#include "wallpaper.h"
#include <epoxy/gl.h>
#include <gio/gio.h>
#include <glib-unix.h>
#ifdef __GLIBC__
#include <malloc.h>
#endif
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MAX_OUTPUTS 16
#define CALM_AFTER  4.0f   // left alone this long, half the frames will do
#define CALM_FPS    30

FwOutput *fw_outputs[MAX_OUTPUTS];
int fw_output_count;

static char **args;
static const FwBackend *backend;
static FwEngine *engine;
static FwConfig *config;
static char *image_arg;           // image given on the command line
static int dormant, hidden = 1, active, fps;
static const char *want_restart;
static int want_reload;
static GSource *ticker;
static gint64 next_frame;
static guint reload_timer;

// ---- leaving --------------------------------------------------------------
void fw_quit(const char *why) { fprintf(stderr, "fluidwall: %s\n", why); exit(0); }
static void die(const char *why) { fprintf(stderr, "fluidwall: %s\n", why); exit(1); }

static void restart(const char *why) {
    fprintf(stderr, "fluidwall: restarting: %s\n", why);
    fw_music_stop();
    backend->close();
    // The GNOME extension must start us itself: it hands over the connection.
    if (getenv("FLUIDWALL_GNOME")) exit(0);
    execv("/proc/self/exe", args);
    die("restart failed");
}

void fw_wake(void) { g_source_set_ready_time(ticker, active ? next_frame : 0); }
void fw_start_over(const char *why) { want_restart = why; g_source_set_ready_time(ticker, 0); }

// ---- outputs and pictures -------------------------------------------------
FwOutput *fw_add_output(const char *name, int x, int y, int lw, int lh, int w, int h) {
    if (fw_output_count == MAX_OUTPUTS) return NULL;
    FwOutput *o = g_new0(FwOutput, 1);
    *o = (FwOutput){ .name = g_strdup(name), .x = x, .y = y, .lw = lw, .lh = lh, .w = w, .h = h };
    return fw_outputs[fw_output_count++] = o;
}

static void paint(FwOutput *o) {
    if (hidden || !o->sim) return;
    backend->current(o);
    fw_sim_draw(o->sim, &config->look, 0);
    backend->present(o);
}

void fw_repaint(FwOutput *o) { if (!dormant) paint(o); }

static FwPlacement placement(const FwOutput *o, const FwWallpaper *w) {
    FwPlacement p = { .fit = w->fit, .canvas_w = o->w, .canvas_h = o->h };
    memcpy(p.background, w->background, sizeof p.background);
    if (w->fit == FW_SPAN) {
        int x0 = o->x, y0 = o->y, x1 = 0, y1 = 0;
        for (int i = 0; i < fw_output_count; i++) {
            const FwOutput *a = fw_outputs[i];
            x0 = MIN(x0, a->x); y0 = MIN(y0, a->y);
            x1 = MAX(x1, a->x + a->lw); y1 = MAX(y1, a->y + a->lh);
        }
        float s = (float)o->w / o->lw, cw = x1 - x0, ch = y1 - y0;
        p.canvas_w = cw * s;
        p.canvas_h = ch * s;
        p.rect[0] = (o->x - x0) / cw; p.rect[1] = (o->y - y0) / ch;
        p.rect[2] = o->lw / cw;       p.rect[3] = o->lh / ch;
    }
    return p;
}

// Loads what each output should show. If any picture is unusable the windows
// are hidden, so that the desktop's own wallpaper is visible instead.
static int load_pictures(void) {
    FwPicture *pics[MAX_OUTPUTS] = { 0 };
    FwPlacement places[MAX_OUTPUTS];
    FwWallpaper walls[MAX_OUTPUTS];
    int ok = 1;
    GLint max_side;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_side);
    for (int i = 0; i < fw_output_count; i++) {
        fw_wallpaper_get(config, image_arg, fw_outputs[i]->name, &walls[i]);
        places[i] = placement(fw_outputs[i], &walls[i]);
    }
    for (int i = 0; i < fw_output_count && ok; i++) {
        if (pics[i]) continue;
        if (!walls[i].path) { fprintf(stderr, "fluidwall: no wallpaper image is set\n"); ok = 0; break; }
        // Outputs with the same file share one texture, sized for the largest of them.
        FwPlacement big = places[i];
        for (int j = i + 1; j < fw_output_count; j++)
            if (!g_strcmp0(walls[i].path, walls[j].path)) {
                big.canvas_w = fmaxf(big.canvas_w, places[j].canvas_w);
                big.canvas_h = fmaxf(big.canvas_h, places[j].canvas_h);
            }
        GError *err = NULL;
        int fw, fh;
        GdkPixbuf *pb = fw_image_load(walls[i].path, &big, max_side, &fw, &fh, &err);
        if (!pb) {
            fprintf(stderr, "fluidwall: cannot use wallpaper: %s\n", err->message);
            g_error_free(err);
            ok = 0;
            break;
        }
        pics[i] = fw_picture_new(gdk_pixbuf_read_pixels(pb), gdk_pixbuf_get_width(pb), gdk_pixbuf_get_height(pb),
                                 gdk_pixbuf_get_rowstride(pb), gdk_pixbuf_get_n_channels(pb), fw, fh);
        g_object_unref(pb);
        fprintf(stderr, "fluidwall: %s shows %s\n", fw_outputs[i]->name, walls[i].path);
        for (int j = i + 1; j < fw_output_count; j++)
            if (!g_strcmp0(walls[i].path, walls[j].path)) {
                pics[j] = fw_picture_ref(pics[i]);
                fprintf(stderr, "fluidwall: %s shows the same\n", fw_outputs[j]->name);
            }
    }
#ifdef __GLIBC__
    malloc_trim(0);   // give back what decoding the pictures took
#endif
    for (int i = 0; i < fw_output_count; i++) {
        if (ok) fw_sim_show(fw_outputs[i]->sim, pics[i], &places[i], hidden ? 0 : config->fade);
        else fw_sim_reset(fw_outputs[i]->sim);
        fw_picture_unref(pics[i]);
        fw_wallpaper_clear(&walls[i]);
    }
    return ok;
}

static void refresh(void) {
    int ok = load_pictures();
    for (int i = 0; i < fw_output_count; i++) backend->show(fw_outputs[i], ok);
    hidden = !ok;
    for (int i = 0; i < fw_output_count; i++) paint(fw_outputs[i]);
    active = ok;   // one round of the ticker picks up fades
    next_frame = 0;
}

static void new_sim(FwOutput *o) {
    backend->current(o);
    fw_sim_free(o->sim);
    o->sim = fw_sim_new(engine, o->w, o->h, config->detail);
}

void fw_resized(FwOutput *o) {
    if (!o->sim) return;
    new_sim(o);
    want_reload = 1;
    fw_wake();
}

// ---- drawing --------------------------------------------------------------
static gboolean tick(gpointer u) {
    (void)u;
    g_source_set_ready_time(ticker, -1);
    if (dormant) return G_SOURCE_CONTINUE;
    if (want_restart) restart(want_restart);
    if (want_reload) { want_reload = 0; refresh(); }

    FwPointer p = { 0 };
    backend->pointer(&p);
    if (hidden) {
        if (p.moved) g_usleep(50000);
        return G_SOURCE_CONTINUE;
    }
    // A frame may have been skipped because its output was busy: still going then.
    for (int i = 0; i < fw_output_count; i++) if (fw_sim_moving(fw_outputs[i]->sim)) active = 1;
    if (!active) {
        if (!p.over) {   // the cursor is over an app: look again only now and then
            if (p.moved) g_usleep(50000);
            return G_SOURCE_CONTINUE;
        }
        fps = fw_on_battery() ? config->fps_battery : config->fps;
        next_frame = 0;
    }
    float quiet = INFINITY;
    for (int i = 0; i < fw_output_count; i++)
        if (fw_sim_moving(fw_outputs[i]->sim)) quiet = fminf(quiet, fw_sim_quiet(fw_outputs[i]->sim));
    int rate = active && !p.over && quiet > CALM_AFTER ? MIN(fps, CALM_FPS) : fps;
    // Real time, so a slow GPU drops frames instead of flowing in slow motion;
    // bounded, because the solver gets coarse with long steps.
    static gint64 last;
    gint64 start = g_get_monotonic_time();
    float dt = CLAMP((start - last) / 1e6f, .5f / rate, MAX(1.f / rate, .05f));
    if (!active) dt = 1.f / rate;
    last = start;

    int waiting = 0;
    active = 0;
    for (int i = 0; i < fw_output_count; i++) {
        FwOutput *o = fw_outputs[i];
        float path[4];
        int stir = 0;
        if (p.over == o) {
            stir = o->has_prev && (p.x != o->px || p.y != o->py);
            memcpy(path, (float[4]){ o->px, o->py, p.x, p.y }, sizeof path);
            o->px = p.x; o->py = p.y; o->has_prev = 1;
            if (p.clicked) fw_sim_click(o->sim, p.x, p.y, config->look.click);
        } else if (p.moved) {
            o->has_prev = 0;
        }
        if (!stir && !fw_sim_moving(o->sim)) continue;
        if (!backend->ready(o)) { waiting = 1; continue; }   // invisible or busy; it will wake us
        backend->current(o);
        fw_sim_step(o->sim, &config->look, stir ? path : NULL, dt);
        paint(o);
        if (fw_sim_moving(o->sim)) active = 1;
    }
    // Keep following the cursor for a moment so that a stroke is not cut short.
    static int linger;
    linger = p.over && p.moved ? 10 : linger - 1;
    if (!waiting && linger > 0) active = 1;

    static unsigned frame;
    if (++frame % 60 == 0 && epoxy_gl_version() >= 45 && glGetGraphicsResetStatus() != GL_NO_ERROR) {
        g_usleep(2000000);
        restart("the GPU was reset");
    }
    if (active) {
        gint64 now = g_get_monotonic_time();
        next_frame += 1000000 / rate;
        if (next_frame < now) next_frame = now;   // late: do not try to catch up
        g_source_set_ready_time(ticker, next_frame);
    }
    return G_SOURCE_CONTINUE;
}

static gboolean dispatch(GSource *s, GSourceFunc f, gpointer u) { (void)s; return f(u); }

// ---- events ---------------------------------------------------------------
static void beat(float strength) {
    if (dormant || hidden) return;
    for (int i = 0; i < fw_output_count; i++) {
        FwOutput *o = fw_outputs[i];
        if (backend->covered(o)) continue;
        float x = (float)g_random_double_range(.1, .9) * o->w / o->h, y = (float)g_random_double_range(.1, .9);
        fw_sim_click(o->sim, x, y, strength * config->music_level * .5f);
        if (!active) { active = 1; next_frame = 0; fps = fw_on_battery() ? config->fps_battery : config->fps; }
    }
    fw_wake();
}

static void music(int on) { if (on) fw_music_start(beat); else fw_music_stop(); }

static void set_dormant(int on) {
    dormant = on;
    if (!backend) return;   // still starting up
    backend->listen(!on);
    music(!on && config->music);
    if (on) return;
    for (int i = 0; i < fw_output_count; i++) {
        backend->current(fw_outputs[i]);
        fw_sim_reset(fw_outputs[i]->sim);
        fw_outputs[i]->has_prev = 0;
        paint(fw_outputs[i]);
    }
    active = 0;
    fw_wake();
}

static void resumed(void) { fw_start_over("resumed from sleep"); }   // GPU memory may be garbage now

static gboolean reload(gpointer u) {
    (void)u;
    reload_timer = 0;
    FwConfig *old = config;
    char *path = fw_config_path();
    config = fw_config_load(path);
    g_free(path);
    if (config->detail != old->detail)
        for (int i = 0; i < fw_output_count; i++) new_sim(fw_outputs[i]);
    // Sliders only need the new numbers; pictures are reloaded if they differ.
    int same = config->detail == old->detail && fw_wallpaper_same(old, config);
    fw_config_free(old);
    music(!dormant && config->music);
    fps = fw_on_battery() ? config->fps_battery : config->fps;
    if (!same) want_reload = 1;
    fw_wake();
    return G_SOURCE_REMOVE;
}
static void reload_soon(void) {   // several keys usually change together
    if (reload_timer) g_source_remove(reload_timer);
    reload_timer = g_timeout_add(200, reload, NULL);
}
static void desktop_changed(void) { want_reload = 1; reload_soon(); }

static gboolean on_hup(gpointer u) { (void)u; fw_start_over("SIGHUP"); return G_SOURCE_CONTINUE; }

static void usage(void) {
    puts("Usage: fluidwall [IMAGE]           use IMAGE instead of the desktop's wallpaper\n"
         "       fluidwall --test [DIR]      check the fluid without a screen, writing pictures to DIR\n"
         "       fluidwall --show-config     print the settings in effect\n"
         "       fluidwall --version\n\n"
         "Settings: ~/.config/fluidwall/config.ini, or run fluidwall-settings.\n"
         "SIGHUP starts it over. FLUIDWALL_SOFTWARE=1 allows rendering on the CPU.");
    exit(0);
}

int main(int argc, char **argv) {
    args = argv;
    if (argc > 1 && (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h"))) usage();
    if (argc > 1 && !strcmp(argv[1], "--version")) { puts("fluidwall " VERSION); return 0; }
    // Sleep instead of spinning inside the NVIDIA driver.
    g_setenv("__GL_YIELD", "USLEEP", FALSE);
    g_setenv("__GL_THREADED_OPTIMIZATIONS", "0", FALSE);
    if (argc > 1 && !strcmp(argv[1], "--test")) return fw_selftest(argc > 2 ? argv[2] : NULL);
    if (argc > 1 && !strcmp(argv[1], "--show-config")) {
        char *p = fw_config_path();
        fw_config_print(fw_config_load(p));
        return 0;
    }
    if (argc > 1) image_arg = g_canonicalize_filename(argv[1], NULL);

    static GSourceFuncs funcs = { .dispatch = dispatch };
    ticker = g_source_new(&funcs, sizeof(GSource));
    g_source_set_callback(ticker, tick, NULL, NULL);
    g_source_attach(ticker, NULL);
    g_unix_signal_add(SIGHUP, on_hup, NULL);

    // Listen for changes before reading the state, so none is missed in between.
    char *path = fw_config_path();
    GFile *file = g_file_new_for_path(path);
    GFileMonitor *monitor = g_file_monitor_file(file, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL);
    if (monitor) g_signal_connect(monitor, "changed", G_CALLBACK(reload_soon), NULL);
    fw_wallpaper_watch(desktop_changed);
    config = fw_config_load(path);
    g_free(path);

    static const FwSessionEvents events = { set_dormant, resumed };
    dormant = fw_session_watch(&events);
    while (dormant) g_main_context_iteration(NULL, TRUE);   // create no windows behind a lock screen
    want_restart = NULL;

    const char *why = NULL, *wanted = getenv("FLUIDWALL_BACKEND");
    const FwBackend *all[] = { &fw_wayland, &fw_x11 };
    // Plasma draws its own desktop window over ours.
    const char *desktop = getenv("XDG_CURRENT_DESKTOP");
    if (!wanted && desktop && strstr(desktop, "KDE"))
        fw_quit("on KDE Plasma, choose \"Fluid\" in the desktop wallpaper settings instead");
    for (int i = 0; i < 2 && !backend && !why; i++)
        if ((!wanted || !strcmp(wanted, all[i]->name)) && all[i]->open(&why)) backend = all[i];
    if (why) die(why);
    if (!backend) die("no Wayland or X11 display");
    const char *gpu = (const char *)glGetString(GL_RENDERER);
    // With a broken GPU driver Mesa renders on the CPU, which is far too heavy.
    if (gpu && (strstr(gpu, "llvmpipe") || strstr(gpu, "softpipe")) && !getenv("FLUIDWALL_SOFTWARE"))
        fw_quit("no GPU acceleration, leaving the normal wallpaper alone");
    char *error = NULL;
    if (!(engine = fw_engine_new(&error))) fw_quit(error);
    fprintf(stderr, "fluidwall: %s, %d output(s), %s\n", backend->name, fw_output_count, gpu ? gpu : "?");

    for (int i = 0; i < fw_output_count; i++) new_sim(fw_outputs[i]);
    fps = fw_on_battery() ? config->fps_battery : config->fps;
    refresh();
    if (hidden && image_arg) die("nothing to show");
    backend->listen(!dormant);
    music(!dormant && config->music);
    fw_wake();
    for (;;) g_main_context_iteration(NULL, TRUE);
}
