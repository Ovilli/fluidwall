// Stable fluids on a small grid (Stam 1999; GPU Gems ch. 38). The solver passes
// follow Pavel Dobryakov's WebGL-Fluid-Simulation (MIT). Instead of dye, the
// fluid carries a displacement map through which the picture is sampled, so it
// stays sharp and can relax back to the original.
#include "engine.h"
#include <epoxy/gl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAP_DIV     4      // displacement map = output size / MAP_DIV
#define JACOBI      16
#define MAX_SPEED   2.5f   // cursor speed clamp
#define MAX_CLICKS  8      // also in the FS_MAP shader
#define CLICK_LIFE  2.0f
#define SETTLE      3.0f   // at rest after this many heal times

typedef struct { GLuint tex, fbo; int w, h; } Target;
struct FwEngine { GLuint vao, vel, curl, swirl, div, prs, grad, map, draw; };
struct FwPicture { GLuint tex; int full_w, full_h, refs, depth; float reach; };
typedef struct { FwPicture *pic; float xf[4], bg[3]; int edge; } Layer;
struct FwSim {
    FwEngine *e;
    int w, h;
    Target vel[2], prs[2], map[2], curl, div;
    float clicks[MAX_CLICKS][4];   // x, y, age, strength
    Layer now, old;
    float fade, fade_rate;         // old -> now, 0..1
    float quiet;
    int moving;
};

// ---- shaders --------------------------------------------------------------
static const char *VS =
    "#version 430 core\n"
    "out vec2 uv;\n"
    "void main(){ uv = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);\n"
    "  gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0); }\n";

// Uniform locations are fixed so that nothing is looked up per frame.
enum { U_PX, U_ASP, U_DT, U_3, U_4, U_5, U_6, U_7, U_8, U_9, U_10, U_HOLD = 12, U_HOLD_XF = 13, U_REACH = 14, U_SEG = 16, U_MV = 24, U_EXT = 32 };
#define U(n) "layout(location=" #n ") uniform "
#define TEX_A "layout(binding=0) uniform sampler2D a;\n"
#define TEX_B "layout(binding=1) uniform sampler2D b;\n"
#define TEX_P "layout(binding=2) uniform sampler2D pic;\n"
#define TEX_Q "layout(binding=3) uniform sampler2D old;\n"
#define HEAD "#version 430 core\nin vec2 uv; out vec4 o;\n" U(0) "vec2 px;" U(1) "float asp;" U(2) "float dt;\n" \
    "bool bad(vec2 v){ return any(isnan(v))||any(isinf(v)); }\n"
#define NEIGH(s, c) \
    "float L=texture(" s ",uv-vec2(px.x,0))." c ", R=texture(" s ",uv+vec2(px.x,0))." c ";\n" \
    "float B=texture(" s ",uv-vec2(0,px.y))." c ", T=texture(" s ",uv+vec2(0,px.y))." c ";\n"

// Advect velocity, then drag it towards the velocity of each stroke along the
// segment it travelled. Near or bright paint can be thicker: grabbed less, stops sooner.
static const char *FS_VEL = HEAD TEX_A TEX_B TEX_P
    U(3) "int count;" U(4) "int near;" U(5) "float drag;" U(6) "float brush;" U(7) "float decay;" U(8) "float depth;" U(9) "vec4 xf;\n"
    U(16) "vec4 seg[8];" U(24) "vec2 mv[8];" U(32) "vec2 ext[8];\n"
    "void main(){ vec2 s=vec2(asp,1); vec2 v=texture(a, uv - dt*texture(a,uv).xy/s).xy; float thick=0.;\n"
    "  if(depth>0.){ vec2 q=uv+texture(b,uv).xy/s; vec4 c=textureLod(pic,vec2(q.x,1.-q.y)*xf.xy+xf.zw,4.);\n"
    "    thick=depth*(near!=0?c.a:smoothstep(.05,.8,dot(c.rgb,vec3(.3,.59,.11)))); }\n"
    "  v*=exp(-decay*(1.+4.*thick)*dt);\n"
    "  for(int i=0;i<count;i++){ vec2 p=uv*s-seg[i].xy, ab=seg[i].zw-seg[i].xy;\n"
    "    vec2 d=p-ab*clamp(dot(p,ab)/max(dot(ab,ab),1e-9),0.,1.); d=max(abs(d)-ext[i],0.);\n"
    "    v=mix(v,mv[i],drag*(1.-.7*thick)*exp(-dot(d,d)/(brush*brush))); }\n"
    "  o=vec4(bad(v)?vec2(0):clamp(v,-4.,4.),0,1); }\n";
