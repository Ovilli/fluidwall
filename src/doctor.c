#include "doctor.h"
#include "config.h"
#include "egl.h"
#include "image.h"
#include "session.h"
#include "wallpaper.h"
#include <X11/Xlib.h>
#include <epoxy/gl.h>
#include <gio/gio.h>
#include <string.h>
#include <sys/utsname.h>
#include <unistd.h>
#include <wayland-client.h>

#define EXTENSION "fluidwall@ovilli.github.io"
static int problems;

static void say(const char *mark, const char *format, va_list ap) {
    char *s = g_strdup_vprintf(format, ap), **parts = g_strsplit(s, g_get_home_dir(), -1), *safe = g_strjoinv("~", parts);
    g_print("%-8s %s\n", mark, safe);
    g_free(safe); g_strfreev(parts); g_free(s);
}
G_GNUC_PRINTF(1, 2) static void info(const char *f, ...) { va_list a; va_start(a, f); say("", f, a); va_end(a); }
G_GNUC_PRINTF(1, 2) static void good(const char *f, ...) { va_list a; va_start(a, f); say("ok", f, a); va_end(a); }
G_GNUC_PRINTF(1, 2) static void bad(const char *f, ...) { va_list a; va_start(a, f); say("PROBLEM", f, a); va_end(a); problems++; }
G_GNUC_PRINTF(1, 2) static void fix(const char *f, ...) { va_list a; va_start(a, f); say("   try:", f, a); va_end(a); }

static char *run(const char *command) {   // its output, "" if it cannot be run
    char *out = NULL;
    if (!g_spawn_command_line_sync(command, &out, NULL, NULL, NULL)) return g_strdup("");
    return g_strstrip(g_utf8_make_valid(out, -1));
}

static int running(void) {   // apart from this process
    char *command = g_strdup_printf("pgrep -u %d -x fluidwall", (int)getuid()), *out = run(command);
    char **pids = g_strsplit(out, "\n", -1);
    int n = 0;
    for (char **p = pids; *p; p++) n += **p && atoi(*p) != getpid();
    g_strfreev(pids); g_free(out); g_free(command);
    return n;
}

static void graphics_cards(void) {
    GDir *d = g_dir_open("/dev/dri", 0, NULL);
    int n = 0;
    for (const char *name; d && (name = g_dir_read_name(d));) {
        if (!g_str_has_prefix(name, "renderD")) continue;
        char *link = g_strdup_printf("/sys/class/drm/%s/device/driver", name), *driver = g_file_read_link(link, NULL);
        char *id = g_strdup_printf("/sys/class/drm/%s/device/uevent", name), *text = NULL, *pci = NULL;
        if (g_file_get_contents(id, &text, NULL, NULL) && (pci = strstr(text, "PCI_ID="))) *strchrnul(pci, '\n') = 0;
        info("graphics card: %s %s", driver ? strrchr(driver, '/') + 1 : "unknown driver", pci ? pci + 7 : "");
        char *node = g_build_filename("/dev/dri", name, NULL);
        if (access(node, R_OK | W_OK)) {
            bad("no permission to use %s", node);
            fix("sudo usermod -aG render,video $USER, then log out and in");
        }
        g_free(node); g_free(text); g_free(id); g_free(driver); g_free(link);
        n++;
    }
    if (d) g_dir_close(d);
    if (!n) info("graphics card: none found");
}

static void graphics(EGLenum platform, void *display) {
    EGLConfig config;
    EGLDisplay d = fw_egl_display(platform, display);
    EGLContext c = d ? fw_egl_context(d, EGL_WINDOW_BIT, &config) : EGL_NO_CONTEXT;
    if (!c || !eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, c)) {
        bad("OpenGL 4.3 is not available: the graphics card is too old or its driver is missing");
        return;
    }
    const char *gpu = (const char *)glGetString(GL_RENDERER);
    info("OpenGL: %s, %s", gpu, (const char *)glGetString(GL_VERSION));
    char *error = NULL;
    if (fw_software(gpu)) {
        bad("no graphics acceleration, so the wallpaper stays off");
        fix("install the driver of the graphics card (Debian: libgl1-mesa-dri, or nvidia-driver)");
    } else if (!fw_engine_new(&error)) {
        bad("the graphics driver rejects the fluid: %s", error);
    } else {
        good("graphics can draw the fluid");
    }
}

static void global(void *found, struct wl_registry *r, uint32_t id, const char *name, uint32_t version) {
    (void)r; (void)id; (void)version;
    if (!strcmp(name, "zwlr_layer_shell_v1")) *(int *)found = 1;
}
static void gone(void *d, struct wl_registry *r, uint32_t id) { (void)d; (void)r; (void)id; }

static void extension(void) {
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    GVariant *r = bus ? g_dbus_connection_call_sync(bus, "org.gnome.Shell", "/org/gnome/Shell",
        "org.gnome.Shell.Extensions", "GetExtensionInfo", g_variant_new("(s)", EXTENSION), G_VARIANT_TYPE("(a{sv})"),
        G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL) : NULL;
    if (!r) { bad("GNOME does not answer questions about its extensions"); return; }
    GVariant *dict = g_variant_get_child_value(r, 0);
    double state = 0;
    const char *error = "";
    if (!g_variant_lookup(dict, "state", "d", &state)) {
        bad("GNOME does not know the Fluidwall extension");
        fix("log out and in once after installing");
    } else if (state == 1) {
        good("GNOME extension is on");
    } else if (state == 3) {
        g_variant_lookup(dict, "error", "&s", &error);
        bad("the GNOME extension failed: %s", error);
    } else if (state == 4) {
        bad("the GNOME extension does not support this version of GNOME yet");
    } else {
        bad("the GNOME extension is off");
        fix("gnome-extensions enable " EXTENSION);
    }
    g_variant_unref(dict);
    g_variant_unref(r);
}

