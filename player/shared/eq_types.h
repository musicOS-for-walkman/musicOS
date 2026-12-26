/* eq/eq_types.h - shared EQ enums/types without backend includes (ADR-0100).
 *
 * The frontend EQ page API (eq/eq_frontend.h) and the daemon-side backend
 * (eq/eq_backend.h) speak the same state enum and opaque handle; keeping them
 * here lets the page include its SDK adapter without pulling the backend. */
#ifndef PLAYER_EQ_EQ_TYPES_H
#define PLAYER_EQ_EQ_TYPES_H

#include <stddef.h>

typedef enum {
    EQ_BACKEND_UNAVAILABLE = 0,
    EQ_BACKEND_READY,
    EQ_BACKEND_APPLIED,
    EQ_BACKEND_ERROR
} EqBackendState;

typedef struct EqBackend EqBackend;

/* Optional audio gate: called on the worker thread before/after touching the
 * codec.  enter=1 should fade/pause; enter=0 resumes. */
typedef int (*EqBackendGate)(void *ctx, int enter, char *err, size_t errn);

#endif /* PLAYER_EQ_EQ_TYPES_H */
