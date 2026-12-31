#include "selftest.h"
#include "config.h"
#include "egl.h"
#include "image.h"
#include <epoxy/gl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define W 1280
#define H 720
static FwEngine *engine;
static FwSim *sim;
static GLuint screen;
static const char *dir;
static int failed;

static void check(int ok, const char *what, double value) {
    printf("%-4s %-34s %.4f\n", ok ? "ok" : "FAIL", what, value);
    if (!ok) failed = 1;
}

static unsigned char *grab(const FwLook *k, const char *name) {
    unsigned char *px = malloc(W * H * 3);
    fw_sim_draw(sim, k, screen);
    glBindFramebuffer(GL_FRAMEBUFFER, screen);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, W, H, GL_RGB, GL_UNSIGNED_BYTE, px);
    if (dir && name) {
        char *path = g_strdup_printf("%s/%s.ppm", dir, name);
        FILE *f = fopen(path, "wb");
        if (f) {
            fprintf(f, "P6\n%d %d\n255\n", W, H);
            for (int y = H - 1; y >= 0; y--) fwrite(px + y * W * 3, 3, W, f);
            fclose(f);
        }
        g_free(path);
    }
    return px;
}

static double diff(const unsigned char *a, const unsigned char *b) {
    double s = 0;
    for (int i = 0; i < W * H * 3; i++) s += abs(a[i] - b[i]);
    return s / (W * H * 3);
}

// ...of the left (0) or right (1) half only
static double half(const unsigned char *a, const unsigned char *b, int right) {
    double s = 0;
    for (int y = 0; y < H; y++)
        for (int x = right * W / 2 * 3; x < (right + 1) * W / 2 * 3; x++) s += abs(a[y * W * 3 + x] - b[y * W * 3 + x]);
    return s / (W * H * 3 / 2);
}

static void stir(const FwLook *k, int steps) {
    float px = 0, py = 0, dt = 1.f / 60;
    for (int i = 0; i < steps; i++) {
        float t = i * dt, x = (float)W / H * (.5f + .33f * sinf(t * 2.1f)), y = .5f + .3f * sinf(t * 4.7f);
        fw_sim_step(sim, k, (float[1][6]){ { px, py, x, y } }, i > 0, dt);
        px = x; py = y;
    }
}

// Largest difference between two frames while coming to rest: catches a visible jump.
static double settle(const FwLook *k) {
    unsigned char *before = grab(k, NULL);
    double last = 0;
    while (fw_sim_moving(sim)) {
        if (fw_sim_quiet(sim) > 2.9f * k->heal) { free(before); before = grab(k, NULL); }
        fw_sim_step(sim, k, NULL, 0, 1.f / 30);
        if (!fw_sim_moving(sim)) { unsigned char *after = grab(k, NULL); last = diff(before, after); free(after); }
    }
    free(before);
    return last;
}

