/* client/op_wait.c - resolve a pending storage operation (spec E03/E04). */
#define _GNU_SOURCE
#include "tests/raw_client.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Copy one top-level raw member object out of a JSON text. */
static int raw_member(const char *json, const char *key, char *out, size_t cap) {
    char pat[48];
    snprintf(pat, sizeof(pat), "\"%s\":", key);
    const char *p = strstr(json, pat);
    if (!p) return 0;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t') p++;
    if (*p != '{') return 0;
    int depth = 0, instr = 0;
    const char *q = p;
    for (; *q; q++) {
        if (instr) {
            if (*q == '\\' && q[1]) { q++; continue; }
            if (*q == '"') instr = 0;
            continue;
        }
        if (*q == '"') instr = 1;
        else if (*q == '{') depth++;
        else if (*q == '}' && --depth == 0) { q++; break; }
    }
    size_t n = (size_t)(q - p);
    if (n + 1 > cap) return 0;
    memcpy(out, p, n);
    out[n] = 0;
    return 1;
}

int musicos_client_resolve_pending(MusicosClient *c, char *result, size_t cap,
                                   char *err, size_t err_cap) {
    if (!c || !result || !strstr(result, "\"pending\":true")) return 1;
    const char *k = strstr(result, "\"op_id\":\"");
    if (!k) return 1;
    k += 9;
    char op[40];
    size_t n = 0;
    while (k[n] && k[n] != '"' && n + 1 < sizeof(op)) {
        op[n] = k[n];
        n++;
    }
    op[n] = 0;
    char q[80];
    snprintf(q, sizeof(q), "{\"op_id\":\"%s\"}", op);
    for (int i = 0; i < 1200; i++) {
        char r[8192], e[160];
        int rc = musicos_client__request(c, "system.op_result", q, r, sizeof(r),
                                         e, sizeof(e));
        if (rc != 1) {
            if (err && err_cap)
                snprintf(err, err_cap, "%s", e[0] ? e : "op_result failed");
            return 0;
        }
        if (strstr(r, "\"state\":\"pending\"")) {
            struct timespec ts = { 0, 50 * 1000 * 1000L };
            nanosleep(&ts, NULL);
            continue;
        }
        if (strstr(r, "\"state\":\"ok\"")) {
            if (!raw_member(r, "result", result, cap)) return 1;
            return 1;
        }
        if (err && err_cap) {
            char code[32] = "ERROR", msg[128] = "operation failed";
            const char *m = strstr(r, "\"code\":\"");
            if (m) {
                m += 8;
                size_t n = 0;
                while (m[n] && m[n] != '"' && n + 1 < sizeof(code)) {
                    code[n] = m[n];
                    n++;
                }
                code[n] = 0;
            }
            m = strstr(r, "\"message\":\"");
            if (m) {
                m += 11;
                size_t n = 0;
                while (m[n] && m[n] != '"' && n + 1 < sizeof(msg)) {
                    msg[n] = m[n];
                    n++;
                }
                msg[n] = 0;
            }
            snprintf(err, err_cap, "%s: %s", code, msg);
        }
        return 0;
    }
    if (err && err_cap) snprintf(err, err_cap, "operation still pending");
    return 0;
}
