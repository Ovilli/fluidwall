#include "wallpaper.h"
#include <gio/gio.h>
#include <stdio.h>
#include <string.h>

static GSettings *background, *interface;   // NULL outside GNOME-like desktops

static GSettings *settings(const char *id) {
    GSettingsSchemaSource *src = g_settings_schema_source_get_default();
    GSettingsSchema *s = src ? g_settings_schema_source_lookup(src, id, TRUE) : NULL;
    if (!s) return NULL;   // g_settings_new would abort
    g_settings_schema_unref(s);
    return g_settings_new(id);
}

void fw_wallpaper_watch(void (*changed)(void)) {
    const char *desktop = g_getenv("XDG_CURRENT_DESKTOP");
    // The schema is often installed elsewhere too, where nobody maintains its value.
    if (!desktop || !(strstr(desktop, "GNOME") || strstr(desktop, "Unity") || strstr(desktop, "Budgie"))) return;
    background = settings("org.gnome.desktop.background");
    interface = settings("org.gnome.desktop.interface");
    if (background) g_signal_connect(background, "changed", G_CALLBACK(changed), NULL);
    if (interface) g_signal_connect(interface, "changed::color-scheme", G_CALLBACK(changed), NULL);
}

static void parse_color(const char *c, float out[3]) {
    unsigned v[3] = { 0, 0, 0 };
    int wide = strlen(c) == 13;
    sscanf(c, wide ? "#%4x%4x%4x" : "#%2x%2x%2x", &v[0], &v[1], &v[2]);
    for (int i = 0; i < 3; i++) out[i] = v[i] / (wide ? 65535.f : 255.f);
}

void fw_wallpaper_get(const FwConfig *c, const char *override, const char *output, FwWallpaper *w) {
    *w = (FwWallpaper){ .fit = FW_ZOOM };
    const char *image = override ? override : fw_config_image(c, output);
    int automatic = !strcmp(image, "auto");
    if (background) {
        char *fit = g_settings_get_string(background, "picture-options");
        char *color = g_settings_get_string(background, "primary-color");
        fw_fit_parse(fit, &w->fit);
        parse_color(color, w->background);
        if (automatic && strcmp(fit, "none")) {
            char *scheme = interface ? g_settings_get_string(interface, "color-scheme") : g_strdup("");
            char *uri = g_settings_get_string(background, strcmp(scheme, "prefer-dark") ? "picture-uri" : "picture-uri-dark");
            w->path = g_filename_from_uri(uri, NULL, NULL);
            g_free(uri);
            g_free(scheme);
        }
        g_free(fit);
        g_free(color);
    } else if (automatic) {
        const char *data = g_getenv("FLUIDWALL_DATA");
        w->path = g_build_filename(data ? data : DATADIR, "default.jpg", NULL);
    }
    if (!automatic) w->path = g_strdup(image);
    if (strcmp(c->fit, "auto") && !fw_fit_parse(c->fit, &w->fit)) g_printerr("fluidwall: config: unknown fit '%s'\n", c->fit);
}

void fw_wallpaper_clear(FwWallpaper *w) { g_free(w->path); w->path = NULL; }

int fw_wallpaper_same(const FwConfig *a, const FwConfig *b) {
    if (strcmp(a->image, b->image) || strcmp(a->fit, b->fit)) return 0;
    if (g_hash_table_size(a->monitors) != g_hash_table_size(b->monitors)) return 0;
    GHashTableIter it;
    gpointer k, v;
    g_hash_table_iter_init(&it, a->monitors);
    while (g_hash_table_iter_next(&it, &k, &v))
        if (g_strcmp0(g_hash_table_lookup(b->monitors, k), v)) return 0;
    return 1;
}
