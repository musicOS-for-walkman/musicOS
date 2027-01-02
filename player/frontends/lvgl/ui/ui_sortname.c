/* ui_sortname.c - see ui_sortname.h. */
#include "frontends/lvgl/ui/ui_sortname.h"
#include "frontends/lvgl/ui/ui_sortname_cjk.h"

#include <stdatomic.h>
#include <string.h>
#include <strings.h>

#define KEY_MAX 160
#define UTF8_BAD 0xFFFFFFFFu

static _Atomic int g_cjk_pref = UI_SORT_CJK_ZH;

void ui_name_set_cjk_pref(UiSortCjkPref pref) {
    atomic_store_explicit(&g_cjk_pref,
                          pref == UI_SORT_CJK_JA ? UI_SORT_CJK_JA : UI_SORT_CJK_ZH,
                          memory_order_relaxed);
}

UiSortCjkPref ui_name_cjk_pref(void) {
    return (UiSortCjkPref)atomic_load_explicit(&g_cjk_pref, memory_order_relaxed);
}

void ui_name_set_locale(const char *locale) {
    if (locale &&
        (locale[0] == 'j' || locale[0] == 'J') &&
        (locale[1] == 'a' || locale[1] == 'A') &&
        (locale[2] == '\0' || locale[2] == '_' || locale[2] == '-' ||
         locale[2] == '.')) {
        ui_name_set_cjk_pref(UI_SORT_CJK_JA);
    } else {
        ui_name_set_cjk_pref(UI_SORT_CJK_ZH);
    }
}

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

/* Hiragana U+3041..U+3096 (Katakana U+30A1..U+30F6 maps onto this via -0x60). */
static const char *const KANA_BASE[86] = {
    "a","a","i","i","u","u","e","e","o","o",
    "ka","ga","ki","gi","ku","gu","ke","ge","ko","go",
    "sa","za","shi","ji","su","zu","se","ze","so","zo",
    "ta","da","chi","ji","","tsu","zu","te","de","to","do",
    "na","ni","nu","ne","no",
    "ha","ba","pa","hi","bi","pi","fu","bu","pu","he","be","pe","ho","bo","po",
    "ma","mi","mu","me","mo",
    "ya","ya","yu","yu","yo","yo",
    "ra","ri","ru","re","ro",
    "wa","wa","wi","we","wo","n","vu","ka","ke",
};
_Static_assert(sizeof KANA_BASE / sizeof KANA_BASE[0] == 0x3096 - 0x3041 + 1,
               "U+3041..U+3096");

/* Halfwidth Katakana U+FF66..U+FF9D mapped to normalized Hiragana/chouonpu. */
static const uint16_t HALF_KANA[56] = {
    0x3092,0x3041,0x3043,0x3045,0x3047,0x3049,0x3083,0x3085,0x3087,0x3063,
    0x30FC,0x3042,0x3044,0x3046,0x3048,0x304A,0x304B,0x304D,0x304F,0x3051,
    0x3053,0x3055,0x3057,0x3059,0x305B,0x305D,0x305F,0x3061,0x3064,0x3066,
    0x3068,0x306A,0x306B,0x306C,0x306D,0x306E,0x306F,0x3072,0x3075,0x3078,
    0x307B,0x307E,0x307F,0x3080,0x3081,0x3082,0x3084,0x3086,0x3088,0x3089,
    0x308A,0x308B,0x308C,0x308D,0x308F,0x3093,
};
_Static_assert(sizeof HALF_KANA / sizeof HALF_KANA[0] == 0xFF9D - 0xFF66 + 1,
               "U+FF66..U+FF9D");

/* Korean Revised Romanization tables for Hangul U+AC00..U+D7A3 and Jamo. */
static const char *const HG_LEAD[19] = {
    "g","kk","n","d","tt","r","m","b","pp","s","ss","","j","jj","ch","k","t","p","h",
};
static const char *const HG_VOWEL[21] = {
    "a","ae","ya","yae","eo","e","yeo","ye","o","wa","wae","oe","yo",
    "u","wo","we","wi","yu","eu","ui","i",
};
static const char *const HG_TAIL[28] = {
    "","k","k","k","n","n","n","t","l","l","l","l","l","l","l","l",
    "m","p","p","t","t","ng","t","t","k","t","p","t",
};
static const char *const HG_COMPAT[51] = {
    "g","kk","ks","n","nj","nh","d","tt","r","lg","lm","lb","ls","lt","lp","lh",
    "m","b","pp","bs","s","ss","","j","jj","ch","k","t","p","h",
    "a","ae","ya","yae","eo","e","yeo","ye","o","wa","wae","oe","yo",
    "u","wo","we","wi","yu","eu","ui","i",
};
_Static_assert(sizeof HG_COMPAT / sizeof HG_COMPAT[0] == 0x3163 - 0x3131 + 1,
               "U+3131..U+3163");

