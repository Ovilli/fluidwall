// X11: one desktop-type window per monitor, below everything, transparent to
// input. Mouse movement is noticed through XInput2 raw events; the position is
// only looked up once per frame.
#include "backend.h"
#include <epoxy/gl.h>
#include <epoxy/glx.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XInput2.h>
#include <X11/extensions/Xrandr.h>
#include <X11/extensions/shape.h>
#include <glib-unix.h>
#include <stdlib.h>

#define WIN(o) ((Window)(guintptr)(o)->window)

static Display *dpy;
static Window root;
static GLXContext ctx;
static int xi_op, rr_event, moved, clicked;
static guint layout_timer;

static Atom atom(const char *n) { return XInternAtom(dpy, n, False); }
static int xerror(Display *d, XErrorEvent *e) { (void)d; (void)e; return 0; }   // windows vanish mid-query

// Reads up to n 32 bit items of a property; returns how many there were.
static unsigned long property(Window w, const char *name, Atom type, long *out, unsigned long n) {
    Atom t; int f; unsigned long got = 0, left; unsigned char *d = NULL;
    if (XGetWindowProperty(dpy, w, atom(name), 0, n, False, type, &t, &f, &got, &left, &d) == Success && d) {
        if (f != 32) got = 0;
        for (unsigned long i = 0; i < got; i++) out[i] = ((long *)d)[i];
    } else got = 0;
    if (d) XFree(d);
    return got;
}

static gboolean layout_due(gpointer u) {
    (void)u;
    layout_timer = 0;
    int n = 0, same = 0;
    XRRMonitorInfo *mi = XRRGetMonitors(dpy, root, True, &n);
    for (int i = 0; i < n; i++)
        for (int k = 0; k < fw_output_count; k++) {
            FwOutput *o = fw_outputs[k];
            same += o->x == mi[i].x && o->y == mi[i].y && o->w == mi[i].width && o->h == mi[i].height;
        }
    if (mi) XRRFreeMonitors(mi);
    if (n != fw_output_count || same != n) fw_start_over("monitor layout changed");
    return G_SOURCE_REMOVE;
}

static gboolean on_x(gint fd, GIOCondition c, gpointer u) {
    (void)fd; (void)c; (void)u;
    while (XPending(dpy)) {
        XEvent e;
        XNextEvent(dpy, &e);
        if (e.type == GenericEvent && e.xcookie.extension == xi_op) {
            moved = 1;
            if (e.xcookie.evtype == XI_RawButtonPress && XGetEventData(dpy, &e.xcookie)) {
                clicked |= ((XIRawEvent *)e.xcookie.data)->detail <= 3;   // not the wheel
                XFreeEventData(dpy, &e.xcookie);
            }
        } else if (e.type == rr_event + RRScreenChangeNotify) {
            XRRUpdateConfiguration(&e);   // they come in bursts; compare once it is quiet
            if (layout_timer) g_source_remove(layout_timer);
            layout_timer = g_timeout_add(1500, layout_due, NULL);
        } else if (e.type == ConfigureNotify && !e.xconfigure.override_redirect && e.xconfigure.event == root) {
            XConfigureEvent *w = &e.xconfigure;
            long s[4] = { 0 };   // the invisible border with the shadow: left, right, top, bottom
            property(w->window, "_GTK_FRAME_EXTENTS", XA_CARDINAL, s, 4);
            fw_window(w->window, w->x + s[0], w->y + s[2], w->width - s[0] - s[1], w->height - s[2] - s[3]);
        } else if (e.type == UnmapNotify) {
            fw_window_gone(e.xunmap.window);
        } else if (e.type == Expose && e.xexpose.count == 0) {
            for (int i = 0; i < fw_output_count; i++)
                if (WIN(fw_outputs[i]) == e.xexpose.window) fw_repaint(fw_outputs[i]);
        }
    }
    if (moved) fw_wake();
    return G_SOURCE_CONTINUE;
}

// Drawing calls can pull events off the socket; hand those out before sleeping.
static gboolean queued(GSource *s, gint *timeout) { (void)s; *timeout = -1; return XPending(dpy) > 0; }
static gboolean drain(GSource *s, GSourceFunc f, gpointer u) { (void)s; (void)f; return on_x(0, 0, u); }
static GSourceFuncs queue_funcs = { .prepare = queued, .dispatch = drain };