_Static_assert(FW_MAX_STROKES == 8, "FS_VEL declares arrays of 8");
static const char *FS_CURL = HEAD TEX_A
    "void main(){ float L=texture(a,uv-vec2(px.x,0)).y, R=texture(a,uv+vec2(px.x,0)).y;\n"
    "  float B=texture(a,uv-vec2(0,px.y)).x, T=texture(a,uv+vec2(0,px.y)).x; o=vec4(.5*(R-L-T+B)); }\n";
static const char *FS_SWIRL = HEAD TEX_A TEX_B U(3) "float swirl;\n"
    "void main(){" NEIGH("b", "x")
    "  float C=texture(b,uv).x; vec2 g=.5*vec2(abs(R)-abs(L),abs(T)-abs(B)); g/=length(g)+1e-3;\n"
    "  o=vec4(texture(a,uv).xy + dt*swirl*C*vec2(g.y,-g.x),0,1); }\n";
static const char *FS_DIV = HEAD TEX_A
    "void main(){ vec2 c=texture(a,uv).xy;\n"
    "  float L=uv.x<px.x?-c.x:texture(a,uv-vec2(px.x,0)).x, R=uv.x>1.-px.x?-c.x:texture(a,uv+vec2(px.x,0)).x;\n"
    "  float B=uv.y<px.y?-c.y:texture(a,uv-vec2(0,px.y)).y, T=uv.y>1.-px.y?-c.y:texture(a,uv+vec2(0,px.y)).y;\n"
    "  o=vec4(.5*(R-L+T-B)); }\n";
static const char *FS_PRS = HEAD TEX_A TEX_B
    "void main(){" NEIGH("a", "x") " float p=.25*(L+R+B+T-texture(b,uv).x); o=vec4(bad(vec2(p))?0.:p); }\n";
static const char *FS_GRAD = HEAD TEX_A TEX_B
    "void main(){" NEIGH("b", "x") " o=vec4(texture(a,uv).xy-.5*vec2(R-L,T-B),0,1); }\n";
// Displacement map: colour at p comes from picture(p + map(p)). Clicks add a
// travelling ring here (out, then mostly back), because the solver would cancel
// radial flow.
static const char *FS_MAP = HEAD TEX_A TEX_B TEX_P U(3) "float heal;" U(4) "vec4 clicks[8];" U(12) "float hold;" U(13) "vec4 xf;" U(14) "float reach;\n"
    "void main(){ vec2 s=vec2(asp,1), v=texture(b,uv).xy;\n"
    "  for(int i=0;i<8;i++) if(clicks[i].w>0.){ vec2 d=uv*s-clicks[i].xy; float r=length(d), t=clicks[i].z;\n"
    "    float k=(r-.55*t)/.05; v+=d/max(r,.05)*clicks[i].w*(2.3*k+.25)*exp(-k*k-2.*t); }\n"
    // With a depth map near things stand while the paint flows past them.
    "  if(hold>0.){ vec2 q=uv+texture(a,uv).xy/s; v*=1.-hold*smoothstep(.15,.75,textureLod(pic,vec2(q.x,1.-q.y)*xf.xy+xf.zw,2.).a); }\n"
    "  vec2 m=-dt*v; m=(texture(a,uv+m/s).xy+m)*heal;\n"
    // Drawings stay recognisable if nothing gets far from its place.
    "  if(reach<1.) m*=min(1.,reach/max(length(m),1e-6)); o=vec4(bad(m)?vec2(0):m,0,1); }\n";
