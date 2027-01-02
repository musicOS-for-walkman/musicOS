/* ui_nfo.c - see ui_nfo.h. */
#include "frontends/lvgl/ui/ui_nfo.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MAX_FILE  (512 * 1024)
#define MAX_TEXT  (32 * 1024)

/* ---- characters ------------------------------------------------------------ */

static size_t put_utf8(char *out, unsigned long c) {
    if (c < 32 && c != '\n' && c != '\t') return 0;
    if (c > 0x10FFFF || (c >= 0xD800 && c < 0xE000)) return 0;
    if (c < 0x80) { out[0] = (char)c; return 1; }
    size_t n = c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
    for (size_t i = n - 1; i > 0; i--, c >>= 6) out[i] = (char)(0x80 | (c & 0x3F));
    out[0] = (char)((n == 2 ? 0xC0 : n == 3 ? 0xE0 : 0xF0) | c);
    return n;
}

/* Bytes of the valid UTF-8 character at `s`, 0 when it is not one. */
static size_t utf8_len(const char *s, size_t left) {
    const unsigned char c = (unsigned char)s[0];
    size_t n = c < 0x80 ? 1 : c >= 0xC2 && c < 0xE0 ? 2 : c >= 0xE0 && c < 0xF0 ? 3
             : c >= 0xF0 && c < 0xF5 ? 4 : 0;
    if (!n || n > left) return 0;
    for (size_t i = 1; i < n; i++)
        if (((unsigned char)s[i] & 0xC0) != 0x80) return 0;
    return n;
}

/* `s` starts with '&'.  Returns the bytes read, 0 when it is a plain '&'. */
static size_t entity(const char *s, size_t left, char *out, size_t *put) {
    static const struct { const char *name; const char *text; } NAMED[] = {
        { "amp", "&" }, { "lt", "<" }, { "gt", ">" }, { "quot", "\"" },
        { "apos", "'" }, { "nbsp", " " },
    };
    size_t end = 1;
    while (end < left && end < 12 && s[end] != ';') end++;
    if (end >= left || s[end] != ';') return 0;
    if (s[1] == '#') {
        char num[12] = "", *stop = NULL;
        const int hex = s[2] == 'x' || s[2] == 'X';
        const size_t from = hex ? 3 : 2;
        if (end <= from) return 0;
        memcpy(num, s + from, end - from);
        const unsigned long c = strtoul(num, &stop, hex ? 16 : 10);
        if (*stop) return 0;
        *put = put_utf8(out, c);
        return end + 1;
    }
    for (size_t i = 0; i < sizeof(NAMED) / sizeof(NAMED[0]); i++)
        if (strlen(NAMED[i].name) == end - 1 && !memcmp(s + 1, NAMED[i].name, end - 1)) {
            *put = strlen(NAMED[i].text);
            memcpy(out, NAMED[i].text, *put);
            return end + 1;
        }
    return 0;
}

/* ---- text ------------------------------------------------------------------- */

/* Some texts carry web page marks: a line break stays one, the rest goes. */
static void drop_tags(char *s) {
    char *w = s;
    for (const char *r = s; *r;) {
        const char next = r[0] == '<' ? r[1] : 0;
        const char *end = next == '/' || (next >= 'a' && next <= 'z') ||
                          (next >= 'A' && next <= 'Z') ? strchr(r, '>') : NULL;
        if (!end) { *w++ = *r++; continue; }
        if (!strncasecmp(r, "<br", 3) || !strncasecmp(r, "</p", 3)) *w++ = '\n';
        r = end + 1;
    }
    *w = 0;
}

/* One space between words, one line break between paragraphs. */
static void tidy(char *s) {
    char *w = s, gap = 0;
    for (const char *r = s; *r; r++) {
        if (*r == '\n' || *r == '\r') gap = '\n';
        else if (*r == ' ' || *r == '\t') gap = gap ? gap : ' ';
        else {
            if (gap && w > s) *w++ = gap;
            gap = 0;
            *w++ = *r;
        }
    }
    *w = 0;
}

static void cut_utf8(char *s, size_t max) {
    if (strlen(s) <= max) return;
    while (max > 0 && ((unsigned char)s[max] & 0xC0) == 0x80) max--;
    s[max] = 0;
}

static void one_line(char *out, size_t cap, const char *value, int join) {
    if (!value[0] || (out[0] && !join)) return;
    const size_t used = strlen(out), sep = used ? 2 : 0;
    if (used + sep + strlen(value) >= cap) return;      /* whole names only */
    snprintf(out + used, cap - used, "%s%s", sep ? ", " : "", value);
    for (char *p = out; *p; p++) if (*p == '\n') *p = ' ';
}

static void set_date(UiNfo *o, const char *v) {
    int y = 0, m = 0, d = 0;
    if (sscanf(v, "%4d-%2d-%2d", &y, &m, &d) < 1 || y < 1000 || y > 9999) return;
    if (m < 1 || m > 12) m = 0;
    if (!m || d < 1 || d > 31) d = 0;
    /* Media managers write 1 January when they only know the year. */
    if (m == 1 && d == 1) m = d = 0;
    /* Keep the more exact of two dates. */
    if (o->year && (!m || o->month)) return;
    o->year = y;
    o->month = m;
    o->day = d;
}

static void set_text(UiNfo *o, char *value) {
    if (o->text || !value[0]) return;
    cut_utf8(value, MAX_TEXT);
    o->text = strdup(value);
}