static void emit_ch(char *out, size_t *n, size_t cap, char ch) {
    if (*n + 1 < cap) out[(*n)++] = ch;
}

static void emit_str(char *out, size_t *n, size_t cap, const char *s) {
    while (s && *s && *n + 1 < cap) out[(*n)++] = *s++;
}

/* Decodes one UTF-8 codepoint; invalid bytes return UTF8_BAD and advance 1. */
static uint32_t utf8_next(const unsigned char **pp) {
    const unsigned char *p = *pp;
    unsigned c = p[0];
    if (c < 0x80u) {
        *pp = p + 1;
        return c;
    }
    if ((c & 0xE0u) == 0xC0u && (p[1] & 0xC0u) == 0x80u) {
        uint32_t cp = ((c & 0x1Fu) << 6) | (p[1] & 0x3Fu);
        if (cp >= 0x80u) {
            *pp = p + 2;
            return cp;
        }
    } else if ((c & 0xF0u) == 0xE0u &&
               (p[1] & 0xC0u) == 0x80u && (p[2] & 0xC0u) == 0x80u) {
        uint32_t cp = ((c & 0x0Fu) << 12) | ((p[1] & 0x3Fu) << 6) | (p[2] & 0x3Fu);
        if (cp >= 0x800u && (cp < 0xD800u || cp > 0xDFFFu)) {
            *pp = p + 3;
            return cp;
        }
    } else if ((c & 0xF8u) == 0xF0u &&
               (p[1] & 0xC0u) == 0x80u && (p[2] & 0xC0u) == 0x80u &&
               (p[3] & 0xC0u) == 0x80u) {
        uint32_t cp = ((c & 0x07u) << 18) | ((p[1] & 0x3Fu) << 12) |
                      ((p[2] & 0x3Fu) << 6) | (p[3] & 0x3Fu);
        if (cp >= 0x10000u && cp <= 0x10FFFFu) {
            *pp = p + 4;
            return cp;
        }
    }
    *pp = p + 1;
    return UTF8_BAD;
}

static const unsigned char *skip_leading(const char *name) {
    const unsigned char *s = (const unsigned char *)(name ? name : "");
    for (;;) {
        if (*s == ' ' || *s == '\t') { s++; continue; }
        if (s[0] == 0xE3 && s[1] == 0x80 && s[2] == 0x80) { s += 3; continue; }
        break;
    }
    if (strncasecmp((const char *)s, "the ", 4) == 0) {
        const unsigned char *rest = s + 4;
        while (*rest == ' ') rest++;
        if (*rest) return rest;
    }
    return s;
}

/* Scans up to 64 codepoints for kana or Japanese-only kanji hints. */
static int detect_japanese(const unsigned char *s) {
    const unsigned char *p = s;
    for (int i = 0; i < 64 && *p; i++) {
        uint32_t cp = utf8_next(&p);
        if (cp == UTF8_BAD) continue;
        if ((cp >= 0x3041u && cp <= 0x309Fu) ||
            (cp >= 0x30A1u && cp <= 0x30FFu) ||
            (cp >= 0xFF66u && cp <= 0xFF9Fu))
            return 1;
        if (cp >= 0x4E00u && cp <= 0x9FFFu && ui_sortname_is_jp_hint(cp))
            return 1;
    }
    return 0;
}

/* Reads one normalized Hiragana (U+3041..U+3096) or U+30FC from *pp, folding
 * Katakana and halfwidth Katakana + combining dakuten/handakuten. */
static uint32_t read_kana(const unsigned char **pp) {
    const unsigned char *p = *pp;
    uint32_t cp = utf8_next(&p);
    if (cp >= 0x3041u && cp <= 0x3096u) { *pp = p; return cp; }
    if (cp >= 0x30A1u && cp <= 0x30F6u) { *pp = p; return cp - 0x60u; }
    if (cp == 0x30FCu) { *pp = p; return 0x30FCu; }
    if (cp >= 0xFF66u && cp <= 0xFF9Du) {
        uint32_t h = HALF_KANA[cp - 0xFF66u];
        const unsigned char *q = p;
        uint32_t nxt = *q ? utf8_next(&q) : 0;
        if (nxt == 0xFF9Eu) {
            if (h == 0x3046u) { h = 0x3094u; p = q; }
            else if ((h >= 0x304Bu && h <= 0x3068u &&
                      ((h <= 0x3061u && (h & 1u)) || (h >= 0x3064u && !(h & 1u)))) ||
                     h == 0x306Fu || h == 0x3072u || h == 0x3075u ||
                     h == 0x3078u || h == 0x307Bu) {
                h += 1u;
                p = q;
            }
        } else if (nxt == 0xFF9Fu &&
                   (h == 0x306Fu || h == 0x3072u || h == 0x3075u ||
                    h == 0x3078u || h == 0x307Bu)) {
            h += 2u;
            p = q;
        }
        *pp = p;
        return h;
    }
    return 0;
}