_Static_assert(MAX_CLICKS == 8, "FS_MAP declares clicks[8]");
// The gloss treats the amount of displacement as paint thickness. It vanishes
// with the displacement, so the picture at rest is untouched.
static const char *FS_DRAW = HEAD TEX_B TEX_P TEX_Q
    U(3) "vec4 xp;" U(4) "vec4 xq;" U(5) "vec4 bp;" U(6) "vec4 bq;" U(7) "float gloss;" U(8) "float fade;\n"
    "float th(vec2 p){ return length(texture(b,p).xy); }\n"
    // bg.a selects what is beyond the picture: 0 mirrored, 1 background colour, 2 repeated
    "vec3 look(sampler2D t, vec4 xf, vec4 bg, vec2 q){ vec2 p=q*xf.xy+xf.zw, dx=dFdx(p), dy=dFdy(p);\n"
    "  if(bg.a==1. && (any(lessThan(p,vec2(0)))||any(greaterThan(p,vec2(1))))) return bg.rgb;\n"
    "  return textureGrad(t, bg.a==2.?fract(p):p, dx, dy).rgb; }\n"
    "void main(){ vec2 q=uv+texture(b,uv).xy/vec2(asp,1); q.y=1.-q.y;\n"
    "  vec3 c=look(pic,xp,bp,q); if(fade<1.) c=mix(look(old,xq,bq,q),c,smoothstep(0.,1.,fade));\n"
    "  if(gloss>0.){ vec2 e=1.5/vec2(textureSize(b,0));\n"
    "    vec2 g=vec2(th(uv+vec2(e.x,0))-th(uv-vec2(e.x,0)), th(uv+vec2(0,e.y))-th(uv-vec2(0,e.y)))/(2.*e.y);\n"
    "    g*=gloss*.35/(1.+.35*length(g));\n"
    "    vec3 n=normalize(vec3(-g,1)), l=normalize(vec3(-.45,.65,.8)), h=normalize(l+vec3(0,0,1));\n"
    "    float lit=dot(n,l)-l.z, spec=pow(max(dot(n,h),0.),48.)-pow(h.z,48.);\n"
    "    c=c*(1.+.45*lit)+max(spec,0.)*(.04+.22*c); }\n"
    "  o=vec4(c,1); }\n";

static GLuint compile(GLenum type, const char *src, int *ok) {
    GLuint s = glCreateShader(type);
    GLint good;
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    glGetShaderiv(s, GL_COMPILE_STATUS, &good);
    if (!good) {
        char log[2048] = "";
        glGetShaderInfoLog(s, sizeof log, NULL, log);
        fprintf(stderr, "fluidwall: shader: %s\n", log);
        *ok = 0;
    }
    return s;
}

static GLuint program(const char *fs, int *ok) {
    GLuint p = glCreateProgram(), v = compile(GL_VERTEX_SHADER, VS, ok), f = compile(GL_FRAGMENT_SHADER, fs, ok);
    GLint good;
    glAttachShader(p, v);
    glAttachShader(p, f);
    glLinkProgram(p);
    glDeleteShader(v);
    glDeleteShader(f);
    glGetProgramiv(p, GL_LINK_STATUS, &good);
    if (!good) *ok = 0;
    return p;
}

FwEngine *fw_engine_new(char **error) {
    if (!epoxy_is_desktop_gl() || epoxy_gl_version() < 43) {
        *error = "OpenGL 4.3 is required";
        return NULL;
    }
    FwEngine *e = calloc(1, sizeof *e);
    int ok = 1;
    glGenVertexArrays(1, &e->vao);
    e->vel = program(FS_VEL, &ok);   e->curl = program(FS_CURL, &ok); e->swirl = program(FS_SWIRL, &ok);
    e->div = program(FS_DIV, &ok);   e->prs = program(FS_PRS, &ok);   e->grad = program(FS_GRAD, &ok);
    e->map = program(FS_MAP, &ok);   e->draw = program(FS_DRAW, &ok);
    if (ok) return e;
    fw_engine_free(e);
    *error = "the graphics driver rejected the shaders";
    return NULL;
}

void fw_engine_free(FwEngine *e) {
    if (!e) return;
    GLuint all[] = { e->vel, e->curl, e->swirl, e->div, e->prs, e->grad, e->map, e->draw };
    for (int i = 0; i < 8; i++) glDeleteProgram(all[i]);
    glDeleteVertexArrays(1, &e->vao);
    free(e);
}

void fw_engine_begin(FwEngine *e) {
    glBindVertexArray(e->vao);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    glColorMask(1, 1, 1, 1);
    glClearColor(0, 0, 0, 0);
    for (int i = 0; i < 4; i++) glBindSampler(i, 0);
}

