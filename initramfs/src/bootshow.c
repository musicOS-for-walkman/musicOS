#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <stdint.h>

#include "../../panel_geometry.h"

typedef int32_t EGLint;
typedef uint32_t EGLBoolean;
typedef void *EGLDisplay, *EGLConfig, *EGLSurface, *EGLContext, *EGLNativeWindowType;
extern EGLDisplay eglGetDisplay(void *);
extern EGLBoolean eglInitialize(EGLDisplay, EGLint *, EGLint *);
extern EGLBoolean eglChooseConfig(EGLDisplay, const EGLint *, EGLConfig *, EGLint, EGLint *);
extern EGLSurface eglCreateWindowSurface(EGLDisplay, EGLConfig, EGLNativeWindowType, const EGLint *);
extern EGLContext eglCreateContext(EGLDisplay, EGLConfig, EGLContext, const EGLint *);
extern EGLBoolean eglMakeCurrent(EGLDisplay, EGLSurface, EGLSurface, EGLContext);
extern EGLBoolean eglSwapBuffers(EGLDisplay, EGLSurface);
extern EGLint eglGetError(void);
extern void glViewport(int,int,int,int);
extern void glClearColor(float,float,float,float);
extern void glClear(unsigned);
extern void glFinish(void);
struct fbdev_window { unsigned short width, height; };
#define EGL_DEFAULT_DISPLAY ((void*)0)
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
#define GL_COLOR_BUFFER_BIT 0x4000
int main(int argc, char **argv) {
    if (argc < 4) { fprintf(stderr, "usage: %s R G B [seconds]\n", argv[0]); return 2; }
    float r = atof(argv[1]), g = atof(argv[2]), b = atof(argv[3]);
    int sec = argc > 4 ? atoi(argv[4]) : 15;
    EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLint maj, min;
    if (!dpy || !eglInitialize(dpy, &maj, &min)) { fprintf(stderr, "eglInitialize failed 0x%x\n", eglGetError()); return 3; }
    EGLint cfg_attr[] = { EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE,8, EGL_GREEN_SIZE,8, EGL_BLUE_SIZE,8, EGL_ALPHA_SIZE,8, EGL_NONE };
    EGLConfig cfg; EGLint n=0;
    if (!eglChooseConfig(dpy,cfg_attr,&cfg,1,&n)||n<1) { fprintf(stderr,"eglChooseConfig failed 0x%x\n",eglGetError()); return 4; }
    struct fbdev_window win = {PANEL_W, PANEL_H};
    EGLSurface surf = eglCreateWindowSurface(dpy,cfg,(EGLNativeWindowType)&win,NULL);
    if (!surf) { fprintf(stderr,"eglCreateWindowSurface failed 0x%x\n",eglGetError()); return 5; }
    EGLint ctx_attr[] = { EGL_CONTEXT_CLIENT_VERSION,2, EGL_NONE };
    EGLContext ctx = eglCreateContext(dpy,cfg,0,ctx_attr);
    if (!ctx || !eglMakeCurrent(dpy,surf,surf,ctx)) { fprintf(stderr,"ctx/makecurrent failed 0x%x\n",eglGetError()); return 6; }
    glViewport(0,0,PANEL_W,PANEL_H);
    glClearColor(r,g,b,1.0f);
    for (int i=0;i<sec*10;i++) { glClear(GL_COLOR_BUFFER_BIT); glFinish(); eglSwapBuffers(dpy,surf); usleep(100000); }
    return 0;
}
