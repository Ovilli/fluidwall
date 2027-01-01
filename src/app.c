// Decides when to draw what. Nothing is drawn while the fluid is at rest: the
// main loop then sleeps until the backend reports the mouse.
#include "backend.h"
#include "config.h"
#include "doctor.h"
#include "egl.h"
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
#include <sys/prctl.h>
#include <unistd.h>

#define MAX_OUTPUTS 16
#define CALM_AFTER  4.0f   // left alone this long, half the frames will do
#define CALM_FPS    30
#define DRIFT       -1     // finger id of the idle drift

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
static guint reload_timer, slide_timer, drift_timer;
static int level;                 // how far detail was lowered for a slow GPU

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
static void set_fps(void) { fps = fw_on_battery() ? config->fps_battery : config->fps; }
static void begin(void) {                  // something other than the mouse wants frames
    if (!active) { active = 1; next_frame = 0; set_fps(); }
    fw_wake();
}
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
    fw_sim_draw(o->sim, o->look, 0);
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
static void choose_paint(void) {
    for (int i = 0; i < fw_output_count; i++) fw_outputs[i]->look = fw_config_look(config, fw_outputs[i]->picture);
}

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
        float reach = fw_image_reach(walls[i].path, pb);
        int depth = fw_image_depth(walls[i].path, &pb);
        pics[i] = fw_picture_new(gdk_pixbuf_read_pixels(pb), gdk_pixbuf_get_width(pb), gdk_pixbuf_get_height(pb),
                                 gdk_pixbuf_get_rowstride(pb), gdk_pixbuf_get_n_channels(pb), fw, fh, depth, reach);
        g_object_unref(pb);
        fprintf(stderr, "fluidwall: %s shows %s\n", fw_outputs[i]->name, walls[i].path);
        if (depth) fprintf(stderr, "fluidwall: with a depth map\n");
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
        g_free(fw_outputs[i]->picture);
        fw_outputs[i]->picture = g_strdup(walls[i].path);
        fw_wallpaper_clear(&walls[i]);
    }
    choose_paint();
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

static int detail_now(void) { return MAX(32, level == 0 ? config->detail : level == 1 ? config->detail * 2 / 3 : config->detail * 4 / 9); }
static void set_detail(void) { for (int i = 0; i < fw_output_count; i++) fw_sim_detail(fw_outputs[i]->sim, detail_now()); }

static void new_sim(FwOutput *o) {
    backend->current(o);
    fw_sim_free(o->sim);
    o->sim = fw_sim_new(engine, o->w, o->h, detail_now());
}

void fw_resized(FwOutput *o) {
    if (!o->sim) return;
    new_sim(o);
    want_reload = 1;
    fw_wake();
}

// ---- fingers: touchscreens, and an invisible one for the idle drift --------
static struct { FwOutput *o; int id; float x, y, px, py; } fingers[FW_MAX_STROKES - 2];

void fw_finger(int id, FwOutput *o, float x, float y) {
    int at = -1, unused = -1;
    for (int i = 0; i < (int)G_N_ELEMENTS(fingers); i++) {
        if (!fingers[i].o) unused = i;
        else if (fingers[i].id == id) at = i;
    }
    if (!o) { if (at >= 0) fingers[at].o = NULL; return; }
    if (dormant || hidden) return;
    if (at < 0) {
        if ((at = unused) < 0) return;   // more fingers than we follow
        fingers[at].id = id;
        if (id != DRIFT) fw_sim_click(o->sim, x, y, o->look->click * .6f);
    }
    if (fingers[at].o != o) { fingers[at].o = o; fingers[at].px = x; fingers[at].py = y; }
    fingers[at].x = x;
    fingers[at].y = y;
    begin();
}

static struct { FwOutput *o; gint64 start; float x, y, turn; } drift;

