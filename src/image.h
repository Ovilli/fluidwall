// Decoding wallpaper files. No OpenGL here.
#pragma once
#include "engine.h"
#include <gdk-pixbuf/gdk-pixbuf.h>
#ifdef __cplusplus
extern "C" {
#endif
// Decodes path, applies its EXIF orientation, flattens transparency onto the
// background and shrinks it to what the placement can show. NULL sets error.
GdkPixbuf *fw_image_load(const char *path, const FwPlacement *place, int max_side,
                         int *full_w, int *full_h, GError **error);
// If fluidwall-depth made a depth map for this file, puts it into the alpha
// channel (replacing *pb) and returns 1.
int fw_image_depth(const char *path, GdkPixbuf **pb);
#ifdef __cplusplus
}
#endif