static Window make_window(const FwOutput *o, XVisualInfo *vi, Colormap cmap) {
    XSetWindowAttributes a = { .colormap = cmap, .event_mask = ExposureMask };
    Window w = XCreateWindow(dpy, root, o->x, o->y, o->w, o->h, 0, vi->depth, InputOutput,
                             vi->visual, CWColormap | CWEventMask | CWBorderPixel, &a);
    Atom type = atom("_NET_WM_WINDOW_TYPE_DESKTOP");
    XChangeProperty(dpy, w, atom("_NET_WM_WINDOW_TYPE"), XA_ATOM, 32, PropModeReplace, (void *)&type, 1);
    long nobypass = 2;   // never let the compositor hand the screen to us
    XChangeProperty(dpy, w, atom("_NET_WM_BYPASS_COMPOSITOR"), XA_CARDINAL, 32, PropModeReplace, (void *)&nobypass, 1);
    XSizeHints sh = { .flags = USPosition | USSize, .x = o->x, .y = o->y, .width = o->w, .height = o->h };
    XWMHints wh = { .flags = InputHint, .input = False };
    XClassHint ch = { (char *)"fluidwall", (char *)"Fluidwall" };
    XSetWMProperties(dpy, w, NULL, NULL, NULL, 0, &sh, &wh, &ch);
    XStoreName(dpy, w, "Fluid wallpaper");
    // Clicks fall through to the desktop, so its right-click menu still works.
    XShapeCombineRectangles(dpy, w, ShapeInput, 0, 0, NULL, 0, ShapeSet, Unsorted);
    return w;
}

static int open_x11(const char **why) {
    if (!(dpy = XOpenDisplay(NULL))) return 0;
    XSetErrorHandler(xerror);
    root = DefaultRootWindow(dpy);
    int ev, er, maj = 2, min = 2;
    if (!XQueryExtension(dpy, "XInputExtension", &xi_op, &ev, &er) || !XRRQueryExtension(dpy, &rr_event, &er)) {
        *why = "the X server lacks XInput2 or RandR";
        return 0;
    }
    XIQueryVersion(dpy, &maj, &min);
    Atom lock = atom("_FLUIDWALL_INSTANCE");   // released when we exit or start over
    if (XGetSelectionOwner(dpy, lock) != None) fw_quit("already running");
    XSetSelectionOwner(dpy, lock, XCreateSimpleWindow(dpy, root, -1, -1, 1, 1, 0, 0, 0), CurrentTime);

    XRRSelectInput(dpy, root, RRScreenChangeNotifyMask);
    while (!fw_output_count) {   // none while e.g. the lid is closed
        int n = 0;
        XRRMonitorInfo *mi = XRRGetMonitors(dpy, root, True, &n);
        for (int i = 0; i < n; i++) {
            if (mi[i].width < 64 || mi[i].height < 64) continue;
            char *name = XGetAtomName(dpy, mi[i].name);
            fw_add_output(name ? name : "", mi[i].x, mi[i].y, mi[i].width, mi[i].height, mi[i].width, mi[i].height);
            if (name) XFree(name);
        }
        if (mi) XRRFreeMonitors(mi);
        if (!fw_output_count) g_usleep(2000000);
    }

    int attr[] = { GLX_RENDER_TYPE, GLX_RGBA_BIT, GLX_DRAWABLE_TYPE, GLX_WINDOW_BIT, GLX_DOUBLEBUFFER, True,
                   GLX_RED_SIZE, 8, GLX_GREEN_SIZE, 8, GLX_BLUE_SIZE, 8, GLX_ALPHA_SIZE, 0, GLX_DEPTH_SIZE, 0, None };
    int n = 0;
    GLXFBConfig *cfg = glXChooseFBConfig(dpy, DefaultScreen(dpy), attr, &n), pick = NULL;
    XVisualInfo *vi = NULL;
    for (int i = 0; i < n && !vi; i++) {
        vi = glXGetVisualFromFBConfig(dpy, cfg[i]);
        if (vi && vi->depth != 24) { XFree(vi); vi = NULL; }   // 32 bit would be see-through
        pick = cfg[i];
    }
    if (!vi) { *why = "no usable GLX config"; return 0; }
    Colormap cmap = XCreateColormap(dpy, root, vi->visual, AllocNone);
    for (int i = 0; i < fw_output_count; i++)
        fw_outputs[i]->window = (void *)(guintptr)make_window(fw_outputs[i], vi, cmap);
    int ca[] = { GLX_CONTEXT_MAJOR_VERSION_ARB, 4, GLX_CONTEXT_MINOR_VERSION_ARB, 3,
                 GLX_CONTEXT_PROFILE_MASK_ARB, GLX_CONTEXT_CORE_PROFILE_BIT_ARB,
                 // Must stay last: dropped below if the driver refuses.
                 GLX_CONTEXT_RESET_NOTIFICATION_STRATEGY_ARB, GLX_LOSE_CONTEXT_ON_RESET_ARB, None };
    ctx = glXCreateContextAttribsARB(dpy, pick, NULL, True, ca);
    if (!ctx) { ca[6] = None; ctx = glXCreateContextAttribsARB(dpy, pick, NULL, True, ca); }
    XFree(vi);
    XFree(cfg);
    if (!ctx) fw_quit("OpenGL 4.3 is not available, leaving the normal wallpaper alone");
    int paced = epoxy_has_glx_extension(dpy, DefaultScreen(dpy), "GLX_EXT_swap_control");
    for (int i = fw_output_count - 1; i >= 0; i--) {
        if (!glXMakeCurrent(dpy, WIN(fw_outputs[i]), ctx)) { *why = "cannot use OpenGL"; return 0; }
        if (paced) glXSwapIntervalEXT(dpy, WIN(fw_outputs[i]), 0);   // app.c has its own timer
    }
    g_unix_fd_add(ConnectionNumber(dpy), G_IO_IN, on_x, NULL);
    g_source_attach(g_source_new(&queue_funcs, sizeof(GSource)), NULL);
    return 1;
}

