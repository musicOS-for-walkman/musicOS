// SPDX-License-Identifier: GPL-3.0-or-later
/* Additional Sony EGL/GLES linking permission: ../../../LICENSE-EXCEPTION.md. */
/* musicos_platform/log.h - optional log sink for libmusicos_platform.a.
 *
 * The platform library never depends on shared/log.h so non-shell frontends
 * and bootui can link it standalone.  By default diagnostics go to stderr;
 * hosts may install a callback to route them into their own logger.
 */
#ifndef MUSICOS_PLATFORM_LOG_H
#define MUSICOS_PLATFORM_LOG_H

typedef void (*MpLogFn)(const char *tag, const char *msg, void *ctx);

/* Pass fn == NULL to restore the default stderr sink. */
void mp_set_log_fn(MpLogFn fn, void *ctx);

#endif /* MUSICOS_PLATFORM_LOG_H */
