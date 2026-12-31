#include "image.h"
#include <math.h>

#define MAX_PIXELS 100e6   // refuse to decode larger files

GdkPixbuf *fw_image_load(const char *path, const FwPlacement *a, int max_side, int *full_w, int *full_h, GError **error) {
    int fw = 0, fh = 0;
    if (gdk_pixbuf_get_file_info(path, &fw, &fh) && (double)fw * fh > MAX_PIXELS) {
        g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED, "%s: %dx%d is too large", path, fw, fh);
        return NULL;
    }
    GdkPixbuf *raw = gdk_pixbuf_new_from_file(path, error);
    if (!raw) return NULL;
    GdkPixbuf *pb = gdk_pixbuf_apply_embedded_orientation(raw);
    g_object_unref(raw);
    int w = *full_w = gdk_pixbuf_get_width(pb), h = *full_h = gdk_pixbuf_get_height(pb);
    float sx = a->canvas_w / w, sy = a->canvas_h / h, k = 1;
    if (a->fit == FW_FIT) k = fminf(sx, sy);
    else if (a->fit != FW_CENTER && a->fit != FW_TILE) k = fmaxf(sx, sy);
    k = fminf(fminf(k, 1), fminf((float)max_side / w, (float)max_side / h));
    if (k < 1 || gdk_pixbuf_get_has_alpha(pb)) {
        guint32 bg = 0;
        for (int i = 0; i < 3; i++) bg = bg << 8 | (guint32)lroundf(a->background[i] * 255);
        int sw = CLAMP((int)lroundf(w * k), 1, max_side), sh = CLAMP((int)lroundf(h * k), 1, max_side);
        GdkPixbuf *small = gdk_pixbuf_composite_color_simple(pb, sw, sh, GDK_INTERP_BILINEAR, 255, 64, bg, bg);
        g_object_unref(pb);
        pb = small;
        if (!pb) g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_NOMEM, "%s: out of memory", path);
    }
    return pb;
}

char *fw_image_depth_dir(void) { return g_build_filename(g_get_user_data_dir(), "fluidwall", "depth", NULL); }

char *fw_image_depth_map(const char *path) {
    GMappedFile *file = g_mapped_file_new(path, FALSE, NULL);
    if (!file) return NULL;
    // Named after the contents, so that moving or renaming the picture does not matter.
    char *sum = g_compute_checksum_for_data(G_CHECKSUM_SHA256, (guchar *)g_mapped_file_get_contents(file),
                                            g_mapped_file_get_length(file));
    char *dir = fw_image_depth_dir(), *name = g_strconcat(sum, ".png", NULL), *map = g_build_filename(dir, name, NULL);
    g_free(name); g_free(dir); g_free(sum);
    g_mapped_file_unref(file);
    if (g_file_test(map, G_FILE_TEST_IS_REGULAR)) return map;
    g_free(map);
    return NULL;
}

int fw_image_depth(const char *path, GdkPixbuf **pb) {
    char *map = fw_image_depth_map(path);
    GdkPixbuf *raw = NULL;
    int mw, mh;
    if (map && gdk_pixbuf_get_file_info(map, &mw, &mh) && (double)mw * mh < MAX_PIXELS) raw = gdk_pixbuf_new_from_file(map, NULL);
    g_free(map);
    if (!raw) return 0;
    int w = gdk_pixbuf_get_width(*pb), h = gdk_pixbuf_get_height(*pb);
    GdkPixbuf *near = gdk_pixbuf_scale_simple(raw, w, h, GDK_INTERP_BILINEAR);
    GdkPixbuf *out = near ? gdk_pixbuf_add_alpha(*pb, FALSE, 0, 0, 0) : NULL;
    g_object_unref(raw);
    if (out) {
        int sa = gdk_pixbuf_get_rowstride(near), sb = gdk_pixbuf_get_rowstride(out), n = gdk_pixbuf_get_n_channels(near);
        const guchar *a = gdk_pixbuf_read_pixels(near);
        guchar *b = gdk_pixbuf_get_pixels(out);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) b[(size_t)y * sb + x * 4 + 3] = a[(size_t)y * sa + x * n];
        g_object_unref(*pb);
        *pb = out;
    }
    if (near) g_object_unref(near);
    return out != NULL;
}