static const char *kana_digraph(uint32_t a, uint32_t b) {
    /* Yoon: *i + ya/yu/yo */
    if (b == 0x3083u || b == 0x3085u || b == 0x3087u) {
        int vi = b == 0x3083u ? 0 : b == 0x3085u ? 1 : 2;
        static const struct { uint16_t k; const char *r[3]; } YOON[] = {
            {0x304Du, {"kya","kyu","kyo"}}, {0x304Eu, {"gya","gyu","gyo"}},
            {0x3057u, {"sha","shu","sho"}}, {0x3058u, {"ja","ju","jo"}},
            {0x3061u, {"cha","chu","cho"}}, {0x3062u, {"ja","ju","jo"}},
            {0x306Bu, {"nya","nyu","nyo"}}, {0x3072u, {"hya","hyu","hyo"}},
            {0x3073u, {"bya","byu","byo"}}, {0x3074u, {"pya","pyu","pyo"}},
            {0x307Fu, {"mya","myu","myo"}}, {0x308Au, {"rya","ryu","ryo"}},
        };
        for (size_t i = 0; i < sizeof(YOON) / sizeof(YOON[0]); i++)
            if (YOON[i].k == a) return YOON[i].r[vi];
    }
    /* Extended Katakana/loanword digraphs */
    if (a == 0x3075u) {   /* fu + small vowel -> fa/fi/fe/fo */
        if (b == 0x3041u) return "fa";
        if (b == 0x3043u) return "fi";
        if (b == 0x3047u) return "fe";
        if (b == 0x3049u) return "fo";
    }
    if (a == 0x3094u) {   /* vu + small vowel -> va/vi/ve/vo */
        if (b == 0x3041u) return "va";
        if (b == 0x3043u) return "vi";
        if (b == 0x3047u) return "ve";
        if (b == 0x3049u) return "vo";
    }
    if (a == 0x3046u) {   /* u + small vowel -> wi/we/wo */
        if (b == 0x3043u) return "wi";
        if (b == 0x3047u) return "we";
        if (b == 0x3049u) return "wo";
    }
    if (a == 0x3066u && b == 0x3043u) return "ti";
    if (a == 0x3067u && b == 0x3043u) return "di";
    if (a == 0x3068u && b == 0x3045u) return "tu";
    if (a == 0x3069u && b == 0x3045u) return "du";
    if (a == 0x3057u && b == 0x3047u) return "she";
    if (a == 0x3058u && b == 0x3047u) return "je";
    if (a == 0x3061u && b == 0x3047u) return "che";
    if (a == 0x3064u) {
        if (b == 0x3041u) return "tsa";
        if (b == 0x3043u) return "tsi";
        if (b == 0x3047u) return "tse";
        if (b == 0x3049u) return "tso";
    }
    return NULL;
}

static int is_vowel(char c) {
    return c == 'a' || c == 'e' || c == 'i' || c == 'o' || c == 'u';
}

/* Consumes a kana unit (including sokuon or digraph) and emits Hepburn romaji. */
static int emit_kana(const unsigned char **pp, char *out, size_t *n, size_t cap) {
    const unsigned char *p = *pp;
    uint32_t k = read_kana(&p);
    if (!k) return 0;
    *pp = p;
    if (k == 0x30FCu) return 1;   /* chouonpu: fold away */
    if (k == 0x3063u) {           /* sokuon: double following consonant */
        const unsigned char *q = *pp;
        uint32_t nk = read_kana(&q);
        if (nk >= 0x3041u && nk <= 0x3096u) {
            const char *r = KANA_BASE[nk - 0x3041u];
            if (r[0] && !is_vowel(r[0]))
                emit_ch(out, n, cap, r[0] == 'c' ? 't' : r[0]);
        }
        return 1;
    }
    const unsigned char *q = *pp;
    uint32_t k2 = read_kana(&q);
    if (k2) {
        const char *dg = kana_digraph(k, k2);
        if (dg) {
            *pp = q;
            emit_str(out, n, cap, dg);
            return 1;
        }
    }
    emit_str(out, n, cap, KANA_BASE[k - 0x3041u]);
    return 1;
}

