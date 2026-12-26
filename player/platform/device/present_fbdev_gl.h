// SPDX-License-Identifier: GPL-3.0-or-later
/* Additional Sony EGL/GLES linking permission: ../../LICENSE-EXCEPTION.md. */
/* Minimal EGL 1.4 / GLES 2.0 declarations for the device Mali-450 fbdev
 * presenter.  Kept in a private header so present_fbdev*.c carry no top-level
 * bare `extern` declarations (A9) and never depend on host GL headers. */
#ifndef MUSICOS_PLATFORM_PRESENT_FBDEV_GL_H
#define MUSICOS_PLATFORM_PRESENT_FBDEV_GL_H

#include <stdint.h>

typedef int32_t  EGLint;
typedef uint32_t EGLBoolean;
typedef void    *EGLDisplay;
typedef void    *EGLConfig;
typedef void    *EGLSurface;
typedef void    *EGLContext;
typedef void    *EGLNativeWindowType;

struct fbdev_window {
    unsigned short width;
    unsigned short height;
};

#define EGL_DEFAULT_DISPLAY ((void *)0)
#define EGL_SURFACE_TYPE 0x3033
#define EGL_WINDOW_BIT 0x0004
#define EGL_RENDERABLE_TYPE 0x3040
#define EGL_OPENGL_ES2_BIT 0x0004
#define EGL_RED_SIZE 0x3024
#define EGL_GREEN_SIZE 0x3023
#define EGL_BLUE_SIZE 0x3022
#define EGL_ALPHA_SIZE 0x3021
#define EGL_NONE 0x3038
#define EGL_CONTEXT_CLIENT_VERSION 0x3098

#define GL_TEXTURE_2D 0x0DE1
#define GL_RGBA 0x1908
#define GL_BGRA_EXT 0x80E1
#define GL_UNSIGNED_BYTE 0x1401
#define GL_TEXTURE_MIN_FILTER 0x2801
#define GL_TEXTURE_MAG_FILTER 0x2800
#define GL_TEXTURE_WRAP_S 0x2802
#define GL_TEXTURE_WRAP_T 0x2803
#define GL_LINEAR 0x2601
#define GL_NEAREST 0x2600
#define GL_COLOR_BUFFER_BIT 0x4000
#define GL_TRIANGLE_STRIP 0x0005
#define GL_VERTEX_SHADER 0x8B31
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_COMPILE_STATUS 0x8B81
#define GL_UNPACK_ALIGNMENT 0x0CF5
#define GL_PACK_ALIGNMENT 0x0D05
#define GL_CLAMP_TO_EDGE 0x812F
#define GL_FLOAT 0x1406
#define GL_FRAMEBUFFER 0x8D40
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#define GL_TEXTURE0 0x84C0
#define GL_SCISSOR_TEST 0x0C11
#define GL_BLEND 0x0BE2
#define GL_DEPTH_TEST 0x0B71
#define GL_ARRAY_BUFFER 0x8892
#define GL_EXTENSIONS 0x1F03

extern EGLDisplay eglGetDisplay(void *);
extern EGLBoolean eglInitialize(EGLDisplay, EGLint *, EGLint *);
extern EGLBoolean eglChooseConfig(EGLDisplay, const EGLint *, EGLConfig *,
                                  EGLint, EGLint *);
extern EGLSurface eglCreateWindowSurface(EGLDisplay, EGLConfig,
                                         EGLNativeWindowType, const EGLint *);
extern EGLContext eglCreateContext(EGLDisplay, EGLConfig, EGLContext,
                                   const EGLint *);
extern EGLBoolean eglMakeCurrent(EGLDisplay, EGLSurface, EGLSurface,
                                 EGLContext);
extern EGLBoolean eglSwapBuffers(EGLDisplay, EGLSurface);
extern EGLint     eglGetError(void);
extern int        glGetError(void);
extern EGLBoolean eglTerminate(EGLDisplay);

extern void glViewport(int, int, int, int);
extern void glClearColor(float, float, float, float);
extern void glClear(unsigned);
extern void glGenTextures(int, unsigned *);
extern void glBindTexture(unsigned, unsigned);
extern void glTexParameteri(unsigned, unsigned, int);
extern void glTexImage2D(unsigned, int, int, int, int, int, unsigned,
                         unsigned, const void *);
extern void glTexSubImage2D(unsigned, int, int, int, int, int, unsigned,
                            unsigned, const void *);
extern void glPixelStorei(unsigned, int);
extern unsigned glCreateShader(unsigned);
extern void glShaderSource(unsigned, int, const char *const *, const int *);
extern void glCompileShader(unsigned);
extern void glGetShaderiv(unsigned, unsigned, int *);
extern unsigned glCreateProgram(void);
extern void glDeleteProgram(unsigned);
extern void glAttachShader(unsigned, unsigned);
extern void glLinkProgram(unsigned);
extern void glUseProgram(unsigned);
extern int  glGetAttribLocation(unsigned, const char *);
extern int  glGetUniformLocation(unsigned, const char *);
extern void glVertexAttribPointer(unsigned, int, unsigned, unsigned char, int,
                                  const void *);
extern void glEnableVertexAttribArray(unsigned);
extern void glUniform1i(int, int);
extern void glActiveTexture(unsigned);
extern void glDrawArrays(unsigned, int, int);
extern void glFinish(void);
extern void glDeleteTextures(int, const unsigned *);
extern void glBindBuffer(unsigned, unsigned);
extern void glDisable(unsigned);
extern const unsigned char *glGetString(unsigned);
extern void glGenFramebuffers(int, unsigned *);
extern void glDeleteFramebuffers(int, const unsigned *);
extern void glBindFramebuffer(unsigned, unsigned);
extern void glFramebufferTexture2D(unsigned, unsigned, unsigned, unsigned, int);
extern unsigned glCheckFramebufferStatus(unsigned);
extern void glReadPixels(int, int, int, int, unsigned, unsigned, void *);

#endif /* MUSICOS_PLATFORM_PRESENT_FBDEV_GL_H */