/* ---- elements ---------------------------------------------------------------- */

typedef struct {
    UiNfo *out;
    const char *text_name;      /* the element with the text */
    char *outline;              /* stands in when that one is empty */
} Reader;

static void element(Reader *r, const char *name, char *value) {
    drop_tags(value);
    tidy(value);
    if (!value[0]) return;
    if (!strcasecmp(name, r->text_name)) set_text(r->out, value);
    else if (!strcasecmp(name, "outline") && !r->outline) r->outline = strdup(value);
    else if (!strcasecmp(name, "genre")) one_line(r->out->genre, sizeof(r->out->genre), value, 1);
    else if (!strcasecmp(name, "label") || !strcasecmp(name, "studio"))
        one_line(r->out->label, sizeof(r->out->label), value, 0);
    else if (!strcasecmp(name, "releasedate") || !strcasecmp(name, "premiered") ||
             !strcasecmp(name, "year"))
        set_date(r->out, value);
}

static const char *find(const char *s, const char *end, const char *what) {
    const size_t n = strlen(what);
    for (; s + n <= end; s++)
        if (!memcmp(s, what, n)) return s;
    return NULL;
}

/* `s` is at '<' of a comment or declaration: returns what follows it. */
static const char *skip_special(const char *s, const char *end) {
    const char *stop = end - s >= 4 && !memcmp(s, "<!--", 4) ? "-->"
                     : s[1] == '?' ? "?>" : ">";
    const char *at = find(s + 2, end, stop);
    return at ? at + strlen(stop) : end;
}

/* Adds the characters up to the next '<' to the value. */
static const char *take_text(const char *s, const char *end, char *value, size_t *len) {
    while (s < end && *s != '<') {
        size_t put = 1, n = *s == '&' ? entity(s, (size_t)(end - s), value + *len, &put) : 0;
        if (!n) {
            n = utf8_len(s, (size_t)(end - s));
            if (!n) { s++; continue; }
            memcpy(value + *len, s, n);
            put = n;
        }
        *len += put;
        s += n;
    }
    return s;
}

static const char *take_cdata(const char *s, const char *end, char *value, size_t *len) {
    const char *stop = find(s, end, "]]>");
    const char *to = stop ? stop : end;
    while (s < to) {
        const size_t n = utf8_len(s, (size_t)(to - s));
        if (!n) { s++; continue; }
        memcpy(value + *len, s, n);
        *len += n;
        s += n;
    }
    return stop ? stop + 3 : end;
}

/* Reads every element right below the root.  `value` has room for the file. */
static int walk(Reader *r, const char *s, const char *end, const char *root, char *value) {
    char name[32] = "";
    int depth = 0, right = 0;
    size_t len = 0;
    while (s < end) {
        if (*s != '<') {
            const size_t before = len;
            s = take_text(s, end, value, &len);
            if (depth != 2) len = before;
            continue;
        }
        if (end - s >= 9 && !memcmp(s, "<![CDATA[", 9)) {
            const size_t before = len;
            s = take_cdata(s + 9, end, value, &len);
            if (depth != 2) len = before;
            continue;
        }
        if (end - s < 3) break;
        if (s[1] == '!' || s[1] == '?') { s = skip_special(s, end); continue; }
        const char *close = find(s, end, ">");
        if (!close) break;
        if (s[1] == '/') {
            if (depth == 2) {
                value[len] = 0;
                element(r, name, value);
            }
            if (--depth <= 0) break;
        } else if (close[-1] != '/') {
            const size_t n = strcspn(s + 1, " \t\r\n>");
            depth++;
            if (depth == 1) right = n == strlen(root) && !strncasecmp(s + 1, root, n);
            if (depth == 1 && !right) break;
            if (depth == 2) {
                snprintf(name, sizeof(name), "%.*s", n < sizeof(name) ? (int)n : 0, s + 1);
                len = 0;
            }
        }
        s = close + 1;
    }
    return right;
}

int ui_nfo_parse(const char *xml, size_t n, const char *root, UiNfo *out) {
    memset(out, 0, sizeof(*out));
    char *value = malloc(n + 1), *copy = malloc(n + 1);
    Reader r = { .out = out, .text_name = strcmp(root, "album") ? "biography" : "review" };
    int right = 0;
    if (value && copy) {
        memcpy(copy, xml, n);
        copy[n] = 0;
        right = walk(&r, copy, copy + n, root, value);
        if (r.outline) set_text(out, r.outline);
    }
    free(r.outline);
    free(copy);
    free(value);
    return right && (out->text || out->genre[0] || out->label[0] || out->year) ? 0 : -1;
}

int ui_nfo_load(const char *path, const char *root, UiNfo *out) {
    memset(out, 0, sizeof(*out));
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    int rc = -1;
    char *data = NULL;
    long size = fseek(f, 0, SEEK_END) == 0 ? ftell(f) : -1;
    if (size > 0 && size <= MAX_FILE && fseek(f, 0, SEEK_SET) == 0 &&
        (data = malloc((size_t)size)) != NULL &&
        fread(data, 1, (size_t)size, f) == (size_t)size)
        rc = ui_nfo_parse(data, (size_t)size, root, out);
    free(data);
    fclose(f);
    return rc;
}

void ui_nfo_free(UiNfo *nfo) {
    free(nfo->text);
    memset(nfo, 0, sizeof(*nfo));
}
