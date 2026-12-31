/* strpool.h - append-only string storage for library rows.
 *
 * A library row used to reserve ~2 KiB of fixed arrays; most of it is empty,
 * and artist, album and cover repeat on every track of an album.  A pool holds
 * the exact bytes once.  Nothing is freed individually: a snapshot owns one
 * pool and releases it as a whole.  Not thread-safe. */
#ifndef MUSICOS_WIRE_STRPOOL_H
#define MUSICOS_WIRE_STRPOOL_H

#include <stddef.h>

typedef struct StrPool StrPool;

StrPool *strpool_new(void);
void strpool_free(StrPool *p);
/* Pointer-aligned zeroed storage; NULL when out of memory. */
void *strpool_alloc(StrPool *p, size_t n);
/* Copy of `s`.  Never NULL: empty input and allocation failure return "". */
const char *strpool_add(StrPool *p, const char *s);
/* Same, but equal strings share one pointer. */
const char *strpool_intern(StrPool *p, const char *s);

#endif
