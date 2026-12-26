/* unicase.h - minimal libunistring stand-in for the wasm build.
 *
 * The player uses one libunistring call (u8_casefold in library/library.c) to
 * derive artist identity keys.  Building libunistring for wasm is not worth it
 * for the demo, so the wasm build links wasm/unistring_shim.c and gets an
 * ASCII-only casefold.  See ADR-0059. */
#ifndef MUSICOS_WASM_UNICASE_H
#define MUSICOS_WASM_UNICASE_H

#include <stddef.h>
#include <stdint.h>

typedef int uninorm_t;
#define UNINORM_NFKC 0
#define UNINORM_NFC  0
#define UNINORM_NFD  0
#define UNINORM_NFKD 0

uint8_t *u8_casefold(const uint8_t *s, size_t n, const char *iso639_language,
                     uninorm_t nf, uint8_t *resultbuf, size_t *lengthp);

#endif