static gboolean drift_due(gpointer u);
static void plan_drift(void) {
    if (drift_timer) { g_source_remove(drift_timer); drift_timer = 0; }
    if (config->drift > 0 && !dormant) drift_timer = g_timeout_add((guint)g_random_int_range(8000, 20000), drift_due, NULL);
}
static gboolean drift_due(gpointer u) {
    (void)u;
    drift_timer = 0;
    FwOutput *o = fw_outputs[g_random_int_range(0, fw_output_count)];
    if (!hidden && !fw_on_battery() && !backend->covered(o)) {
        drift.o = o;
        drift.start = g_get_monotonic_time();
        drift.x = (float)g_random_double_range(.25, .75) * o->w / o->h;
        drift.y = (float)g_random_double_range(.3, .7);
        drift.turn = (float)g_random_double_range(0, 6.28);
        begin();
    }
    plan_drift();
    return G_SOURCE_REMOVE;
}
static void drift_on(gint64 now) {   // half a slow loop
    if (!drift.o) return;
    float t = (now - drift.start) / 4e6f, a = drift.turn + 3.5f * t, r = .06f + .2f * config->drift;
    if (t >= 1) { fw_finger(DRIFT, NULL, 0, 0); drift.o = NULL; }
    else fw_finger(DRIFT, drift.o, drift.x + r * cosf(a), drift.y + r * sinf(a));
}

// ---- windows being dragged push the paint along ----------------------------
static GHashTable *windows;   // id -> where it was, double[4]

void fw_window_gone(unsigned long id) { if (windows) g_hash_table_remove(windows, GSIZE_TO_POINTER(id)); }

void fw_window(unsigned long id, double x, double y, double w, double h) {
    if (!windows) windows = g_hash_table_new_full(NULL, NULL, NULL, g_free);
    double *was = g_hash_table_lookup(windows, GSIZE_TO_POINTER(id)), old[4];
    if (!was) g_hash_table_insert(windows, GSIZE_TO_POINTER(id), was = g_new0(double, 4));
    memcpy(old, was, sizeof old);
    memcpy(was, (double[4]){ x, y, w, h }, sizeof old);
    // Resized, new, or put somewhere else by the window manager: not dragged.
    if (old[2] != w || old[3] != h || (old[0] == x && old[1] == y) || !config->windows || dormant || hidden) return;
    for (int i = 0; i < fw_output_count; i++) {
        FwOutput *o = fw_outputs[i];
        if (hypot(x - old[0], y - old[1]) > o->lh / 2.) continue;
        if (x > o->x + o->lw || y > o->y + o->lh || x + w < o->x || y + h < o->y) continue;
        float *s = o->window_stroke;
        if (!o->window_moved) {   // else it adds up until the output can draw
            s[0] = (float)((old[0] + w / 2 - o->x) / o->lh);
            s[1] = (float)(1 - (old[1] + h / 2 - o->y) / o->lh);
        }
        s[2] = (float)((x + w / 2 - o->x) / o->lh);
        s[3] = (float)(1 - (y + h / 2 - o->y) / o->lh);
        s[4] = (float)(w / 2 / o->lh);
        s[5] = (float)(h / 2 / o->lh);
        o->window_moved = 1;
        begin();
    }
}

static void let_go(void) {
    memset(fingers, 0, sizeof fingers);
    drift.o = NULL;
    if (windows) g_hash_table_remove_all(windows);
}

// ---- slow graphics cards --------------------------------------------------
// Times one output's drawing now and then without waiting for the result. If
// it takes most of a frame, the solver gets coarser; tried again after a while.
static GLuint timer;
static int timing, samples;        // timing: 1 = running, 2 = result pending
static float load;
static gint64 lowered;

static void timer_begin(void) {
    if (!config->adaptive || timing) return;
    if (!timer) glGenQueries(1, &timer);
    glBeginQuery(GL_TIME_ELAPSED, timer);
    timing = 1;
}
static void timer_end(void) { if (timing == 1) { glEndQuery(GL_TIME_ELAPSED); timing = 2; } }

static void set_level(int l) { level = l; load = 0; samples = 0; set_detail(); }

