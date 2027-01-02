/* ui/gl_es2.h - the GLES2 subset the GPU scenes use, in one place.
 *
 * The five scene files (gpu_home, gpu_browser, gpu_panel, gpu_draw,
 * overlay_tex) each carried their own 30-45 line block of `extern void
 * gl...()` declarations and `#define GL_*` constants.  They were identical in
 * meaning and drifted in shape: one declared glBufferData's size as `long`,
 * another as `int`; one redefined GL_BLEND as a literal.  A single header keeps
 * the ABI in one place (ADR-0092 D3-1).
 *
 * This header is for the UI/GPU layer only.  It must never be included from a
 * service file (libsvc.a is asserted to be LVGL/GL-free by `make lint` A1/A4).
 *
 * Links against the real Mali userspace on the device and against SDL's GLES2
 * on the host.  On the device the ELF is satisfied by the link-only stubs from
 * scripts/gen-egl-stub.sh, which scans `EGL_STUB_SRCS` (player/Makefile) for
 * `gl*` names; ui/gl_common.c is in that list, so a helper added here is
 * picked up there as well.
 */
#ifndef PLAYER_UI_GL_ES2_H
#define PLAYER_UI_GL_ES2_H

/* ---- constants (GLES2 core + the two extension enums the device needs) ---- */
#define GL_DEPTH_TEST          0x0B71
#define GL_STENCIL_TEST        0x0B90
#define GL_BLEND               0x0BE2
#define GL_SCISSOR_TEST        0x0C11
#define GL_TEXTURE_2D          0x0DE1
#define GL_UNSIGNED_BYTE       0x1401
#define GL_FLOAT               0x1406
#define GL_RGBA                0x1908
#define GL_NEAREST             0x2600
#define GL_LINEAR              0x2601
#define GL_TEXTURE_MAG_FILTER  0x2800
#define GL_TEXTURE_MIN_FILTER  0x2801
#define GL_TEXTURE_WRAP_S      0x2802
#define GL_TEXTURE_WRAP_T      0x2803
#define GL_COLOR_ATTACHMENT0   0x8CE0
#define GL_FRAMEBUFFER         0x8D40
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#define GL_COLOR_BUFFER_BIT    0x4000
#define GL_TRIANGLES           0x0004
#define GL_TRIANGLE_STRIP      0x0005
#define GL_SRC_ALPHA           0x0302
#define GL_ONE                 0x0001
#define GL_ONE_MINUS_SRC_ALPHA 0x0303
#define GL_CLAMP_TO_EDGE       0x812F
#define GL_TEXTURE0            0x84C0
#define GL_TEXTURE1            0x84C1
#define GL_ARRAY_BUFFER        0x8892
#define GL_STATIC_DRAW         0x88E4
#define GL_VERTEX_SHADER       0x8B31
#define GL_FRAGMENT_SHADER     0x8B30
#define GL_COMPILE_STATUS      0x8B81
#define GL_LINK_STATUS         0x8B82
#define GL_UNPACK_ALIGNMENT    0x0CF5
#define GL_PACK_ALIGNMENT      0x0D05
#define GL_EXTENSIONS          0x1F03
#define GL_VERSION             0x1F02
#define GL_RENDERER            0x1F01
#define GL_OUT_OF_MEMORY       0x0505
#define GL_BGRA                0x80E1
/* GL_EXT_texture_format_BGRA8888 spells the same enum as GL_BGRA. */
#define GL_BGRA_EXT            0x80E1

/* ---- entry points ---- */
void glViewport(int x, int y, int w, int h);
void glScissor(int x, int y, int w, int h);
void glClearColor(float r, float g, float b, float a);
void glClear(unsigned mask);
void glEnable(unsigned cap);
void glDisable(unsigned cap);
void glBlendFunc(unsigned sfactor, unsigned dfactor);
void glFinish(void);
unsigned glGetError(void);
const unsigned char *glGetString(unsigned name);

unsigned glCreateShader(unsigned type);
void glShaderSource(unsigned shader, int count, const char *const *src,
                    const int *len);
void glCompileShader(unsigned shader);
void glGetShaderiv(unsigned shader, unsigned pname, int *params);
void glGetShaderInfoLog(unsigned shader, int buf_size, int *length, char *log);
unsigned glCreateProgram(void);
void glAttachShader(unsigned program, unsigned shader);
void glLinkProgram(unsigned program);
void glGetProgramiv(unsigned program, unsigned pname, int *params);
void glGetProgramInfoLog(unsigned program, int buf_size, int *length, char *log);
void glUseProgram(unsigned program);
void glDeleteShader(unsigned shader);
void glDeleteProgram(unsigned program);
int glGetAttribLocation(unsigned program, const char *name);
int glGetUniformLocation(unsigned program, const char *name);
void glEnableVertexAttribArray(unsigned index);
void glDisableVertexAttribArray(unsigned index);
void glVertexAttribPointer(unsigned index, int size, unsigned type,
                           unsigned char normalized, int stride,
                           const void *ptr);
void glUniformMatrix4fv(int location, int count, unsigned char transpose,
                        const float *value);
void glUniform1i(int location, int v0);
void glUniform1f(int location, float v0);
void glUniform2f(int location, float v0, float v1);
void glUniform3f(int location, float v0, float v1, float v2);
void glUniform4f(int location, float v0, float v1, float v2, float v3);
void glGenBuffers(int n, unsigned *buffers);
void glBindBuffer(unsigned target, unsigned buffer);
/* GLsizeiptr is `long` on every target the player builds for (ARMv7 and
 * x86_64); keep the explicit type instead of pulling in a GL header. */
void glBufferData(unsigned target, long size, const void *data, unsigned usage);
void glDeleteBuffers(int n, const unsigned *buffers);
void glGenTextures(int n, unsigned *textures);
void glBindTexture(unsigned target, unsigned texture);
void glTexParameteri(unsigned target, unsigned pname, int param);
void glTexImage2D(unsigned target, int level, int internalformat, int width,
                  int height, int border, unsigned format, unsigned type,
                  const void *pixels);
void glTexSubImage2D(unsigned target, int level, int xoffset, int yoffset,
                     int width, int height, unsigned format, unsigned type,
                     const void *pixels);
void glDeleteTextures(int n, const unsigned *textures);
void glPixelStorei(unsigned pname, int param);
void glActiveTexture(unsigned texture);
void glDrawArrays(unsigned mode, int first, int count);
void glReadPixels(int x, int y, int width, int height, unsigned format,
                  unsigned type, void *pixels);

/* FBO entry points (host --present-selftest only; the device never binds one,
 * but the link stub is harmless). */
void glGenFramebuffers(int n, unsigned *ids);
void glBindFramebuffer(unsigned target, unsigned framebuffer);
void glFramebufferTexture2D(unsigned target, unsigned attachment,
                            unsigned textarget, unsigned texture, int level);
unsigned glCheckFramebufferStatus(unsigned target);
void glDeleteFramebuffers(int n, const unsigned *ids);

#endif /* PLAYER_UI_GL_ES2_H */
