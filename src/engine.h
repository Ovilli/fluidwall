// The fluid itself. Needs a current OpenGL 4.3 context and nothing else: no
// windows, files or settings, so every desktop integration can share it.
//
// Lengths are in output heights, times in seconds, y points up.
#pragma once
#ifdef __cplusplus
extern "C" {
#endif

typedef struct FwEngine FwEngine;    // shaders, one per GL context
typedef struct FwPicture FwPicture;  // a wallpaper image on the GPU, reference counted
typedef struct FwSim FwSim;          // the fluid of one output

typedef struct {
    float brush;    // stirring radius
    float drag;     // how strongly the cursor grabs the paint, 0..1
    float swirl;    // how much it curls up
    float damping;  // how quickly it stops flowing
    float heal;     // how long the picture stays stirred
    float gloss;    // wet highlights, 0 = off (and free)
    float click;    // strength of click ripples, 0 = off
    float reach;    // how far paint may travel, in screen heights; 1 = any distance, 0 = as suits the picture
    float depth;    // bright paint is thicker and moves less, 0..1
    float hold;     // instead, for pictures with a depth map: near things stand still, 0..1
} FwLook;

typedef enum { FW_ZOOM, FW_FIT, FW_STRETCH, FW_CENTER, FW_TILE, FW_SPAN } FwFit;

// Where the picture goes. canvas is the output size in pixels, or for FW_SPAN
// the size of all outputs together with rect = this output's part of it (0..1).
typedef struct {
    FwFit fit;
    float canvas_w, canvas_h;
    float rect[4];
    float background[3];
} FwPlacement;

FwEngine *fw_engine_new(char **error);   // error: static string on failure
void fw_engine_free(FwEngine *e);
void fw_engine_begin(FwEngine *e);       // call before stepping/drawing: sets the GL state it relies on

// Pixels are 8 bit RGB(A), top row first. full_w/h is the size of the original file.
// near_in_alpha: the fourth channel is a depth map, 255 = nearest. reach: used when FwLook says 0.
FwPicture *fw_picture_new(const void *pixels, int w, int h, int stride, int channels, int full_w, int full_h,
                          int near_in_alpha, float reach);
FwPicture *fw_picture_ref(FwPicture *p);
void fw_picture_unref(FwPicture *p);

FwSim *fw_sim_new(FwEngine *e, int w, int h, int detail);   // detail: solver cells per height
void fw_sim_free(FwSim *s);
void fw_sim_detail(FwSim *s, int detail);                   // changes it without disturbing the picture
void fw_sim_show(FwSim *s, FwPicture *p, const FwPlacement *place, float fade_seconds);
void fw_sim_click(FwSim *s, float x, float y, float strength);
#define FW_MAX_STROKES 8
// Each stroke: from x, y, to x, y travelled in this step by the cursor or a finger,
// or by the middle of a window; then half its width and height.
void fw_sim_step(FwSim *s, const FwLook *look, const float strokes[][6], int count, float dt);
void fw_sim_draw(FwSim *s, const FwLook *look, unsigned framebuffer);
void fw_sim_reset(FwSim *s);             // back to the untouched picture, at once, also ending a fade
int fw_sim_moving(const FwSim *s);       // 0 once a frame would look like the last one
float fw_sim_quiet(const FwSim *s);      // seconds since last touched

#ifdef __cplusplus
}
#endif