static void close_x11(void) { XCloseDisplay(dpy); }
static void current(FwOutput *o) { glXMakeCurrent(dpy, WIN(o), ctx); }
static void present(FwOutput *o) { glXSwapBuffers(dpy, WIN(o)); }
static int ready(FwOutput *o) { (void)o; return 1; }

static int is_desktop(Window w) {
    long type;
    return property(w, "_NET_WM_WINDOW_TYPE", XA_ATOM, &type, 1) && (Atom)type == atom("_NET_WM_WINDOW_TYPE_DESKTOP");
}

static void show(FwOutput *o, int visible) {
    if (visible) XMapWindow(dpy, WIN(o)); else XUnmapWindow(dpy, WIN(o));
    // Desktop icons in a see-through window belong above us. File managers that
    // paint a background of their own would hide us, so stay above those.
    long win[256];
    unsigned long n = visible ? property(root, "_NET_CLIENT_LIST", XA_WINDOW, win, 256) : 0;
    while (n--) {
        XWindowAttributes wa;
        if (is_desktop(win[n]) && XGetWindowAttributes(dpy, win[n], &wa) && wa.depth == 32) { XLowerWindow(dpy, WIN(o)); break; }
    }
    XFlush(dpy);
}

// Do the windows together hide the whole monitor, apart from panels and the
// narrow gaps that tiling leaves around them?
static int covered(FwOutput *o) {
    long win[256], here = -1, area[4], v[16];
    unsigned long n = property(root, "_NET_CLIENT_LIST_STACKING", XA_WINDOW, win, 256);
    property(root, "_NET_CURRENT_DESKTOP", XA_CARDINAL, &here, 1);
    int l = o->x, t = o->y, r = o->x + o->w, b = o->y + o->h, gap = o->h / 45;   // 24 pixels in full HD
    if (property(root, "_NET_WORKAREA", XA_CARDINAL, area, 4) == 4) {
        l = MAX(l, (int)area[0]); t = MAX(t, (int)area[1]);
        r = MIN(r, (int)(area[0] + area[2])); b = MIN(b, (int)(area[1] + area[3]));
    }
    if (l >= r || t >= b) return 0;
    Region all = XCreateRegion();
    while (n--) {
        XWindowAttributes wa;
        int x, y, hidden = 0;
        Window child;
        if (!XGetWindowAttributes(dpy, win[n], &wa) || wa.map_state != IsViewable ||
            !XTranslateCoordinates(dpy, win[n], root, 0, 0, &x, &y, &child)) continue;
        if (is_desktop(win[n])) continue;
        if (property(win[n], "_NET_WM_DESKTOP", XA_CARDINAL, v, 1) && here >= 0 && v[0] != here && (v[0] & 0xffffffff) != 0xffffffff) continue;
        unsigned long states = property(win[n], "_NET_WM_STATE", XA_ATOM, v, 16);
        for (unsigned long i = 0; i < states; i++) hidden |= (Atom)v[i] == atom("_NET_WM_STATE_HIDDEN");
        if (hidden) continue;
        int x1 = x + wa.width, y1 = y + wa.height;
        if (property(win[n], "_NET_FRAME_EXTENTS", XA_CARDINAL, v, 4) == 4) { x -= v[0]; x1 += v[1]; y -= v[2]; y1 += v[3]; }
        // The invisible border with the shadow does not hide anything.
        if (property(win[n], "_GTK_FRAME_EXTENTS", XA_CARDINAL, v, 4) == 4) { x += v[0]; x1 -= v[1]; y += v[2]; y1 -= v[3]; }
        x = MAX(x - gap, l); y = MAX(y - gap, t); x1 = MIN(x1 + gap, r); y1 = MIN(y1 + gap, b);
        if (x >= x1 || y >= y1) continue;
        XRectangle rect = { (short)x, (short)y, (unsigned short)(x1 - x), (unsigned short)(y1 - y) };
        XUnionRectWithRegion(&rect, all, all);
    }
    int whole = XRectInRegion(all, l, t, (unsigned)(r - l), (unsigned)(b - t)) == RectangleIn;
    XDestroyRegion(all);
    return whole;
}

