/* unistring_shim.c - ASCII casefold for the wasm build (ADR-0059).
 *
 * Library.cpp/artist identity only needs a deterministic key; on the device it
 * is NFKC + full Unicode casefold via libunistring.  In the browser we keep
 * ASCII folding and pass UTF-8 bytes through unchanged: identical artists still
 * group, and no libunistring cross build is needed. */
#include <stdlib.h>
#include <string.h>

#include "unicase.h"

uint8_t *u8_casefold(const uint8_t *s, size_t n, const char *iso639_language,
                     uninorm_t nf, uint8_t *resultbuf, size_t *lengthp) {
    (void)iso639_language;
    (void)nf;
    uint8_t *out = resultbuf;
    if (!out) out = (uint8_t *)malloc(n + 1);
    if (!out) return NULL;
    for (size_t i = 0; i < n; i++) {
        uint8_t c = s[i];
        out[i] = (c >= 'A' && c <= 'Z') ? (uint8_t)(c - 'A' + 'a') : c;
    }
    if (lengthp) *lengthp = n;
    return out;
}