// ---- pictures -------------------------------------------------------------
FwPicture *fw_picture_new(const void *pixels, int w, int h, int stride, int channels, int full_w, int full_h,
                          int near_in_alpha, float reach) {
    FwPicture *p = calloc(1, sizeof *p);
    p->refs = 1;
    p->reach = reach;
    p->depth = near_in_alpha && channels == 4;
    p->full_w = full_w;
    p->full_h = full_h;
    glActiveTexture(GL_TEXTURE0);
    glGenTextures(1, &p->tex);
    glBindTexture(GL_TEXTURE_2D, p->tex);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glTexStorage2D(GL_TEXTURE_2D, 1 + (int)log2f(w > h ? w : h), GL_RGBA8, w, h);
    // Row by row: the stride need not be a whole number of pixels.
    for (int y = 0; y < h; y++)
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, y, w, 1, channels == 4 ? GL_RGBA : GL_RGB, GL_UNSIGNED_BYTE,
                        (const char *)pixels + (size_t)y * stride);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    if (epoxy_has_gl_extension("GL_EXT_texture_filter_anisotropic"))
        glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, 4);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_MIRRORED_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_MIRRORED_REPEAT);
    return p;
}

FwPicture *fw_picture_ref(FwPicture *p) { if (p) p->refs++; return p; }
void fw_picture_unref(FwPicture *p) {
    if (!p || --p->refs) return;
    glDeleteTextures(1, &p->tex);
    free(p);
}

// Picture coordinates (y down, 0..1) = output coordinates * xf.xy + xf.zw
static void place(Layer *l, const FwPlacement *a) {
    float iw = l->pic->full_w, ih = l->pic->full_h, sx = a->canvas_w / iw, sy = a->canvas_h / ih, s = 1;
    if (a->fit == FW_ZOOM || a->fit == FW_SPAN) s = fmaxf(sx, sy);
    if (a->fit == FW_FIT) s = fminf(sx, sy);
    float kx = a->fit == FW_STRETCH ? 1 : sx / s, ky = a->fit == FW_STRETCH ? 1 : sy / s;
    float ox = a->fit == FW_TILE ? 0 : .5f - .5f * kx, oy = a->fit == FW_TILE ? 0 : .5f - .5f * ky;
    float r[4] = { 0, 0, 1, 1 };
    if (a->fit == FW_SPAN) memcpy(r, a->rect, sizeof r);
    l->xf[0] = r[2] * kx;
    l->xf[1] = r[3] * ky;
    l->xf[2] = r[0] * kx + ox;
    l->xf[3] = r[1] * ky + oy;
    l->edge = a->fit == FW_FIT || a->fit == FW_CENTER ? 1 : a->fit == FW_TILE ? 2 : 0;
    memcpy(l->bg, a->background, sizeof l->bg);
}

// ---- simulation -----------------------------------------------------------
static Target target(int w, int h, GLenum fmt) {
    Target t = { .w = w, .h = h };
    glActiveTexture(GL_TEXTURE0);
    glGenTextures(1, &t.tex);
    glBindTexture(GL_TEXTURE_2D, t.tex);
    glTexStorage2D(GL_TEXTURE_2D, 1, fmt, w, h);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenFramebuffers(1, &t.fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.tex, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    return t;
}

static void drop(Target *t) { glDeleteFramebuffers(1, &t->fbo); glDeleteTextures(1, &t->tex); }

static void make_grid(FwSim *s, int detail) {
    int gw = (int)lroundf((float)detail * s->w / s->h);
    if (gw < 4) gw = 4;
    for (int k = 0; k < 2; k++) {
        s->vel[k] = target(gw, detail, GL_RG16F);
        s->prs[k] = target(gw, detail, GL_R16F);
    }
    s->curl = target(gw, detail, GL_R16F);
    s->div = target(gw, detail, GL_R16F);
}

static void drop_grid(FwSim *s) {
    for (int k = 0; k < 2; k++) { drop(&s->vel[k]); drop(&s->prs[k]); }
    drop(&s->curl);
    drop(&s->div);
}

void fw_sim_detail(FwSim *s, int detail) {
    if (s->vel[0].h == detail) return;
    FwSim old = *s;
    fw_engine_begin(s->e);
    make_grid(s, detail);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, old.vel[0].fbo);   // keep flowing
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, s->vel[0].fbo);
    glBlitFramebuffer(0, 0, old.vel[0].w, old.vel[0].h, 0, 0, s->vel[0].w, s->vel[0].h, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    drop_grid(&old);
}

