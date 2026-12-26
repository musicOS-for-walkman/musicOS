/* app/log.c - see app/log.h. */
#define _GNU_SOURCE
#include "log.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* INFO by default: the 60 Hz touch trace and the per-frame GPU stats are
 * LOG_D, and leaving the default at DEBUG wrote thousands of lines per minute
 * to /data (flash wear on a device that never sleeps).  MUSICOS_LOG=debug (or
 * S90player passing it) restores the old behaviour for a debug session
 * (2026-11-26 review P1-04). */
#define LOG_DEFAULT_LEVEL LOG_LEVEL_INFO

static LogLevel g_level = LOG_DEFAULT_LEVEL;
static pthread_once_t g_once = PTHREAD_ONCE_INIT;

static LogLevel level_from_name(const char *s) {
    if (!s || !s[0]) return LOG_DEFAULT_LEVEL;
    if (!strcmp(s, "error") || !strcmp(s, "0")) return LOG_LEVEL_ERROR;
    if (!strcmp(s, "warn") || !strcmp(s, "warning") || !strcmp(s, "1"))
        return LOG_LEVEL_WARN;
    if (!strcmp(s, "info") || !strcmp(s, "2")) return LOG_LEVEL_INFO;
    if (!strcmp(s, "debug") || !strcmp(s, "3")) return LOG_LEVEL_DEBUG;
    if (!strcmp(s, "off") || !strcmp(s, "none") || !strcmp(s, "4"))
        return LOG_LEVEL_OFF;
    return LOG_DEFAULT_LEVEL;
}

static void log_init_once(void) {
    g_level = level_from_name(getenv("MUSICOS_LOG"));
}

void log_init(void) { (void)pthread_once(&g_once, log_init_once); }

void log_set_level(LogLevel level) {
    log_init();
    g_level = level;
}

LogLevel log_level(void) {
    log_init();
    return g_level;
}

int log_should_log(LogLevel level) {
    if (level == LOG_LEVEL_OFF) return 0;
    LogLevel cur = log_level();
    if (cur == LOG_LEVEL_OFF) return 0;
    return level <= cur;
}

void log_msg(LogLevel level, const char *tag, const char *fmt, ...) {
    if (!log_should_log(level)) return;
    va_list ap;
    va_start(ap, fmt);
    /* Keep one call site's prefix and body contiguous when audio/BT worker
     * threads log at the same time. */
    flockfile(stderr);
    fprintf(stderr, "[%s] ", tag && tag[0] ? tag : "player");
    vfprintf(stderr, fmt, ap);
    funlockfile(stderr);
    va_end(ap);
}

/* ------------------------------------------------------------------ */
/* shared file sink (power/uac/ums log files)                          */
/* ------------------------------------------------------------------ */

static pthread_mutex_t g_file_mu = PTHREAD_MUTEX_INITIALIZER;

void log_append_file(const char *path, unsigned max_bytes, const char *line) {
    if (!path || !path[0] || !line) return;

    char stamp[32];
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", &tm);

    pthread_mutex_lock(&g_file_mu);
    struct stat st;
    if (max_bytes > 0 && stat(path, &st) == 0 &&
        st.st_size > (off_t)max_bytes) {
        char rotated[300];
        if (snprintf(rotated, sizeof(rotated), "%s.1", path) <
            (int)sizeof(rotated)) {
            (void)rename(path, rotated);
        }
    }
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (fd >= 0) {
        char body[640];
        int n = snprintf(body, sizeof(body), "%s %s\n", stamp, line);
        if (n > 0) {
            size_t len = (size_t)n < sizeof(body) ? (size_t)n : sizeof(body) - 1;
            ssize_t done = 0;
            while (done < (ssize_t)len) {
                ssize_t w = write(fd, body + done, len - (size_t)done);
                if (w <= 0) break;
                done += w;
            }
        }
        close(fd);
    }
    pthread_mutex_unlock(&g_file_mu);
}
