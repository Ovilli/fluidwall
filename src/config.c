#include "config.h"
#include <math.h>
#include <stddef.h>
#include <string.h>

typedef struct { const char *name; FwLook look; int detail, fps; } Preset;
//                brush  drag  swirl  damp  heal  gloss click reach depth hold
static const Preset presets[] = {
    { "classic", { .055f, .55f, 5.f,  .9f,  4.f,  1.f,  .45f, 0.f, 0.f, 1.f }, 96,  60 },
    { "calm",    { .045f, .30f, 2.f,  1.6f, 6.f,  .6f,  .25f, 0.f, 0.f, 1.f }, 96,  60 },
    { "wild",    { .070f, .80f, 12.f, .35f, 8.f,  1.2f, .70f, 0.f, 0.f, 1.f }, 128, 60 },
    { "water",   { .050f, .45f, 9.f,  .5f,  2.f,  1.6f, .60f, 0.f, 0.f, 1.f }, 128, 60 },
    { "honey",   { .075f, .70f, 1.f,  3.5f, 10.f, 1.5f, .30f, 0.f, .6f, 1.f }, 96,  60 },
    { "ink",     { .035f, .50f, 10.f, .6f,  9.f,  .2f,  .40f, 0.f, .3f, 1.f }, 160, 60 },
    { "lava",    { .090f, .50f, 3.f,  1.5f, 12.f, 1.8f, .60f, 0.f, .8f, 1.f }, 96,  60 },
    { "glass",   { .070f, .45f, 3.f,  1.2f, 3.f,  1.2f, .50f, .05f, 0.f, 1.f }, 96,  60 },
    { "battery", { .055f, .55f, 4.f,  1.2f, 2.f,  0.f,  .40f, 0.f, 0.f, 1.f }, 64,  30 },
};

static const struct { const char *key; size_t at; float lo, hi; } sliders[] = {
    { "brush",   offsetof(FwLook, brush),   .01f, .3f },
    { "drag",    offsetof(FwLook, drag),    0,    1 },
    { "swirl",   offsetof(FwLook, swirl),   0,    30 },
    { "damping", offsetof(FwLook, damping), .05f, 10 },
    { "heal",    offsetof(FwLook, heal),    .5f,  60 },
    { "gloss",   offsetof(FwLook, gloss),   0,    3 },
    { "click",   offsetof(FwLook, click),   0,    2 },
    { "reach",   offsetof(FwLook, reach),   0,    1 },
    { "depth",   offsetof(FwLook, depth),   0,    1 },
};

char *fw_config_path(void) { return g_build_filename(g_get_user_config_dir(), "fluidwall", "config.ini", NULL); }

static float number(GKeyFile *f, const char *group, const char *key, float fallback, float lo, float hi) {
    GError *err = NULL;
    double v = g_key_file_get_double(f, group, key, &err);
    if (err) {
        if (err->code == G_KEY_FILE_ERROR_INVALID_VALUE) g_printerr("fluidwall: config: %s\n", err->message);
        g_error_free(err);
        return fallback;
    }
    return isfinite(v) ? CLAMP((float)v, lo, hi) : fallback;
}

static char *text(GKeyFile *f, const char *group, const char *key, const char *fallback) {
    char *v = g_key_file_get_string(f, group, key, NULL);
    if (v && *g_strstrip(v)) return v;
    g_free(v);
    return g_strdup(fallback);
}

static char *image_path(char *v) {   // allow ~/ and file://
    char *r = NULL;
    if (g_str_has_prefix(v, "file://")) r = g_filename_from_uri(v, NULL, NULL);
    else if (g_str_has_prefix(v, "~/")) r = g_build_filename(g_get_home_dir(), v + 2, NULL);
    if (!r) return v;
    g_free(v);
    return r;
}

// One group's kind of paint with its own sliders on top.
static const Preset *paint(GKeyFile *f, const char *group, int suit, FwLook *look) {
    char *name = text(f, group, "preset", "classic");
    const Preset *p = &presets[0];
    int known = 0;
    for (size_t i = 0; i < G_N_ELEMENTS(presets); i++)
        if (!strcmp(presets[i].name, name)) { p = &presets[i]; known = 1; }
    if (!known) g_printerr("fluidwall: config: unknown preset '%s'\n", name);
    g_free(name);
    *look = p->look;
    for (size_t i = 0; i < G_N_ELEMENTS(sliders); i++) {
        float *v = (float *)((char *)look + sliders[i].at);
        *v = number(f, group, sliders[i].key, *v, sliders[i].lo, sliders[i].hi);
    }
    if (!look->reach && !suit) look->reach = 1;
    return p;
}