int fw_selftest(const char *out_dir) {
    dir = out_dir;
    EGLDisplay d = fw_egl_display(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY);
    EGLConfig cfg;
    EGLContext ctx = d ? fw_egl_context(d, EGL_PBUFFER_BIT, &cfg) : EGL_NO_CONTEXT;
    if (!ctx || !eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx)) { puts("no OpenGL 4.3 without a screen"); return 77; }
    char *error = "";
    if (!(engine = fw_engine_new(&error))) { puts(error); return 1; }
    printf("on %s\n", glGetString(GL_RENDERER));
    GLuint tex;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, W, H);
    glGenFramebuffers(1, &screen);
    glBindFramebuffer(GL_FRAMEBUFFER, screen);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);

    const char *data = g_getenv("FLUIDWALL_DATA");
    char *path = g_build_filename(data ? data : DATADIR, "default.jpg", NULL);
    FwPlacement at = { .fit = FW_ZOOM, .canvas_w = W, .canvas_h = H };
    GError *err = NULL;
    int fw, fh;
    GdkPixbuf *pb = fw_image_load(path, &at, 8192, &fw, &fh, &err);
    if (!pb) { puts(err->message); return 1; }
    FwPicture *pic = fw_picture_new(gdk_pixbuf_read_pixels(pb), gdk_pixbuf_get_width(pb), gdk_pixbuf_get_height(pb),
                                    gdk_pixbuf_get_rowstride(pb), gdk_pixbuf_get_n_channels(pb), fw, fh, 0, 1);
    unsigned char *rest = NULL;
    for (int i = 0; fw_config_preset(i); i++) {
        const char *name = fw_config_preset(i);
        char *ini = g_strdup_printf("[fluid]\npreset=%s\n", name), *tmp = NULL, what[64];
        close(g_file_open_tmp("fluidwall-XXXXXX", &tmp, NULL));
        g_file_set_contents(tmp, ini, -1, NULL);
        FwConfig *c = fw_config_load(tmp);
        remove(tmp);
        sim = fw_sim_new(engine, W, H, c->detail);
        fw_sim_show(sim, pic, &at, 0);
        if (!rest) rest = grab(&c->look, "rest");
        GLuint q;
        GLuint64 ns = 0;
        glGenQueries(1, &q);
        glBeginQuery(GL_TIME_ELAPSED, q);
        stir(&c->look, 150);
        glEndQuery(GL_TIME_ELAPSED);
        glGetQueryObjectui64v(q, GL_QUERY_RESULT, &ns);
        unsigned char *a = grab(&c->look, name);
        snprintf(what, sizeof what, "%s stirs", name);
        check(diff(rest, a) > 1, what, diff(rest, a));
        double jump = settle(&c->look);
        unsigned char *b = grab(&c->look, NULL);
        snprintf(what, sizeof what, "%s settles smoothly", name);
        check(jump < .15, what, jump);
        snprintf(what, sizeof what, "%s heals exactly", name);
        check(diff(rest, b) == 0, what, diff(rest, b));
        free(a); free(b);
        if (!i) {
            fw_sim_click(sim, .9f, .5f, c->look.click);
            for (int k = 0; k < 24; k++) fw_sim_step(sim, &c->look, NULL, 0, 1.f / 60);
            a = grab(&c->look, "click");
            check(diff(rest, a) > .1, "click ripples", diff(rest, a));
            settle(&c->look);
            free(a);
            // garbage in must not stay in
            fw_sim_step(sim, &c->look, (float[1][6]){ { NAN, 0, INFINITY, 1 } }, 1, 1.f / 60);
            stir(&c->look, 30);
            settle(&c->look);
            a = grab(&c->look, NULL);
            check(diff(rest, a) == 0, "survives invalid input", diff(rest, a));
            free(a);
            // several fingers stir in several places
            unsigned char *one, *two;
            for (int n = 1; n <= 2; n++) {
                for (int f = 0; f < 20; f++) {
                    float y = .3f + f * .02f;
                    fw_sim_step(sim, &c->look, (float[2][6]){ { .4f, y, .4f, y + .02f }, { 1.4f, y, 1.4f, y + .02f } }, n, 1.f / 60);
                }
                if (n == 1) one = grab(&c->look, NULL); else two = grab(&c->look, "fingers");
                fw_sim_reset(sim);
            }
            check(half(rest, one, 1) < .05 && half(rest, two, 1) > 1 && half(rest, two, 0) > 1, "two fingers", half(rest, two, 1));
            free(one); free(two);
            // a window stirs with its whole edge, not only its middle
            double width[2];
            for (int n = 0; n < 2; n++) {
                for (int f = 0; f < 10; f++)
                    fw_sim_step(sim, &c->look, (float[1][6]){ { .5f + f * .02f, .5f, .52f + f * .02f, .5f, n * .2f, n * .3f } }, 1, 1.f / 60);
                a = grab(&c->look, n ? "window" : NULL);
                width[n] = diff(rest, a);
                free(a);
                fw_sim_reset(sim);
            }
            check(width[1] > 2 * width[0], "windows stir", width[1] / width[0]);
            // a depth map: near on the left holds still, far on the right flows
            GdkPixbuf *deep = gdk_pixbuf_add_alpha(pb, FALSE, 0, 0, 0);
            guchar *dp = gdk_pixbuf_get_pixels(deep);
            int dw = gdk_pixbuf_get_width(deep), dh = gdk_pixbuf_get_height(deep), ds = gdk_pixbuf_get_rowstride(deep);
            for (int y = 0; y < dh; y++) for (int x = 0; x < dw; x++) dp[(size_t)y * ds + x * 4 + 3] = x < dw / 2 ? 255 : 0;
            FwPicture *dpic = fw_picture_new(dp, dw, dh, ds, 4, fw, fh, 1, 1);
            FwLook thick = c->look;
            thick.hold = 1;
            double moved[2];
            for (int n = 0; n < 2; n++) {
                fw_sim_show(sim, n ? dpic : pic, &at, 0);
                FwLook *k = n ? &thick : &c->look;
                for (int f = 0; f < 20; f++) {
                    float y = .3f + f * .02f;
                    fw_sim_step(sim, k, (float[2][6]){ { .4f, y, .4f, y + .02f }, { 1.4f, y, 1.4f, y + .02f } }, 2, 1.f / 60);
                }
                for (int f = 0; f < 30; f++) fw_sim_step(sim, k, NULL, 0, 1.f / 60);
                a = grab(k, n ? "depth" : NULL);
                moved[n] = half(rest, a, 0) / half(rest, a, 1);
                free(a);
                fw_sim_reset(sim);
            }
            check(moved[1] < .6 * moved[0], "near holds still, far flows", moved[1] / moved[0]);
            FwLook near_by = c->look;
            double reached[2];
            for (int n = 0; n < 2; n++) {
                near_by.reach = n ? .01f : 1;
                fw_sim_show(sim, pic, &at, 0);
                for (int f = 0; f < 40; f++) {
                    float y = .2f + f * .015f;
                    fw_sim_step(sim, &near_by, (float[1][6]){ { .8f, y, .8f, y + .015f } }, 1, 1.f / 60);
                }
                a = grab(&near_by, NULL);
                reached[n] = diff(rest, a);
                free(a);
                fw_sim_reset(sim);
            }
            check(reached[1] > 0 && reached[1] < .6 * reached[0], "reach keeps paint near its place", reached[1] / reached[0]);
            fw_picture_unref(dpic);
            g_object_unref(deep);
            fw_sim_show(sim, pic, &at, 0);
            // stopping in the middle of a fade must not leave a mixture
            FwPlacement other = at;
            other.fit = FW_TILE;
            fw_sim_show(sim, pic, &other, 0);
            fw_sim_show(sim, pic, &at, 10);
            fw_sim_step(sim, &c->look, NULL, 0, 1.f / 60);
            fw_sim_reset(sim);
            a = grab(&c->look, NULL);
            check(diff(rest, a) == 0 && !fw_sim_moving(sim), "stopped fade shows one picture", diff(rest, a));
            free(a);
            // changing the detail while it flows must not show
            stir(&c->look, 60);
            a = grab(&c->look, NULL);
            fw_sim_detail(sim, 48);
            b = grab(&c->look, NULL);
            check(diff(a, b) == 0, "detail changes unnoticed", diff(a, b));
            free(a); free(b);
            stir(&c->look, 60);
            fw_sim_detail(sim, c->detail);
            settle(&c->look);
            b = grab(&c->look, NULL);
            check(diff(rest, b) == 0, "and still heals", diff(rest, b));
            static const char *fits[] = { "zoom", "fit", "stretch", "center", "tile", "span" };
            for (int f = 0; f < 6; f++) {
                FwPlacement p = { .fit = f, .canvas_w = W, .canvas_h = H, .background = { 1, 0, 1 } };
                if (f == FW_SPAN) { p.canvas_w = 2 * W; memcpy(p.rect, (float[4]){ .5f, 0, .5f, 1 }, sizeof p.rect); }
                fw_sim_show(sim, pic, &p, 0);
                a = grab(&c->look, fits[f]);
                snprintf(what, sizeof what, "fit %s", fits[f]);
                check(f ? diff(rest, a) > 1 : diff(rest, a) == 0, what, diff(rest, a));
                free(a);
            }
            fw_sim_show(sim, pic, &at, .5f);
            int frames = 0;
            while (fw_sim_moving(sim) && frames < 100) { fw_sim_step(sim, &c->look, NULL, 0, 1.f / 60); frames++; }
            a = grab(&c->look, NULL);
            check(frames > 28 && frames < 33 && diff(rest, a) == 0, "fade ends", frames);
            free(a);
        }
        fw_sim_free(sim);
        fw_config_free(c);
        g_free(ini);
        g_free(tmp);
        if (!i) printf("     GPU, one step: %.3f ms\n", ns / 150e6);
    }
    check(glGetError() == GL_NO_ERROR, "no OpenGL errors", 0);
    puts(failed ? "FAILED" : "PASSED");
    return failed;
}
