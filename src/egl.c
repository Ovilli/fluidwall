#include "egl.h"
#include <stdlib.h>
#include <string.h>

int fw_software(const char *renderer) {
    return renderer && (strstr(renderer, "llvmpipe") || strstr(renderer, "softpipe")) && !getenv("FLUIDWALL_SOFTWARE");
}

EGLDisplay fw_egl_display(EGLenum platform, void *native) {
    if (!epoxy_has_egl_extension(EGL_NO_DISPLAY, "EGL_EXT_platform_base")) return EGL_NO_DISPLAY;
    EGLDisplay d = eglGetPlatformDisplayEXT(platform, native, NULL);
    return d != EGL_NO_DISPLAY && eglInitialize(d, NULL, NULL) ? d : EGL_NO_DISPLAY;
}

EGLContext fw_egl_context(EGLDisplay d, EGLint surface_type, EGLConfig *config) {
    EGLint attr[] = { EGL_SURFACE_TYPE, surface_type, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_RED_SIZE, 8,
                      EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 0, EGL_NONE }, n = 0;
    if (!eglBindAPI(EGL_OPENGL_API) || !eglChooseConfig(d, attr, config, 1, &n) || !n) return EGL_NO_CONTEXT;
    EGLint ca[] = { EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_MINOR_VERSION, 3,
                    EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,
                    EGL_CONTEXT_OPENGL_RESET_NOTIFICATION_STRATEGY, EGL_LOSE_CONTEXT_ON_RESET, EGL_NONE };
    EGLContext c = eglCreateContext(d, *config, EGL_NO_CONTEXT, ca);
    if (c == EGL_NO_CONTEXT) { ca[6] = EGL_NONE; c = eglCreateContext(d, *config, EGL_NO_CONTEXT, ca); }
    return c;
}
