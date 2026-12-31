/* core/session_path.c - path quoting for session.queue. */
#include "daemon/core/session_path.h"

#include <stdio.h>
#include <string.h>

/* Paths in session.queue may start or end with a space (album/track names do
 * on real libraries).  fsutil_split_kv() trims whitespace around the value, so
 * a raw path lost its trailing spaces on reload and the row no longer matched
 * the library (2026-11-24 review MNT-03).  Values that need it are written
 * quoted with backslash escapes; unquoted values keep parsing as before, so an
 * existing snapshot still loads. */
static int path_needs_quotes(const char *p) {
    if (!p || !p[0]) return 0;
    if (p[0] == ' ' || p[0] == '\t') return 1;
    size_t n = strlen(p);
    if (n && (p[n - 1] == ' ' || p[n - 1] == '\t')) return 1;
    return strpbrk(p, "\"\\") != NULL;
}

void session_queue_path_write(char *out, size_t cap, const char *path) {
    if (!out || cap == 0) return;
    if (!path_needs_quotes(path)) {
        snprintf(out, cap, "%s", path ? path : "");
        return;
    }
    size_t k = 0;
    if (k + 1 < cap) out[k++] = '"';
    for (const char *q = path; q && *q && k + 2 < cap; q++) {
        if (*q == '"' || *q == '\\') out[k++] = '\\';
        out[k++] = *q;
    }
    if (k + 1 < cap) out[k++] = '"';
    out[k] = 0;
}

void session_queue_path_read(char *out, size_t cap, const char *value) {
    if (!out || cap == 0) return;
    size_t n = value ? strlen(value) : 0;
    if (n >= 2 && value[0] == '"' && value[n - 1] == '"') {
        size_t k = 0;
        for (size_t i = 1; i + 1 < n && k + 1 < cap; i++) {
            if (value[i] == '\\' && i + 2 < n) i++;
            out[k++] = value[i];
        }
        out[k] = 0;
        return;
    }
    snprintf(out, cap, "%s", value ? value : "");
}
