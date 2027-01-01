// What a windowing system has to provide. Implemented by x11.c and wayland.c.
#pragma once
#include "engine.h"

typedef struct {
    char *name;               // connector, e.g. "HDMI-A-1"
    int x, y, lw, lh;         // place in the desktop layout
    int w, h;                 // pixels to render
    void *window;             // owned by the backend
    // owned by app.c:
    FwSim *sim;
    char *picture;            // path of what it shows
    const FwLook *look;       // belongs to the config
    int has_prev;
    float px, py;
    float window_stroke[6];   // how far a dragged window came since the last frame
    int window_moved;
    int covered;              // when last looked
} FwOutput;

typedef struct {
    int moved;                // anything happened since the last call
    FwOutput *over;           // output whose bare wallpaper the cursor is on, or NULL
    float x, y;               // there, in output heights, y up
    int clicked;
} FwPointer;

typedef struct {
    const char *name;
    // Connects, creates hidden windows and makes a GL context current. Returns
    // 0 if this windowing system is not there. *why explains a fatal problem.
    int (*open)(const char **why);
    void (*close)(void);      // before starting over
    void (*show)(FwOutput *o, int visible);
    void (*current)(FwOutput *o);
    void (*present)(FwOutput *o);
    int (*ready)(FwOutput *o);          // may another frame be drawn now?
    int (*covered)(FwOutput *o);        // do windows hide it, but for narrow gaps?
    void (*listen)(int on);             // receive mouse events at all?
    void (*pointer)(FwPointer *p);
} FwBackend;

extern const FwBackend fw_x11, fw_wayland;

// Services of app.c for backends.
FwOutput *fw_add_output(const char *name, int x, int y, int lw, int lh, int w, int h);
extern FwOutput *fw_outputs[];
extern int fw_output_count;
void fw_wake(void);                        // input arrived or a frame can be drawn
void fw_finger(int id, FwOutput *o, float x, float y);   // touch: down or moved there; o NULL: lifted
void fw_window(unsigned long id, double x, double y, double w, double h);   // a window is there now, in the desktop layout
void fw_window_gone(unsigned long id);
void fw_repaint(FwOutput *o);              // contents were lost
void fw_resized(FwOutput *o);              // o->w/h changed
void fw_start_over(const char *why);       // layout changed; happens when not dormant
void fw_quit(const char *why);             // clean exit, systemd will not restart us
