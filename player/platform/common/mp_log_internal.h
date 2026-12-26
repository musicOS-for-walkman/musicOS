// SPDX-License-Identifier: GPL-3.0-or-later
/* Additional Sony EGL/GLES linking permission: ../../LICENSE-EXCEPTION.md. */
#ifndef MUSICOS_PLATFORM_COMMON_LOG_INTERNAL_H
#define MUSICOS_PLATFORM_COMMON_LOG_INTERNAL_H

#include "musicos_platform/log.h"

#if defined(__GNUC__) || defined(__clang__)
#define MP_PRINTF_ATTR(fmt_idx, arg_idx) \
    __attribute__((format(printf, fmt_idx, arg_idx)))
#else
#define MP_PRINTF_ATTR(fmt_idx, arg_idx)
#endif

void mp__log(const char *tag, const char *fmt, ...) MP_PRINTF_ATTR(2, 3);

#endif /* MUSICOS_PLATFORM_COMMON_LOG_INTERNAL_H */