static void judge(int rate, gint64 now) {
    GLint there = 0;
    if (timing != 2) return;
    glGetQueryObjectiv(timer, GL_QUERY_RESULT_AVAILABLE, &there);
    if (!there) return;
    GLuint64 ns = 0;
    int busy = 0;
    glGetQueryObjectui64v(timer, GL_QUERY_RESULT, &ns);
    timing = 0;
    for (int i = 0; i < fw_output_count; i++) busy += fw_sim_moving(fw_outputs[i]->sim);
    float share = ns / 1e9f * rate * MAX(busy, 1);
    load = samples++ ? .9f * load + .1f * share : share;
    if (samples > 40 && load > .6f && level < 3) {
        fprintf(stderr, "fluidwall: the graphics card is busy (%.0f%% of a frame), less detail\n", load * 100);
        set_level(level + 1);
        lowered = now;
    } else if (level && now - lowered > 300 * G_USEC_PER_SEC) {
        set_level(level - 1);
        lowered = now;
    }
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
        set_fps();
        next_frame = 0;
    }
    float quiet = INFINITY;
    for (int i = 0; i < fw_output_count; i++)
        if (fw_sim_moving(fw_outputs[i]->sim)) quiet = fminf(quiet, fw_sim_quiet(fw_outputs[i]->sim));
    int rate = active && !p.over && quiet > CALM_AFTER ? MIN(fps, CALM_FPS) : fps;
    if (level == 3) rate = MIN(rate, CALM_FPS);
    // Real time, so a slow GPU drops frames instead of flowing in slow motion;
    // bounded, because the solver gets coarse with long steps.
    static gint64 last;
    gint64 start = g_get_monotonic_time();
    float dt = CLAMP((start - last) / 1e6f, .5f / rate, MAX(1.f / rate, .05f));
    if (!active) dt = 1.f / rate;
    last = start;
    judge(rate, start);
    drift_on(start);
    static gint64 looked;
    int look = start - looked > 500000;
    if (look) looked = start;

    int waiting = 0;
    active = 0;
    for (int i = 0; i < fw_output_count; i++) {
        FwOutput *o = fw_outputs[i];
        float strokes[FW_MAX_STROKES][6];
        int count = 0, ready = backend->ready(o);
        if (look) o->covered = ready && backend->covered(o);
        if (o->covered) {   // be done at once, and let the mouse cross gaps and panels without a trace
            if (drift.o == o) drift.o = NULL;
            o->has_prev = o->window_moved = 0;
            if (fw_sim_moving(o->sim)) {
                backend->current(o);
                fw_sim_reset(o->sim);
                paint(o);
            }
            continue;
        }
        if (p.over == o) {
            if (ready && o->has_prev && (p.x != o->px || p.y != o->py))
                memcpy(strokes[count++], (float[6]){ o->px, o->py, p.x, p.y }, sizeof strokes[0]);
            // While the output is busy the movement adds up for its next frame.
            if (ready || !o->has_prev) { o->px = p.x; o->py = p.y; o->has_prev = 1; }
            if (p.clicked) fw_sim_click(o->sim, p.x, p.y, o->look->click);
        } else if (p.moved) {
            o->has_prev = 0;
        }
        for (int k = 0; k < (int)G_N_ELEMENTS(fingers) && ready; k++) {
            if (fingers[k].o != o || (fingers[k].x == fingers[k].px && fingers[k].y == fingers[k].py)) continue;
            memcpy(strokes[count++], (float[6]){ fingers[k].px, fingers[k].py, fingers[k].x, fingers[k].y }, sizeof strokes[0]);
            fingers[k].px = fingers[k].x; fingers[k].py = fingers[k].y;
        }
        if (ready && o->window_moved) {
            memcpy(strokes[count++], o->window_stroke, sizeof strokes[0]);
            o->window_moved = 0;
        }
        if (!count && !fw_sim_moving(o->sim) && !o->window_moved) continue;
        if (!ready) { waiting = 1; continue; }   // invisible or busy; it will wake us
        backend->current(o);
        timer_begin();
        fw_sim_step(o->sim, o->look, strokes, count, dt);
        fw_sim_draw(o->sim, o->look, 0);
        timer_end();
        backend->present(o);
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
        begin();
    }
}

static void music(int on) { if (on) fw_music_start(beat); else fw_music_stop(); }

