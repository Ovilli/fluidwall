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
#ifdef __cplusplus
}
#endif
