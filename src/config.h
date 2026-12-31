// ~/.config/fluidwall/config.ini. Every key is optional; bad values are clamped.
#pragma once
#include "engine.h"
#include <glib.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    FwLook look;
    int detail;              // solver cells per output height
    int fps, fps_battery;
    float fade;              // seconds to fade to a new wallpaper
    int music;
    float music_level;
    float drift;             // stirs itself now and then, 0 = never
    int suit;                // how far paint may travel depends on the picture
    int windows;             // dragged windows stir
    int adaptive;            // less detail if the graphics card cannot keep up
    char *slideshow;         // folder, or NULL
    int interval;            // minutes per picture
    char *image, *fit;       // "auto" follows the desktop's own wallpaper setting
    GHashTable *monitors;    // output name -> image
    GHashTable *paints;      // escaped path of a picture -> its own FwLook
} FwConfig;

char *fw_config_path(void);
FwConfig *fw_config_load(const char *path);   // never fails; a missing file means defaults
void fw_config_free(FwConfig *c);
void fw_config_use_preset(FwConfig *c, const char *name);   // unknown names change nothing
const char *fw_config_image(const FwConfig *c, const char *output);
const char *fw_config_preset(int i);             // name, or NULL past the last one
const FwLook *fw_config_look(const FwConfig *c, const char *picture);   // its own paint, or the common one
void fw_config_print(const FwConfig *c, const char *picture);   // effective values, for the settings app
int fw_fit_parse(const char *name, FwFit *out);   // accepts our names and GNOME's
#ifdef __cplusplus
}
#endif
