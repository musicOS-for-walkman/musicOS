/* fx/stock_libc.h - the few libc calls musicos-fx makes.
 *
 * Declared here instead of through the toolchain's headers, whose inline
 * versions can pull in symbols newer than the player's stock glibc 2.23.
 */
#ifndef MUSICOS_FX_STOCK_LIBC_H
#define MUSICOS_FX_STOCK_LIBC_H

#include <stdint.h>

typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32;
extern void *dlopen(const char *, int);
extern void *dlsym(void *, const char *);
extern int   snprintf(char *, u32, const char *, ...);
extern void  _exit(int) __attribute__((noreturn));
extern void *memcpy(void *, const void *, u32);
extern void *memset(void *, int, u32);
extern u32   strlen(const char *);
extern int   strcmp(const char *, const char *);
extern int   posix_memalign(void **, u32, u32);
extern int   open(const char *, int, ...);
extern int   read(int, void *, u32);
extern int   close(int);
extern int   socket(int, int, int);
extern int   connect(int, const void *, u32);
extern int   recv(int, void *, u32, int);
extern int   sendmsg(int, const void *, int);
extern int   setpriority(int, u32, int);
extern int   dup2(int, int);

#endif /* MUSICOS_FX_STOCK_LIBC_H */
