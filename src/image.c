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

int fw_image_depth(const char *path, GdkPixbuf **pb) {
    char *dir = g_build_filename(g_get_user_data_dir(), "fluidwall", "depth", NULL);
    GMappedFile *file = g_file_test(dir, G_FILE_TEST_IS_DIR) ? g_mapped_file_new(path, FALSE, NULL) : NULL;
    GdkPixbuf *raw = NULL;
    if (file) {   // named after the contents, so that moving or renaming the picture does not matter
        char *sum = g_compute_checksum_for_data(G_CHECKSUM_SHA256, (guchar *)g_mapped_file_get_contents(file),
                                                g_mapped_file_get_length(file));
        char *name = g_strconcat(sum, ".png", NULL), *map = g_build_filename(dir, name, NULL);
        int w, h;
        if (gdk_pixbuf_get_file_info(map, &w, &h) && (double)w * h < MAX_PIXELS) raw = gdk_pixbuf_new_from_file(map, NULL);
        g_free(map); g_free(name); g_free(sum);
        g_mapped_file_unref(file);
    }
    g_free(dir);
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