static void picture(void) {
    char *path = fw_config_path();
    GKeyFile *f = g_key_file_new();
    GError *e = NULL;
    if (g_file_test(path, G_FILE_TEST_EXISTS)) {
        if (g_key_file_load_from_file(f, path, G_KEY_FILE_NONE, &e)) good("settings file can be read");
        else { bad("the settings file is damaged: %s", e->message); fix("correct or delete %s", path); g_clear_error(&e); }
    }
    g_key_file_unref(f);
    FwConfig *c = fw_config_load(path);
    info("settings: detail %d, %d fps, %d on battery, adaptive %s, drift %s, slideshow %s, music %s", c->detail, c->fps,
         c->fps_battery, c->adaptive ? "on" : "off", c->drift > 0 ? "on" : "off", c->slideshow ? "on" : "off", c->music ? "on" : "off");
    FwWallpaper w;
    fw_wallpaper_open();
    fw_wallpaper_get(c, NULL, "", &w);
    int width, height;
    FwPlacement at = { .fit = FW_ZOOM, .canvas_w = 640, .canvas_h = 360 };
    GdkPixbuf *pb = w.path ? fw_image_load(w.path, &at, 8192, &width, &height, &e) : NULL;
    if (pb) good("picture can be read, %d x %d", width, height);
    else {
        bad("there is no picture to show%s", w.path ? ": the file is missing, damaged or of an unknown type" : "");
        fix("choose one in the Fluid Wallpaper settings");
    }
    g_clear_error(&e);
    if (pb) g_object_unref(pb);
    fw_wallpaper_clear(&w);
    fw_config_free(c);
    g_free(path);
}

static void process(int gnome) {
    char *active = run("systemctl --user is-active fluidwall"), *enabled = run("systemctl --user is-enabled fluidwall");
    if (running()) good("the wallpaper is running");
    else if (gnome) bad("the wallpaper is not running");
    else {
        bad("the wallpaper is not running (service: %s, %s)", *active ? active : "unknown", *enabled ? enabled : "not installed");
        fix("systemctl --user enable --now fluidwall");
    }
    if (!gnome && running() && !strcmp(active, "active") && strcmp(enabled, "enabled"))
        info("it will not start by itself at login: systemctl --user enable fluidwall");
    g_free(active); g_free(enabled);
    char *home = g_build_filename(g_get_home_dir(), ".local/bin/fluidwall", NULL);
    if (!access(home, X_OK) && !access("/usr/bin/fluidwall", X_OK)) {
        bad("installed twice, in %s and /usr/bin: the older one may be used", home);
        fix("remove the one you do not want");
    }
    g_free(home);
}

static void log_lines(void) {
    char *out = run("journalctl --user -u fluidwall -b -n 60 -o cat --no-pager -q"), **lines = g_strsplit(out, "\n", -1);
    guint n = g_strv_length(lines), first = 1;
    for (guint i = n > 25 ? n - 25 : 0; i < n; i++) {
        // Only our own messages, and none with the name of a picture.
        if (!g_str_has_prefix(lines[i], "fluidwall: ") || strchr(lines[i], '/')) continue;
        if (first) info("last messages:");
        first = 0;
        info("  %s", lines[i] + 11);
    }
    g_strfreev(lines); g_free(out);
}

static void nothing(void) {}
static void nothing1(int on) { (void)on; }

int fw_doctor(void) {
    struct utsname u;
    char *os = g_get_os_info(G_OS_INFO_KEY_PRETTY_NAME);
    const char *desktop = g_getenv("XDG_CURRENT_DESKTOP"), *type = g_getenv("XDG_SESSION_TYPE");
    uname(&u);
    info("fluidwall " VERSION " on %s, Linux %s, %s", os ? os : "unknown system", u.release, u.machine);
    info("desktop: %s, %s", desktop ? desktop : "unknown", type ? type : "unknown session type");
    g_free(os);
    graphics_cards();

    int layers = 0, kde = desktop && strstr(desktop, "KDE"), gnome = 0;
    struct wl_display *wayland = wl_display_connect(NULL);
    Display *x11 = wayland ? NULL : XOpenDisplay(NULL);
    if (wayland) {
        static const struct wl_registry_listener events = { global, gone };
        wl_registry_add_listener(wl_display_get_registry(wayland), &events, &layers);
        wl_display_roundtrip(wayland);
        graphics(EGL_PLATFORM_WAYLAND_KHR, wayland);
    } else if (x11) {
        graphics(EGL_PLATFORM_X11_KHR, x11);
    } else {
        bad("no desktop to talk to");
        fix("run this in a terminal on the desktop, not over ssh or with sudo");
    }
    gnome = wayland && !layers && desktop && strstr(desktop, "GNOME");
    if (kde) info("KDE Plasma: right-click the desktop, Desktop and Wallpaper, wallpaper type Fluid");
    else if (gnome) extension();
    else if (wayland && !layers) bad("this Wayland desktop does not let programs draw the wallpaper (no layer shell)");
    if (!kde && (wayland || x11)) process(gnome);
    picture();
    static const FwSessionEvents none = { nothing1, nothing };
    fw_session_watch(&none);   // says so if the screen lock cannot be seen
    log_lines();
    g_print("\n%s\n", problems == 0 ? "No problem found. For a thorough test of the graphics: fluidwall --test"
                      : problems == 1 ? "1 problem found." : "Several problems found, start with the first.");
    return problems > 0;
}