static void listen_x11(int on) {
    unsigned char bits[XIMaskLen(XI_LASTEVENT)] = { 0 };
    if (on) {
        XISetMask(bits, XI_RawMotion);
        XISetMask(bits, XI_RawButtonPress);
    }
    XIEventMask em = { XIAllMasterDevices, sizeof bits, bits };
    XISelectEvents(dpy, root, &em, 1);
    XSelectInput(dpy, root, on ? SubstructureNotifyMask : NoEventMask);   // windows being moved
    XFlush(dpy);
    moved = clicked = 0;
}

static Window wm_window(void) {
    long w = None;
    return property(root, "_NET_SUPPORTING_WM_CHECK", XA_WINDOW, &w, 1) ? (Window)w : None;
}

// Is the cursor over bare wallpaper? Our windows are transparent to input, so
// there the topmost window is none at all or one of the compositor's own (same
// X client id bits as the window manager's check window), or desktop icons.
static int bare(int *x, int *y) {
    static Window wm;
    if (!wm) wm = wm_window();
    Window r, child;
    int wx, wy;
    unsigned mask;
    if (!XQueryPointer(dpy, root, &r, &child, x, y, &wx, &wy, &mask)) return 0;
    if (child == None || ((child ^ wm) & ~0x1fffffUL) == 0) return 1;
    wm = wm_window();   // the desktop shell may have restarted
    return ((child ^ wm) & ~0x1fffffUL) == 0 || is_desktop(child);
}

static int in_workarea(int x, int y) {   // i.e. not on a panel
    long a[4];
    return property(root, "_NET_WORKAREA", XA_CARDINAL, a, 4) != 4 ||
           (x >= a[0] && y >= a[1] && x < a[0] + a[2] && y < a[1] + a[3]);
}

static void read_pointer(FwPointer *p) {
    int x, y;
    p->moved = moved;
    if (moved && bare(&x, &y))
        for (int i = 0; i < fw_output_count; i++) {
            FwOutput *o = fw_outputs[i];
            if (x < o->x || y < o->y || x >= o->x + o->w || y >= o->y + o->h) continue;
            p->over = o;
            p->x = (float)(x - o->x) / o->h;
            p->y = 1 - (float)(y - o->y) / o->h;
            p->clicked = clicked && in_workarea(x, y);
        }
    moved = clicked = 0;
}

const FwBackend fw_x11 = { "x11", open_x11, close_x11, show, current, present, ready, covered, listen_x11, read_pointer };