FwSim *fw_sim_new(FwEngine *e, int w, int h, int detail) {
    FwSim *s = calloc(1, sizeof *s);
    s->e = e;
    s->w = w;
    s->h = h;
    s->fade = 1;
    fw_engine_begin(e);
    for (int k = 0; k < 2; k++) s->map[k] = target(w / MAP_DIV + 1, h / MAP_DIV + 1, GL_RG32F);
    make_grid(s, detail);
    return s;
}

void fw_sim_free(FwSim *s) {
    if (!s) return;
    drop_grid(s);
    for (int k = 0; k < 2; k++) drop(&s->map[k]);
    fw_picture_unref(s->now.pic);
    fw_picture_unref(s->old.pic);
    free(s);
}

void fw_sim_show(FwSim *s, FwPicture *p, const FwPlacement *a, float fade_seconds) {
    fw_picture_unref(s->old.pic);
    s->old = s->now;
    s->now = (Layer){ .pic = fw_picture_ref(p) };
    place(&s->now, a);
    int fade = s->old.pic && fade_seconds > 0;
    s->fade = fade ? 0 : 1;
    s->fade_rate = fade ? 1 / fade_seconds : 0;
    if (!fade) { fw_picture_unref(s->old.pic); s->old.pic = NULL; }
}

static void still(FwSim *s) {
    Target *all[] = { &s->vel[0], &s->vel[1], &s->prs[0], &s->prs[1], &s->map[0], &s->map[1] };
    fw_engine_begin(s->e);
    for (int i = 0; i < 6; i++) {
        glBindFramebuffer(GL_FRAMEBUFFER, all[i]->fbo);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    memset(s->clicks, 0, sizeof s->clicks);
    s->quiet = 0;
    s->moving = 0;
}

void fw_sim_reset(FwSim *s) {
    still(s);
    s->fade = 1;
    fw_picture_unref(s->old.pic);
    s->old.pic = NULL;
}

int fw_sim_moving(const FwSim *s) { return s->moving || s->fade < 1; }
float fw_sim_quiet(const FwSim *s) { return s->fade < 1 ? 0 : s->quiet; }

void fw_sim_click(FwSim *s, float x, float y, float strength) {
    if (strength <= 0) return;
    int slot = 0;   // a free slot, else the oldest ripple
    for (int i = 0; i < MAX_CLICKS; i++) {
        if (!s->clicks[i][3]) { slot = i; break; }
        if (s->clicks[i][2] > s->clicks[slot][2]) slot = i;
    }
    memcpy(s->clicks[slot], (float[4]){ x, y, 0, strength }, sizeof s->clicks[slot]);
    s->quiet = 0;
    s->moving = 1;
}

static void bind(int unit, GLuint tex) { glActiveTexture(GL_TEXTURE0 + unit); glBindTexture(GL_TEXTURE_2D, tex); }

static void use(GLuint p, FwSim *s, GLuint a, GLuint b, float dt) {
    glUseProgram(p);
    bind(1, b);
    bind(0, a);
    glUniform2f(U_PX, 1.f / s->vel[0].w, 1.f / s->vel[0].h);
    glUniform1f(U_ASP, (float)s->w / s->h);
    glUniform1f(U_DT, dt);
}

static void pass(Target *t) {
    glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
    glViewport(0, 0, t->w, t->h);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

static void swap(Target t[2]) { Target x = t[0]; t[0] = t[1]; t[1] = x; }

void fw_sim_step(FwSim *s, const FwLook *k, const float strokes[][6], int count, float dt) {
    if (s->fade < 1) {
        s->fade += s->fade_rate * dt;
        if (s->fade >= 1) {
            s->fade = 1;
            fw_picture_unref(s->old.pic);
            s->old.pic = NULL;
        }
    }
    if (count > FW_MAX_STROKES) count = FW_MAX_STROKES;
    if (count > 0) { s->moving = 1; s->quiet = 0; }
    else s->quiet += dt;
    if (!s->moving) return;
    if (s->quiet > SETTLE * k->heal) {
        still(s);   // land exactly on the original picture
        return;
    }

    float seg[FW_MAX_STROKES][4], mv[FW_MAX_STROKES][2], ext[FW_MAX_STROKES][2];
    for (int i = 0; i < count; i++) {
        memcpy(seg[i], strokes[i], sizeof seg[i]);
        memcpy(ext[i], strokes[i] + 4, sizeof ext[i]);
        mv[i][0] = (strokes[i][2] - strokes[i][0]) / dt;
        mv[i][1] = (strokes[i][3] - strokes[i][1]) / dt;
        float len = hypotf(mv[i][0], mv[i][1]);
        if (len > MAX_SPEED) { mv[i][0] *= MAX_SPEED / len; mv[i][1] *= MAX_SPEED / len; }
    }
    // Damping and healing speed up the longer the fluid is left alone; at
    // SETTLE the remaining displacement is far below one pixel.
    float q = s->quiet / k->heal;
    q *= q;

    fw_engine_begin(s->e);
    use(s->e->vel, s, s->vel[0].tex, s->map[0].tex, dt);
    if (s->now.pic) bind(2, s->now.pic->tex);
    glUniform1i(U_3, count);
    int near = s->now.pic && s->now.pic->depth && k->hold > 0;
    glUniform1i(U_4, near);
    if (count > 0) {
        glUniform4fv(U_SEG, count, seg[0]);
        glUniform2fv(U_MV, count, mv[0]);
        glUniform2fv(U_EXT, count, ext[0]);
    }
    glUniform1f(U_5, k->drag);
    glUniform1f(U_6, k->brush);
    glUniform1f(U_7, k->damping + q * fmaxf(k->damping, 2 / k->heal));
    glUniform1f(U_8, near ? k->hold : s->now.pic ? k->depth : 0);
    glUniform4fv(U_9, 1, s->now.xf);
    pass(&s->vel[1]); swap(s->vel);

    use(s->e->curl, s, s->vel[0].tex, 0, dt);
    pass(&s->curl);
    use(s->e->swirl, s, s->vel[0].tex, s->curl.tex, dt);
    glUniform1f(U_3, k->swirl);
    pass(&s->vel[1]); swap(s->vel);

    use(s->e->div, s, s->vel[0].tex, 0, dt);
    pass(&s->div);
    use(s->e->prs, s, s->prs[0].tex, s->div.tex, dt);
    for (int i = 0; i < JACOBI; i++) {   // warm-started from last frame
        bind(0, s->prs[0].tex);
        pass(&s->prs[1]); swap(s->prs);
    }
    use(s->e->grad, s, s->vel[0].tex, s->prs[0].tex, dt);
    pass(&s->vel[1]); swap(s->vel);

    use(s->e->map, s, s->map[0].tex, s->vel[0].tex, dt);
    glUniform1f(U_3, expf(-dt / k->heal * (1 + q)));
    glUniform4fv(U_4, MAX_CLICKS, &s->clicks[0][0]);
    glUniform1f(U_HOLD, near ? k->hold : 0);
    glUniform4fv(U_HOLD_XF, 1, s->now.xf);
    glUniform1f(U_REACH, k->reach > 0 ? k->reach : s->now.pic ? s->now.pic->reach : 1);
    pass(&s->map[1]); swap(s->map);
    for (int i = 0; i < MAX_CLICKS; i++)
        if ((s->clicks[i][2] += dt) > CLICK_LIFE) s->clicks[i][3] = 0;
}

void fw_sim_draw(FwSim *s, const FwLook *k, unsigned framebuffer) {
    Layer *old = s->old.pic ? &s->old : &s->now;
    fw_engine_begin(s->e);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glViewport(0, 0, s->w, s->h);
    if (!s->now.pic) { glClear(GL_COLOR_BUFFER_BIT); return; }
    use(s->e->draw, s, 0, s->map[0].tex, 0);
    bind(2, s->now.pic->tex);
    bind(3, old->pic->tex);
    glUniform4fv(U_3, 1, s->now.xf);
    glUniform4fv(U_4, 1, old->xf);
    glUniform4f(U_5, s->now.bg[0], s->now.bg[1], s->now.bg[2], s->now.edge);
    glUniform4f(U_6, old->bg[0], old->bg[1], old->bg[2], old->edge);
    glUniform1f(U_7, s->moving ? k->gloss : 0);
    glUniform1f(U_8, s->fade);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glActiveTexture(GL_TEXTURE0);
}
