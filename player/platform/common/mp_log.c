// SPDX-License-Identifier: GPL-3.0-or-later
/* Additional Sony EGL/GLES linking permission: ../../LICENSE-EXCEPTION.md. */
#include "mp_log_internal.h"

#include <stdarg.h>
#include <stdio.h>

static MpLogFn g_log_fn;
static void *g_log_ctx;

void mp_set_log_fn(MpLogFn fn, void *ctx) {
    g_log_fn = fn;
    g_log_ctx = ctx;
}

void mp__log(const char *tag, const char *fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    if (g_log_fn) {
        g_log_fn(tag ? tag : "platform", buf, g_log_ctx);
        return;
    }
    fprintf(stderr, "[%s] %s", tag ? tag : "platform", buf);
}