static int emit_hangul(uint32_t cp, char *out, size_t *n, size_t cap) {
    if (cp >= 0xAC00u && cp <= 0xD7A3u) {
        uint32_t s = cp - 0xAC00u;
        emit_str(out, n, cap, HG_LEAD[s / 588u]);
        emit_str(out, n, cap, HG_VOWEL[(s % 588u) / 28u]);
        emit_str(out, n, cap, HG_TAIL[s % 28u]);
        return 1;
    }
    if (cp >= 0x3131u && cp <= 0x3163u) {
        emit_str(out, n, cap, HG_COMPAT[cp - 0x3131u]);
        return 1;
    }
    if (cp >= 0x1100u && cp <= 0x1112u) {
        emit_str(out, n, cap, HG_LEAD[cp - 0x1100u]);
        return 1;
    }
    if (cp >= 0x1161u && cp <= 0x1175u) {
        emit_str(out, n, cap, HG_VOWEL[cp - 0x1161u]);
        return 1;
    }
    if (cp >= 0x11A8u && cp <= 0x11C2u) {
        emit_str(out, n, cap, HG_TAIL[cp - 0x11A8u + 1u]);
        return 1;
    }
    return 0;
}

void ui_name_key(const char *name, char *out, size_t cap) {
    size_t n = 0;
    const unsigned char *s = skip_leading(name);
    if (!cap) return;
    int is_jp = (ui_name_cjk_pref() == UI_SORT_CJK_JA) || detect_japanese(s);
    const char *last_kanji = NULL;

    while (*s && n + 1 < cap) {
        if (emit_kana(&s, out, &n, cap)) {
            last_kanji = NULL;
            continue;
        }
        const unsigned char *start = s;
        uint32_t cp = utf8_next(&s);
        if (cp == UTF8_BAD) {
            emit_ch(out, &n, cap, (char)*start);
            last_kanji = NULL;
            continue;
        }
        if (cp < 0x80u) {
            emit_ch(out, &n, cap, (char)(cp >= 'A' && cp <= 'Z' ? cp + 32 : cp));
            last_kanji = NULL;
            continue;
        }
        if (cp >= 0xC0u && cp <= 0x17Fu) {
            emit_ch(out, &n, cap, cp < 0x100u ? LATIN1[cp - 0xC0u]
                                              : LATIN_A[cp - 0x100u]);
            last_kanji = NULL;
            continue;
        }
        if (cp >= 0x300u && cp <= 0x36Fu)   /* separate accent mark */
            continue;
        if (cp >= 0xFF01u && cp <= 0xFF5Eu) {   /* fullwidth ASCII */
            uint32_t a = cp - 0xFEE0u;
            emit_ch(out, &n, cap, (char)(a >= 'A' && a <= 'Z' ? a + 32 : a));
            last_kanji = NULL;
            continue;
        }
        if (cp == 0x3005u && last_kanji) {   /* iteration mark */
            emit_str(out, &n, cap, last_kanji);
            continue;
        }
        if (emit_hangul(cp, out, &n, cap)) {
            last_kanji = NULL;
            continue;
        }
        if (cp >= 0x4E00u && cp <= 0x9FFFu) {
            uint32_t win[6];
            const unsigned char *ends[6];
            size_t wlen = 1;
            win[0] = cp;
            ends[0] = s;
            const unsigned char *peek = s;
            while (wlen < 6 && *peek) {
                uint32_t ncp = utf8_next(&peek);
                if (ncp == UTF8_BAD) break;
                win[wlen] = ncp;
                ends[wlen] = peek;
                wlen++;
            }
            size_t consumed = 0;
            const char *ph = ui_sortname_phrase(win, wlen, is_jp, &consumed);
            if (ph && consumed > 0) {
                emit_str(out, &n, cap, ph);
                s = ends[consumed - 1];
                last_kanji = ph;
                continue;
            }
            const char *r = is_jp ? ui_sortname_jp_kanji(cp) : NULL;
            if (!r) r = ui_sortname_pinyin(cp);
            if (r) {
                emit_str(out, &n, cap, r);
                last_kanji = r;
                continue;
            }
        }
        /* Unmapped non-ASCII: copy original UTF-8 bytes verbatim. */
        for (const unsigned char *q = start; q < s && n + 1 < cap; q++)
            out[n++] = (char)*q;
        last_kanji = NULL;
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