enum { GW = 480, GH = 270, BOX = 4 };

// Mean of the (2 BOX + 1)^2 neighbourhood, zero outside.
static void blur(float *a) {
    float *t = g_new(float, GW * GH);
    for (int pass = 0; pass < 2; pass++) {
        int step = pass ? GW : 1, len = pass ? GH : GW, lines = pass ? GW : GH, next = pass ? 1 : GW;
        for (int l = 0; l < lines; l++)
            for (int i = 0; i < len; i++) {
                float sum = 0;
                for (int k = MAX(0, i - BOX); k <= MIN(len - 1, i + BOX); k++) sum += a[l * next + k * step];
                t[l * next + i * step] = sum / (2 * BOX + 1);
            }
        memcpy(a, t, sizeof(float) * GW * GH);
    }
    g_free(t);
}

static double spread(double sum, double squares) { double m = sum / (GW * GH); return sqrt(MAX(0, squares / (GW * GH) - m * m)); }

float fw_image_reach(const char *path, const GdkPixbuf *pb) {
    enum { GENTLE = 8 };   // percent of the screen height
    if (g_str_has_suffix(path, "/fluidwall/default.jpg")) return 1;   // our own was made to flow
    GdkPixbuf *small = gdk_pixbuf_scale_simple(pb, GW, GH, GDK_INTERP_BILINEAR);
    if (!small) return GENTLE / 100.f;
    const guchar *px = gdk_pixbuf_read_pixels(small);
    int stride = gdk_pixbuf_get_rowstride(small), n = gdk_pixbuf_get_n_channels(small);
    float *g = g_new(float, 4 * GW * GH), *xx = g + GW * GH, *yy = xx + GW * GH, *xy = yy + GW * GH;
    double s[3] = { 0 }, q[3] = { 0 };
    for (int y = 0; y < GH; y++)
        for (int x = 0; x < GW; x++) {
            const guchar *c = px + y * stride + x * n;
            double v[3] = { .299 * c[0] + .587 * c[1] + .114 * c[2], c[0] - c[1], (c[0] + c[1]) / 2. - c[2] };
            g[y * GW + x] = (float)v[0];
            for (int i = 0; i < 3; i++) { s[i] += v[i]; q[i] += v[i] * v[i]; }
        }
    g_object_unref(small);
    for (int y = 0; y < GH; y++)
        for (int x = 0; x < GW; x++) {
            int l = MAX(0, x - 1), r = MIN(GW - 1, x + 1), t = MAX(0, y - 1), b = MIN(GH - 1, y + 1), i = y * GW + x;
            float dx = (g[y * GW + r] - g[y * GW + l]) / (r - l), dy = (g[b * GW + x] - g[t * GW + x]) / (b - t);
            xx[i] = dx * dx; yy[i] = dy * dy; xy[i] = dx * dy;
        }
    blur(xx); blur(yy); blur(xy);
    double one_way = 0, all = 1e-9;
    for (int i = 0; i < GW * GH; i++) { one_way += hypot(xx[i] - yy[i], 2 * xy[i]); all += xx[i] + yy[i]; }
    g_free(g);
    // Abstract art: neighbouring edges run the same way, and colour matters more
    // than brightness. Tried on 149 wallpapers: frees half of the abstract ones
    // and, of 79 with people, scenes or drawings, only a rocket's trail at night. A spoilt face is much
    // worse than a wave that flows less, so in doubt it is gentle.
    double flow = one_way / all, colour = hypot(spread(s[1], q[1]), spread(s[2], q[2])) / (spread(s[0], q[0]) + 5);
    return flow > .75 && colour > .75 ? 1 : GENTLE / 100.f;
}
