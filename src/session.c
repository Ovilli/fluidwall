#include "session.h"
#include <gio/gio.h>
#include <string.h>

#define LOGIN "org.freedesktop.login1"
#define ROOT  "/org/freedesktop/login1"
#define PROPS "org.freedesktop.DBus.Properties"

static GDBusConnection *bus;
static const FwSessionEvents *events;
static char *session;    // object path, NULL if unknown
static int dormant;
static guint wake_timer;

static GVariant *call(const char *path, const char *iface, const char *method, GVariant *args, const char *type) {
    return g_dbus_connection_call_sync(bus, LOGIN, path, iface, method, args, G_VARIANT_TYPE(type),
                                       G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL);
}

static GVariant *property(const char *path, const char *name, const GVariantType *type) {
    GVariant *r = call(path, PROPS, "Get", g_variant_new("(ss)", LOGIN ".Session", name), "(v)"), *v = NULL;
    if (!r) return NULL;
    g_variant_get(r, "(v)", &v);
    g_variant_unref(r);
    if (g_variant_is_of_type(v, type)) return v;
    g_variant_unref(v);
    return NULL;
}

static int flag(const char *name, int fallback) {
    GVariant *v = property(session, name, G_VARIANT_TYPE_BOOLEAN);
    if (!v) return fallback;
    int on = g_variant_get_boolean(v);
    g_variant_unref(v);
    return on;
}

static int in_background(void) { return flag("LockedHint", 0) || !flag("Active", 1); }

static gboolean wake(gpointer u) {
    (void)u;
    wake_timer = 0;
    if (dormant && !in_background()) {
        g_printerr("fluidwall: awake\n");
        dormant = 0;
        events->dormant(0);
    }
    return G_SOURCE_REMOVE;
}

static void session_signal(GDBusConnection *c, const char *sender, const char *path, const char *iface,
                           const char *signal, GVariant *v, gpointer u) {
    (void)c; (void)sender; (void)path; (void)iface; (void)signal; (void)v; (void)u;
    if (wake_timer) { g_source_remove(wake_timer); wake_timer = 0; }
    if (in_background()) {
        if (dormant) return;
        g_printerr("fluidwall: locked or in background, dormant\n");
        dormant = 1;
        events->dormant(1);
    } else if (dormant) {
        wake_timer = g_timeout_add(3000, wake, NULL);   // let the desktop finish unlocking first
    }
}

static gboolean resumed(gpointer u) { (void)u; events->resumed(); return G_SOURCE_REMOVE; }
static void sleep_signal(GDBusConnection *c, const char *sender, const char *path, const char *iface,
                         const char *signal, GVariant *v, gpointer u) {
    (void)c; (void)sender; (void)path; (void)iface; (void)signal; (void)u;
    gboolean going_down = TRUE;
    if (g_variant_is_of_type(v, G_VARIANT_TYPE("(b)"))) g_variant_get(v, "(b)", &going_down);
    if (!going_down) g_timeout_add(2000, resumed, NULL);
}

static char *session_path(const char *id) {
    char *path = NULL;
    GVariant *r = call(ROOT, LOGIN ".Manager", "GetSession", g_variant_new("(s)", id), "(o)");
    if (r) { g_variant_get(r, "(o)", &path); g_variant_unref(r); }
    return path;
}

int fw_session_watch(const FwSessionEvents *e) {
    events = e;
    bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, NULL);
    if (!bus) return 0;
    g_dbus_connection_set_exit_on_close(bus, FALSE);
    g_dbus_connection_signal_subscribe(bus, LOGIN, LOGIN ".Manager", "PrepareForSleep", ROOT, NULL,
                                       G_DBUS_SIGNAL_FLAGS_NONE, sleep_signal, NULL, NULL);
    // A systemd user service belongs to no session itself; "auto" is then the user's graphical one.
    const char *id = g_getenv("XDG_SESSION_ID");
    if (id && *id) session = session_path(id);
    if (!session) {
        GVariant *v = property(ROOT "/session/auto", "Id", G_VARIANT_TYPE_STRING);
        if (v) { session = session_path(g_variant_get_string(v, NULL)); g_variant_unref(v); }
    }
    if (!session) {
        g_printerr("fluidwall: login session unknown, cannot see the screen lock\n");
        return 0;
    }
    g_dbus_connection_signal_subscribe(bus, LOGIN, PROPS, "PropertiesChanged", session, NULL,
                                       G_DBUS_SIGNAL_FLAGS_NONE, session_signal, NULL, NULL);
    return dormant = in_background();
}

int fw_on_battery(void) {
    int mains = 0, online = 0;
    GDir *dir = g_dir_open("/sys/class/power_supply", 0, NULL);
    for (const char *n; dir && (n = g_dir_read_name(dir));) {
        char *t = g_build_filename("/sys/class/power_supply", n, "type", NULL);
        char *o = g_build_filename("/sys/class/power_supply", n, "online", NULL), *type = NULL, *on = NULL;
        if (g_file_get_contents(t, &type, NULL, NULL) && g_str_has_prefix(type, "Mains")) {
            mains = 1;
            if (g_file_get_contents(o, &on, NULL, NULL) && on[0] == '1') online = 1;
        }
        g_free(t); g_free(o); g_free(type); g_free(on);
    }
    if (dir) g_dir_close(dir);
    return mains && !online;
}
