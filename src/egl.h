#pragma once
#include <epoxy/egl.h>
// EGL_EXT_platform_base rather than EGL 1.5: libepoxy cannot tell the version
// before a display is initialised. EGL_NO_DISPLAY on failure.
EGLDisplay fw_egl_display(EGLenum platform, void *native);
// Creates an OpenGL 4.3 core context on an initialised display. NULL on failure.
EGLContext fw_egl_context(EGLDisplay d, EGLint surface_type, EGLConfig *config);
int fw_software(const char *renderer);   // GL_RENDERER is the CPU?