FwConfig *fw_config_load(const char *path) {
    FwConfig *c = g_new0(FwConfig, 1);
    GKeyFile *f = g_key_file_new();
    GError *err = NULL;
    if (!g_key_file_load_from_file(f, path, G_KEY_FILE_NONE, &err)) {
        if (!g_error_matches(err, G_FILE_ERROR, G_FILE_ERROR_NOENT)) g_printerr("fluidwall: config: %s\n", err->message);
        g_error_free(err);
    }
    c->suit = g_key_file_get_boolean(f, "fluid", "suit", NULL);
    const Preset *p = paint(f, "fluid", c->suit, &c->look);
    c->look.hold = number(f, "picture", "depth-effect", 1, 0, 1);
    c->detail = (int)number(f, "fluid", "detail", p->detail, 32, 256);
    c->fps = (int)number(f, "power", "fps", p->fps, 10, 240);
    c->fps_battery = (int)number(f, "power", "fps-battery", MIN(30, c->fps), 5, 240);
    c->adaptive = !g_key_file_has_key(f, "power", "adaptive", NULL) || g_key_file_get_boolean(f, "power", "adaptive", NULL);
    c->windows = !g_key_file_has_key(f, "fluid", "windows", NULL) || g_key_file_get_boolean(f, "fluid", "windows", NULL);
    c->drift = number(f, "fluid", "drift", 0, 0, 1);
    c->interval = (int)number(f, "picture", "interval", 30, 1, 10080);
    c->slideshow = image_path(text(f, "picture", "slideshow", ""));
    if (!*c->slideshow) { g_free(c->slideshow); c->slideshow = NULL; }
    c->fade = number(f, "picture", "fade", .8f, 0, 10);
    c->image = image_path(text(f, "picture", "image", "auto"));
    c->fit = text(f, "picture", "fit", "auto");
    c->music = g_key_file_get_boolean(f, "music", "enabled", NULL);
    c->music_level = number(f, "music", "strength", 1, .1f, 4);

    c->monitors = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    c->paints = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    char **groups = g_key_file_get_groups(f, NULL);
    for (char **g = groups; *g; g++)
        if (g_str_has_prefix(*g, "monitor ")) {
            char *v = image_path(text(f, *g, "image", ""));
            if (*v) g_hash_table_insert(c->monitors, g_strdup(*g + 8), v);
            else g_free(v);
        } else if (g_str_has_prefix(*g, "paint ")) {
            FwLook *look = g_new(FwLook, 1);
            paint(f, *g, c->suit, look);
            look->hold = c->look.hold;
            g_hash_table_insert(c->paints, g_strdup(*g + 6), look);
        }
    g_strfreev(groups);
    g_key_file_free(f);
    return c;
}

void fw_config_free(FwConfig *c) {
    if (!c) return;
    g_free(c->image);
    g_free(c->fit);
    g_free(c->slideshow);
    g_hash_table_destroy(c->monitors);
    g_hash_table_destroy(c->paints);
    g_free(c);
}

const FwLook *fw_config_look(const FwConfig *c, const char *picture) {
    char *key = picture ? g_uri_escape_string(picture, "/ ", TRUE) : NULL;   // group names must not contain brackets
    const FwLook *own = key ? g_hash_table_lookup(c->paints, key) : NULL;
    g_free(key);
    return own ? own : &c->look;
}

void fw_config_use_preset(FwConfig *c, const char *name) {
    for (size_t i = 0; i < G_N_ELEMENTS(presets); i++)
        if (!strcmp(presets[i].name, name)) { float hold = c->look.hold; c->look = presets[i].look; c->look.hold = hold; if (!c->look.reach && !c->suit) c->look.reach = 1; c->detail = presets[i].detail; }
}

const char *fw_config_preset(int i) { return i < (int)G_N_ELEMENTS(presets) ? presets[i].name : NULL; }

void fw_config_print(const FwConfig *c, const char *picture) {
    const FwLook *look = fw_config_look(c, picture);
    for (size_t i = 0; i < G_N_ELEMENTS(sliders); i++) {
        char v[G_ASCII_DTOSTR_BUF_SIZE];   // always with a point, whatever the locale
        g_ascii_formatd(v, sizeof v, "%.3f", *(const float *)((const char *)look + sliders[i].at));
        g_print("%s=%s\n", sliders[i].key, v);
    }
    char v[G_ASCII_DTOSTR_BUF_SIZE];
    g_print("detail=%d\nfps=%d\nfps-battery=%d\n", c->detail, c->fps, c->fps_battery);
    g_print("fade=%s\n", g_ascii_formatd(v, sizeof v, "%.3f", c->fade));
    g_print("drift=%s\n", g_ascii_formatd(v, sizeof v, "%.3f", c->drift));
    g_print("depth-effect=%s\n", g_ascii_formatd(v, sizeof v, "%.3f", c->look.hold));
    g_print("suit=%d\n", c->suit);
    g_print("windows=%d\n", c->windows);
    g_print("adaptive=%d\nslideshow=%s\ninterval=%d\n", c->adaptive, c->slideshow ? c->slideshow : "", c->interval);
    g_print("music=%d\nstrength=%s\n", c->music, g_ascii_formatd(v, sizeof v, "%.3f", c->music_level));
    g_print("image=%s\nfit=%s\npresets=", c->image, c->fit);
    for (size_t i = 0; i < G_N_ELEMENTS(presets); i++) g_print("%s%s", i ? "," : "", presets[i].name);
    g_print("\n");
}

const char *fw_config_image(const FwConfig *c, const char *output) {
    const char *own = output ? g_hash_table_lookup(c->monitors, output) : NULL;
    return own ? own : c->image;
}

int fw_fit_parse(const char *name, FwFit *out) {
    static const struct { const char *name; FwFit fit; } names[] = {
        { "zoom", FW_ZOOM }, { "fit", FW_FIT }, { "stretch", FW_STRETCH }, { "center", FW_CENTER },
        { "tile", FW_TILE }, { "span", FW_SPAN },
        { "scaled", FW_FIT }, { "stretched", FW_STRETCH }, { "centered", FW_CENTER },
        { "wallpaper", FW_TILE }, { "spanned", FW_SPAN },
    };
    for (size_t i = 0; i < G_N_ELEMENTS(names); i++)
        if (!strcmp(names[i].name, name)) { *out = names[i].fit; return 1; }
    return 0;
}
