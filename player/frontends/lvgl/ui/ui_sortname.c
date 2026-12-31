/* ui_sortname.c - see ui_sortname.h. */
#include "frontends/lvgl/ui/ui_sortname.h"

#include <string.h>
#include <strings.h>

#define KEY_MAX 160

/* U+00C0..U+00FF and U+0100..U+017F without their accents. */
static const char LATIN1[] =
    "aaaaaaaceeeeiiiidnooooo*ouuuuyts"
    "aaaaaaaceeeeiiiidnooooo/ouuuuyty";
static const char LATIN_A[] =
    "aaaaaaccccccccddddeeeeeeeeeegggggggghhhhiiiiiiiiiiiijjkkk"
    "llllllllllnnnnnnnnnoooooooorrrrrrssssssssttttttuuuuuuuuuuuu"
    "wwyyyzzzzzzs";
_Static_assert(sizeof LATIN1 == 64 + 1, "U+00C0..U+00FF");
_Static_assert(sizeof LATIN_A == 128 + 1, "U+0100..U+017F");

static const char *skip_article(const char *s) {
    while (*s == ' ' || *s == '\t') s++;
    if (strncasecmp(s, "the ", 4) == 0) {
        const char *rest = s + 4;
        while (*rest == ' ') rest++;
        if (*rest) return rest;
    }
    return s;
}

void ui_name_key(const char *name, char *out, size_t cap) {
    size_t n = 0;
    const unsigned char *s =
        (const unsigned char *)skip_article(name ? name : "");
    if (!cap) return;
    while (*s && n + 1 < cap) {
        unsigned c = *s;
        if (c < 0x80) {
            out[n++] = (char)(c >= 'A' && c <= 'Z' ? c + 32 : c);
            s++;
            continue;
        }
        if (c >= 0xC3 && c <= 0xCD && (s[1] & 0xC0) == 0x80) {
            unsigned cp = ((c & 0x1F) << 6) | (s[1] & 0x3F);
            if (cp >= 0xC0 && cp <= 0x17F) {
                out[n++] = cp < 0x100 ? LATIN1[cp - 0xC0] : LATIN_A[cp - 0x100];
                s += 2;
                continue;
            }
            if (cp >= 0x300 && cp <= 0x36F) {   /* separate accent mark */
                s += 2;
                continue;
            }
        }
        out[n++] = (char)c;
        s++;
    }
    out[n] = 0;
}

static char key_section(const char *key) {
    return key[0] >= 'a' && key[0] <= 'z' ? (char)(key[0] - 32) : '#';
}

char ui_name_section(const char *name) {
    char key[8];
    ui_name_key(name, key, sizeof(key));
    return key_section(key);
}

int ui_name_cmp(const char *a, const char *b) {
    char ka[KEY_MAX], kb[KEY_MAX];
    if (a == b) return 0;   /* rows share equal strings */
    ui_name_key(a, ka, sizeof(ka));
    ui_name_key(b, kb, sizeof(kb));
    int r = (int)key_section(ka) - (int)key_section(kb);
    if (!r) r = strcmp(ka, kb);
    return r ? r : strcmp(a, b);
}

uint64_t ui_name_prefix(const char *name) {
    char key[8] = "";
    ui_name_key(name, key, sizeof(key));
    uint64_t v = (unsigned char)key_section(key);
    size_t len = strlen(key);
    for (size_t i = 0; i < 7; i++)
        v = (v << 8) | (i < len ? (unsigned char)key[i] : 0);
    return v;
}
