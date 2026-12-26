/* client/json_scan.c - see json_scan.h. */
#define _GNU_SOURCE
#include "json_scan.h"

#include <stdio.h>
#include <string.h>

const char *json_scan_skip_string(const char *p) {
    while (*p) {
        if (*p == '\\') {
            p++;
            if (!*p) return NULL;
            p++;
            continue;
        }
        if (*p == '"') return p + 1;
        p++;
    }
    return NULL;
}

/* Only ever called on a line json_parse() accepted, so the structure is
 * valid; the quote tracking matters anyway because a brace inside a string -
 * a title like "[Live] {take 2}" - must not unbalance the depth count. */
int json_scan_skip_value(const char **pp) {
    const char *p = *pp;
    char open = *p;
    if (open == '"') {
        const char *q = json_scan_skip_string(p + 1);
        if (!q) return 0;
        *pp = q;
        return 1;
    }
    if (open == '{' || open == '[') {
        char close = open == '{' ? '}' : ']';
        int depth = 0;
        while (*p) {
            char c = *p;
            if (c == '"') {
                p = json_scan_skip_string(p + 1);
                if (!p) return 0;
                continue;
            }
            if (c == open) {
                depth++;
            } else if (c == close && --depth == 0) {
                *pp = p + 1;
                return 1;
            }
            p++;
        }
        return 0;
    }
    const char *start = p;
    while (*p && *p != ',' && *p != '}' && *p != ']' && *p != ' ' &&
           *p != '\t' && *p != '\r' && *p != '\n')
        p++;
    if (p == start) return 0;
    *pp = p;
    return 1;
}

static int is_json_space(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

/* json.c keeps no raw span for container nodes (they only borrow the input for
 * scalars), yet the caller needs the `result` / `data` value verbatim as JSON
 * text, so it is re-walked here.  This is safe because the walk only considers
 * members of the outermost object - a key spelled inside a string value or
 * inside a nested object can never be picked up - and it is only run after
 * json_get() confirmed the member exists. */
int json_scan_top_member_raw(const char *line, const char *key,
                             const char **out, size_t *out_len) {
    const char *p = line;
    size_t klen = strlen(key);
    while (is_json_space(*p)) p++;
    if (*p != '{') return 0;
    p++;
    for (;;) {
        while (is_json_space(*p)) p++;
        if (*p != '"') return 0;
        const char *ks = p + 1;
        const char *ke = json_scan_skip_string(ks);
        if (!ke) return 0;
        size_t rlen = (size_t)(ke - 1 - ks);
        p = ke;
        while (is_json_space(*p)) p++;
        if (*p != ':') return 0;
        p++;
        while (is_json_space(*p)) p++;
        const char *vstart = p;
        if (!json_scan_skip_value(&p)) return 0;
        if (rlen == klen && memcmp(ks, key, klen) == 0) {
            *out = vstart;
            *out_len = (size_t)(p - vstart);
            return 1;
        }
        while (is_json_space(*p)) p++;
        if (*p == ',') {
            p++;
            continue;
        }
        return 0;   /* '}' or end of line: the member is not there */
    }
}

int json_scan_copy_member_raw(const JsonVal *root, const char *line,
                              const char *key, char *out, size_t cap) {
    const char *start = NULL;
    size_t len = 0;
    if (!out || cap == 0) return 0;
    if (!json_get(root, key)) return 0;
    if (!json_scan_top_member_raw(line, key, &start, &len)) return 0;
    if (len >= cap) return 0;
    memcpy(out, start, len);
    out[len] = 0;
    return 1;
}

void json_scan_format_error(const JsonVal *eobj, char *out, size_t cap) {
    char code[64] = "";
    char msg[160] = "";
    if (eobj && eobj->type == JSON_OBJ) {
        const JsonVal *cv = json_get(eobj, "code");
        const JsonVal *mv = json_get(eobj, "message");
        if (cv && cv->type == JSON_NUM)
            snprintf(code, sizeof(code), "%lld", (long long)cv->num);
        else
            json_str_to(cv, code, sizeof(code));
        json_str_to(mv, msg, sizeof(msg));
    } else if (eobj && eobj->type == JSON_STR) {
        json_str_to(eobj, msg, sizeof(msg));
    }
    if (!code[0] && !msg[0]) snprintf(out, cap, "error");
    else if (!code[0]) snprintf(out, cap, "%s", msg);
    else if (!msg[0]) snprintf(out, cap, "%s", code);
    else snprintf(out, cap, "%s: %s", code, msg);
}
