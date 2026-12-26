/* app/log.h - one logging entry point for the player.
 *
 * Every module used to call fprintf(stderr, "[tag] ...") directly (~300 call
 * sites) and three modules had grown their own logger (power_log, uac_log,
 * ums_log).  The prefixes were hand-written and there was no way to silence
 * the per-frame/per-touch noise on a device without recompiling.
 *
 * Rules:
 *   - new code calls LOG_E/W/I/D(tag, fmt, ...); the format keeps its own
 *     trailing "\n" and the facade prepends "[tag] " so the bytes on stderr
 *     stay the same as the old fprintf calls;
 *   - `tag` is a short, stable module name ("bt", "ui", "power", ...) that
 *     stays greppable in player.log and collect-debug-log.sh;
 *   - use LOG_D for per-frame/per-event diagnostics; the default level is
 *     DEBUG (output identical to before), and MUSICOS_LOG=info|warn|error|off
 *     drops the debug lines on a device without a rebuild.
 *
 * The optional file sink (log_append_file) is shared by the modules that keep
 * their own log file (power/uac/ums) so timestamping and .1 rotation exist in
 * one place instead of three.
 */
#ifndef PLAYER_APP_LOG_H
#define PLAYER_APP_LOG_H

#include <stddef.h>

typedef enum {
    LOG_LEVEL_ERROR = 0,
    LOG_LEVEL_WARN = 1,
    LOG_LEVEL_INFO = 2,
    LOG_LEVEL_DEBUG = 3,
    LOG_LEVEL_OFF = 4
} LogLevel;

/* Reads MUSICOS_LOG once (idempotent).  Called implicitly by the macros. */
void log_init(void);
void log_set_level(LogLevel level);
LogLevel log_level(void);
int log_should_log(LogLevel level);

void log_msg(LogLevel level, const char *tag, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));

/* Append `line` to `path` with a "YYYY-MM-DD HH:MM:SS " prefix, rotating the
 * file to `path.1` when it grows past `max_bytes`.  Thread-safe, best effort;
 * failures are silent (a logger must not recurse or abort). */
void log_append_file(const char *path, unsigned max_bytes, const char *line);

#define LOG_E(tag, ...) log_msg(LOG_LEVEL_ERROR, tag, __VA_ARGS__)
#define LOG_W(tag, ...) log_msg(LOG_LEVEL_WARN, tag, __VA_ARGS__)
#define LOG_I(tag, ...) log_msg(LOG_LEVEL_INFO, tag, __VA_ARGS__)
#define LOG_D(tag, ...) log_msg(LOG_LEVEL_DEBUG, tag, __VA_ARGS__)

#endif /* PLAYER_APP_LOG_H */