static void set_dormant(int on) {
    dormant = on;
    if (!backend) return;   // still starting up
    backend->listen(!on);
    music(!on && config->music);
    let_go();
    plan_drift();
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

static void plan_slide(void);
static gboolean slide_due(gpointer u) {
    (void)u;
    slide_timer = 0;
    want_reload = 1;   // done after unlocking if the screen is locked
    fw_wake();
    plan_slide();
    return G_SOURCE_REMOVE;
}
static void plan_slide(void) {
    if (slide_timer) { g_source_remove(slide_timer); slide_timer = 0; }
    if (config->slideshow && !image_arg) slide_timer = g_timeout_add_seconds(fw_slide_left(config->interval) + 1, slide_due, NULL);
}

static gboolean reload(gpointer u) {
    (void)u;
    reload_timer = 0;
    FwConfig *old = config;
    char *path = fw_config_path();
    config = fw_config_load(path);
    g_free(path);
    if (config->detail != old->detail || config->adaptive != old->adaptive) set_level(0);
    // Sliders only need the new numbers; pictures are reloaded if they differ.
    int same = fw_wallpaper_same(old, config);
    if (config->drift != old->drift) plan_drift();
    if (!same) plan_slide();
    choose_paint();
    fw_config_free(old);
    music(!dormant && config->music);
    set_fps();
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
         "       fluidwall --doctor          find out what is wrong\n"
         "       fluidwall --show-config     print the settings in effect\n"
         "       fluidwall --version\n\n"
         "Settings: ~/.config/fluidwall/config.ini, or run fluidwall-settings.\n"
         "SIGHUP starts it over. FLUIDWALL_SOFTWARE=1 allows rendering on the CPU.");
    exit(0);
}

int main(int argc, char **argv) {
    args = argv;
    prctl(PR_SET_NAME, "fluidwall");   // starting over through /proc/self/exe calls us "exe", hiding us from pkill
    if (argc > 1 && (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h"))) usage();
    if (argc > 1 && !strcmp(argv[1], "--version")) { puts("fluidwall " VERSION); return 0; }
    // Sleep instead of spinning inside the NVIDIA driver.
    g_setenv("__GL_YIELD", "USLEEP", FALSE);
    g_setenv("__GL_THREADED_OPTIMIZATIONS", "0", FALSE);
    if (argc > 1 && !strcmp(argv[1], "--test")) return fw_selftest(argc > 2 ? argv[2] : NULL);
    if (argc > 1 && !strcmp(argv[1], "--doctor")) return fw_doctor();
    if (argc > 1 && !strcmp(argv[1], "--show-config")) {
        char *p = fw_config_path();
        FwConfig *c = fw_config_load(p);
        FwWallpaper w;
        fw_wallpaper_open();
        fw_wallpaper_get(c, NULL, "", &w);
        fw_config_print(c, w.path);
        char *map = w.path ? fw_image_depth_map(w.path) : NULL;
        g_print("showing=%s\ndepth-map=%s\n", w.path ? w.path : "", map ? map : "");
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
    char *maps = fw_image_depth_dir();   // depth maps come and go
    g_mkdir_with_parents(maps, 0755);
    GFile *folder = g_file_new_for_path(maps);
    GFileMonitor *arrivals = g_file_monitor_directory(folder, G_FILE_MONITOR_NONE, NULL, NULL);
    if (arrivals) g_signal_connect(arrivals, "changed", G_CALLBACK(desktop_changed), NULL);
    g_free(maps);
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
    if (fw_software(gpu))
        fw_quit("no GPU acceleration, leaving the normal wallpaper alone");
    char *error = NULL;
    if (!(engine = fw_engine_new(&error))) fw_quit(error);
    fprintf(stderr, "fluidwall: %s, %d output(s), %s\n", backend->name, fw_output_count, gpu ? gpu : "?");

    for (int i = 0; i < fw_output_count; i++) new_sim(fw_outputs[i]);
    set_fps();
    refresh();
    if (hidden && image_arg) die("nothing to show");
    backend->listen(!dormant);
    music(!dormant && config->music);
    plan_drift();
    plan_slide();
    fw_wake();
    for (;;) g_main_context_iteration(NULL, TRUE);
}
