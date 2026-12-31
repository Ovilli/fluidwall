// Which picture belongs on an output: our settings first, then the desktop's.
#pragma once
#include "config.h"
typedef struct {
    char *path;          // NULL: none, show nothing
    FwFit fit;
    float background[3];
} FwWallpaper;
void fw_wallpaper_open(void);   // look up the desktop's own setting
void fw_wallpaper_watch(void (*changed)(void));
void fw_wallpaper_get(const FwConfig *c, const char *override, const char *output, FwWallpaper *out);
int fw_slide_left(int minutes);   // seconds until the slideshow moves on
void fw_wallpaper_clear(FwWallpaper *w);
int fw_wallpaper_same(const FwConfig *a, const FwConfig *b);
