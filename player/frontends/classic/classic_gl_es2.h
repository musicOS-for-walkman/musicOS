// SPDX-License-Identifier: GPL-3.0-or-later
/* classic_gl_es2.h - minimal OpenGL ES 2.0 declarations shared by
 * classic_gpu.c and classic_coverflow.c (zero desktop GL header deps). */
#ifndef MUSICOS_CLASSIC_GL_ES2_H
#define MUSICOS_CLASSIC_GL_ES2_H

#define GL_ZERO                0
#define GL_ONE                 1
#define GL_BLEND               0x0BE2
#define GL_SCISSOR_TEST        0x0C11
#define GL_TEXTURE_2D          0x0DE1
#define GL_UNSIGNED_BYTE       0x1401
#define GL_FLOAT               0x1406
#define GL_RGBA                0x1908
#define GL_BGRA_EXT            0x80E1
#define GL_LINEAR               0x2601
#define GL_LINEAR_MIPMAP_LINEAR 0x2703
#define GL_TEXTURE_MAG_FILTER  0x2800
#define GL_TEXTURE_MIN_FILTER  0x2801
#define GL_TEXTURE_WRAP_S      0x2802
#define GL_TEXTURE_WRAP_T      0x2803
#define GL_CLAMP_TO_EDGE       0x812F
#define GL_TEXTURE0            0x84C0
#define GL_ARRAY_BUFFER        0x8892
#define GL_STATIC_DRAW         0x88E4
#define GL_TRIANGLE_STRIP      0x0005
#define GL_SRC_ALPHA           0x0302
#define GL_ONE_MINUS_SRC_ALPHA 0x0303
#define GL_VERTEX_SHADER       0x8B31
#define GL_FRAGMENT_SHADER     0x8B30
#define GL_COMPILE_STATUS      0x8B81
#define GL_LINK_STATUS         0x8B82
#define GL_UNPACK_ALIGNMENT    0x0CF5
#define GL_EXTENSIONS          0x1F03

const unsigned char *glGetString(unsigned name);
void glViewport(int x, int y, int w, int h);
void glScissor(int x, int y, int w, int h);
void glEnable(unsigned cap);
void glDisable(unsigned cap);
void glBlendFunc(unsigned sfactor, unsigned dfactor);
void glBlendFuncSeparate(unsigned src_rgb, unsigned dst_rgb,
                         unsigned src_a, unsigned dst_a);
unsigned glCreateShader(unsigned type);
void glShaderSource(unsigned shader, int count, const char *const *src,
                    const int *len);
void glCompileShader(unsigned shader);
void glGetShaderiv(unsigned shader, unsigned pname, int *params);
void glDeleteShader(unsigned shader);
unsigned glCreateProgram(void);
void glAttachShader(unsigned prog, unsigned shader);
void glLinkProgram(unsigned prog);
void glGetProgramiv(unsigned prog, unsigned pname, int *params);
void glDeleteProgram(unsigned prog);
void glUseProgram(unsigned prog);
int  glGetAttribLocation(unsigned prog, const char *name);
int  glGetUniformLocation(unsigned prog, const char *name);
void glUniform1i(int loc, int v0);
void glUniform1f(int loc, float v0);
void glUniform4f(int loc, float v0, float v1, float v2, float v3);
void glUniformMatrix4fv(int loc, int count, unsigned char transpose,
                        const float *val);
void glGenBuffers(int n, unsigned *bufs);
void glDeleteBuffers(int n, const unsigned *bufs);
void glBindBuffer(unsigned target, unsigned buf);
void glBufferData(unsigned target, long size, const void *data, unsigned usage);
void glEnableVertexAttribArray(unsigned idx);
void glDisableVertexAttribArray(unsigned idx);
void glVertexAttribPointer(unsigned idx, int size, unsigned type,
                           unsigned char norm, int stride, const void *ptr);
void glDrawArrays(unsigned mode, int first, int count);
void glGenTextures(int n, unsigned *tex);
void glDeleteTextures(int n, const unsigned *tex);
void glActiveTexture(unsigned tex);
void glBindTexture(unsigned target, unsigned tex);
void glTexParameteri(unsigned target, unsigned pname, int param);
void glPixelStorei(unsigned pname, int param);
void glTexImage2D(unsigned target, int level, int internalfmt, int w, int h,
                  int border, unsigned fmt, unsigned type, const void *data);
void glTexSubImage2D(unsigned target, int level, int x, int y, int w, int h,
                     unsigned fmt, unsigned type, const void *data);
void glGenerateMipmap(unsigned target);

#endif /* MUSICOS_CLASSIC_GL_ES2_H */
