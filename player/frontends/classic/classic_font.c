// SPDX-License-Identifier: GPL-3.0-or-later
/* classic_font.c - FreeType UTF-8 + CJK LRU glyph bitmap cache. */
#include "classic_font.h"

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CF_CACHE_SLOTS 512
#define CF_MAX_FACES   4

typedef struct CfGlyph {
    uint32_t cp;
    int      px;
    bool     bold;
    int      w;
    int      h;
    int      left;
    int      top;
    int      adv;
    uint32_t stamp;
    uint8_t *alpha;
} CfGlyph;

struct ClassicFont {
    FT_Library lib;
    FT_Face    faces[CF_MAX_FACES];
    int        face_px[CF_MAX_FACES];
    int        nfaces;
    bool       bold;
    uint32_t   clock;
    CfGlyph    slots[CF_CACHE_SLOTS];
};

static const char *const k_font_candidates[] = {
    "/opt3/musicOS/data/font.otf",
    "/contents/musicOS/player/font.otf",
    "/tmp/musicos-player-font.otf",
    "/contents/pal/fonts/launcher-font.otf",
    "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
    "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
    "/usr/share/fonts/adobe-source-han-sans/SourceHanSansCN-Regular.otf",
    "/usr/share/fonts/truetype/noto/NotoSansCJK-Regular.ttc",
    "/usr/share/fonts/wenquanyi/wqy-zenhei/wqy-zenhei.ttc",
    "/System/Library/Fonts/PingFang.ttc",
    "/System/Library/Fonts/STHeiti Medium.ttc",
    "/usr/share/fonts/noto/NotoSans-Regular.ttf",
    "/usr/share/fonts/TTF/DejaVuSans.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    NULL
};

/* Stock Walkman three-face chain on read-only /system: SST UI covers Latin
 * and digits, DFHei covers CJK ideographs (its ASCII outlines are empty so it
 * must never be primary), and SSTJpPro covers kana and CJK punctuation. */
static const char *const k_oem_faces[] = {
    "SSTUI-Roman.ttf",
    "DFHeiW5-A-SONY-CTC.ttf",
    "SSTJpPro-Regular.otf",
    NULL,
};

static bool try_open_face(FT_Library lib, const char *p, FT_Face *out,
                          bool require_cjk) {
    if (!p || !p[0] || access(p, R_OK) != 0) return false;
    FT_Face face = NULL;
    if (FT_New_Face(lib, p, 0, &face) != 0) return false;
    if (require_cjk && FT_Get_Char_Index(face, 0x4E2Du) == 0) {
        FT_Done_Face(face);
        return false;
    }
    *out = face;
    return true;
}

static bool font_append_face(ClassicFont *f, const char *p, bool require_cjk) {
    if (f->nfaces >= CF_MAX_FACES) return false;
    FT_Face face = NULL;
    if (!try_open_face(f->lib, p, &face, require_cjk)) return false;
    f->faces[f->nfaces] = face;
    f->face_px[f->nfaces] = 0;
    f->nfaces++;
    return true;
}

static void open_from_chain(ClassicFont *f, const char *chain) {
    if (!chain || !chain[0]) return;
    const char *p = chain;
    while (*p && f->nfaces < CF_MAX_FACES) {
        const char *sep = strchr(p, ':');
        size_t len = sep ? (size_t)(sep - p) : strlen(p);
        if (len > 0 && len < 512) {
            char seg[512];
            memcpy(seg, p, len);
            seg[len] = '\0';
            (void)font_append_face(f, seg, false);
        }
        if (!sep) break;
        p = sep + 1;
    }
}

static void open_oem_fallback(ClassicFont *f, bool cjk_only) {
    const char *dir = getenv("MUSICOS_OEM_FONT_DIR");
    if (!dir || !dir[0]) dir = "/system/vendor/sony/lib/fonts";
    for (int i = cjk_only ? 1 : 0;
         k_oem_faces[i] && f->nfaces < CF_MAX_FACES; i++) {
        char seg[512];
        int n = snprintf(seg, sizeof(seg), "%s/%s", dir, k_oem_faces[i]);
        if (n > 0 && (size_t)n < sizeof(seg))
            (void)font_append_face(f, seg, false);
    }
}

static bool font_has_cjk(const ClassicFont *f) {
    for (int i = 0; i < f->nfaces; i++) {
        if (FT_Get_Char_Index(f->faces[i], 0x4E2Du) != 0) return true;
    }
    return false;
}

ClassicFont *classic_font_open(const char *path) {
    ClassicFont *f = (ClassicFont *)calloc(1, sizeof(*f));
    if (!f) return NULL;
    if (FT_Init_FreeType(&f->lib) != 0) {
        free(f);
        return NULL;
    }

    if (path && path[0]) {
        open_from_chain(f, path);
    } else {
        const char *env = getenv("MUSICOS_FONT");
        if (!env || !env[0]) env = getenv("SPIKE_FONT");
        if (env && env[0]) open_from_chain(f, env);
    }
    for (int i = 0; f->nfaces == 0 && k_font_candidates[i]; i++)
        (void)font_append_face(f, k_font_candidates[i], false);
    if (f->nfaces == 0)
        open_oem_fallback(f, false);
    if (f->nfaces == 0) {
        fprintf(stderr, "[classic-font] no readable font found\n");
        FT_Done_FreeType(f->lib);
        free(f);
        return NULL;
    }
    if (!font_has_cjk(f)) {
        for (int i = 0; !font_has_cjk(f) && k_font_candidates[i]; i++)
            (void)font_append_face(f, k_font_candidates[i], true);
        if (!font_has_cjk(f))
            open_oem_fallback(f, true);
    }
    return f;
}

void classic_font_close(ClassicFont *f) {
    if (!f) return;
    for (int i = 0; i < CF_CACHE_SLOTS; i++) free(f->slots[i].alpha);
    for (int i = f->nfaces - 1; i >= 0; i--) {
        if (f->faces[i]) FT_Done_Face(f->faces[i]);
    }
    if (f->lib) FT_Done_FreeType(f->lib);
    free(f);
}

static uint32_t utf8_next(const char **p) {
    const unsigned char *s = (const unsigned char *)*p;
    if (!s || !*s) return 0;
    uint32_t c = s[0];
    if (c < 0x80u) { *p += 1; return c; }
    if ((c & 0xE0u) == 0xC0u && s[1]) {
        *p += 2;
        return ((c & 0x1Fu) << 6) | (s[1] & 0x3Fu);
    }
    if ((c & 0xF0u) == 0xE0u && s[1] && s[2]) {
        *p += 3;
        return ((c & 0x0Fu) << 12) | ((uint32_t)(s[1] & 0x3Fu) << 6) |
               (s[2] & 0x3Fu);
    }
    if ((c & 0xF8u) == 0xF0u && s[1] && s[2] && s[3]) {
        *p += 4;
        return ((c & 0x07u) << 18) | ((uint32_t)(s[1] & 0x3Fu) << 12) |
               ((uint32_t)(s[2] & 0x3Fu) << 6) | (s[3] & 0x3Fu);
    }
    *p += 1;
    return '?';
}

void classic_font_set_bold(ClassicFont *f, bool bold) {
    if (f) f->bold = bold;
}

static const CfGlyph *get_glyph(ClassicFont *f, int px, uint32_t cp) {
    if (!f || f->nfaces <= 0 || px <= 0) return NULL;
    bool bold = f->bold;
    f->clock++;

    int victim = 0;
    uint32_t oldest = UINT32_MAX;
    for (int i = 0; i < CF_CACHE_SLOTS; i++) {
        if (f->slots[i].px == px && f->slots[i].cp == cp &&
            f->slots[i].bold == bold) {
            f->slots[i].stamp = f->clock;
            return &f->slots[i];
        }
        if (f->slots[i].px == 0) {
            victim = i;
            oldest = 0;
            break;
        }
        if (f->slots[i].stamp < oldest) {
            oldest = f->slots[i].stamp;
            victim = i;
        }
    }

    int use_idx = 0;
    FT_UInt gi = FT_Get_Char_Index(f->faces[0], cp);
    for (int i = 1; gi == 0 && i < f->nfaces; i++) {
        FT_UInt fgi = FT_Get_Char_Index(f->faces[i], cp);
        if (fgi != 0) {
            use_idx = i;
            gi = fgi;
        }
    }
    FT_Face use = f->faces[use_idx];
    if (f->face_px[use_idx] != px) {
        if (FT_Set_Pixel_Sizes(use, 0, (FT_UInt)px) != 0) return NULL;
        f->face_px[use_idx] = px;
    }
    if (FT_Load_Glyph(use, gi, FT_LOAD_DEFAULT) != 0) return NULL;

    FT_GlyphSlot g = use->glyph;
    if (bold && g->format == FT_GLYPH_FORMAT_OUTLINE) {
        FT_Pos str = (FT_Pos)((px * 64) / 22);
        if (str < 32) str = 32;
        (void)FT_Outline_Embolden(&g->outline, str);
        g->advance.x += str;
    }
    if (FT_Render_Glyph(g, FT_RENDER_MODE_NORMAL) != 0) return NULL;

    CfGlyph *slot = &f->slots[victim];
    free(slot->alpha);
    slot->alpha = NULL;
    slot->cp = cp;
    slot->px = px;
    slot->bold = bold;
    slot->w = (int)g->bitmap.width;
    slot->h = (int)g->bitmap.rows;
    slot->left = g->bitmap_left;
    slot->top = g->bitmap_top;
    slot->adv = (int)(g->advance.x >> 6);
    slot->stamp = f->clock;

    if (slot->w > 0 && slot->h > 0 && g->bitmap.buffer) {
        size_t sz = (size_t)slot->w * (size_t)slot->h;
        slot->alpha = (uint8_t *)malloc(sz);
        if (slot->alpha) {
            for (int r = 0; r < slot->h; r++) {
                memcpy(slot->alpha + (size_t)r * (size_t)slot->w,
                       g->bitmap.buffer + (size_t)r * (size_t)g->bitmap.pitch,
                       (size_t)slot->w);
            }
        }
    }
    return slot;
}

static void blit_glyph(ClassicCanvas *c, const CfGlyph *g, int pen_x,
                       int baseline_y, uint32_t col) {
    if (!g || !g->alpha || g->w <= 0 || g->h <= 0) return;
    int gx = pen_x + g->left;
    int gy = baseline_y - g->top;
    uint32_t ca = (col >> 24) & 0xFFu;
    for (int r = 0; r < g->h; r++) {
        int py = gy + r;
        if (py < c->clip_y0 || py >= c->clip_y1) continue;
        uint32_t *drow = c->px + (size_t)py * (size_t)c->w;
        const uint8_t *srow = g->alpha + (size_t)r * (size_t)g->w;
        for (int col_i = 0; col_i < g->w; col_i++) {
            int px = gx + col_i;
            if (px < c->clip_x0 || px >= c->clip_x1) continue;
            uint32_t a = ((uint32_t)srow[col_i] * ca) / 255u;
            if (a == 0) continue;
            uint32_t dst = drow[px];
            uint32_t inv = 255u - a;
            uint32_t rb = ((col & 0x00FF00FFu) * a + (dst & 0x00FF00FFu) * inv + 0x00800080u) >> 8;
            uint32_t gr = ((col & 0x0000FF00u) * a + (dst & 0x0000FF00u) * inv + 0x00008000u) >> 8;
            drow[px] = 0xFF000000u | (rb & 0x00FF00FFu) | (gr & 0x0000FF00u);
        }
    }
}

int classic_font_measure(ClassicFont *f, int px, const char *utf8) {
    if (!f || !utf8) return 0;
    int w = 0;
    const char *p = utf8;
    while (*p) {
        uint32_t cp = utf8_next(&p);
        const CfGlyph *g = get_glyph(f, px, cp);
        if (g) w += g->adv;
    }
    return w;
}

void classic_font_draw(ClassicFont *f, ClassicCanvas *c, int x, int y,
                       int px, uint32_t col, const char *utf8, int max_w) {
    if (!f || !c || !utf8 || !utf8[0]) return;
    int baseline = y + (px * 82) / 100;
    int ell_w = 0;
    bool need_ell = false;
    if (max_w > 0 && classic_font_measure(f, px, utf8) > max_w) {
        need_ell = true;
        ell_w = classic_font_measure(f, px, "...");
    }

    int pen = x;
    int limit = max_w > 0 ? x + max_w - (need_ell ? ell_w : 0) : 0;
    const char *p = utf8;
    while (*p) {
        uint32_t cp = utf8_next(&p);
        const CfGlyph *g = get_glyph(f, px, cp);
        if (!g) continue;
        if (max_w > 0 && pen + g->adv > limit) break;
        blit_glyph(c, g, pen, baseline, col);
        pen += g->adv;
    }
    if (need_ell) {
        const char *e = "...";
        while (*e) {
            uint32_t cp = utf8_next(&e);
            const CfGlyph *g = get_glyph(f, px, cp);
            if (!g) continue;
            blit_glyph(c, g, pen, baseline, col);
            pen += g->adv;
        }
    }
}

void classic_font_draw_right(ClassicFont *f, ClassicCanvas *c, int right_x,
                             int y, int px, uint32_t col, const char *utf8) {
    int w = classic_font_measure(f, px, utf8);
    classic_font_draw(f, c, right_x - w, y, px, col, utf8, 0);
}

void classic_font_draw_center(ClassicFont *f, ClassicCanvas *c, int cx,
                              int y, int px, uint32_t col, const char *utf8) {
    int w = classic_font_measure(f, px, utf8);
    classic_font_draw(f, c, cx - w / 2, y, px, col, utf8, 0);
}

int classic_font_draw_wrap(ClassicFont *f, ClassicCanvas *c, int x, int y,
                           int px, int line_h, uint32_t col, const char *utf8,
                           int max_w, int max_lines) {
    if (!f || !c || !utf8 || !utf8[0] || max_lines <= 0) return 0;
    const char *p = utf8;
    int line = 0;
    while (*p && line < max_lines) {
        if (line == max_lines - 1) {
            classic_font_draw(f, c, x, y + line * line_h, px, col, p, max_w);
            line++;
            break;
        }
        const char *start = p;
        const char *last_fit = p;
        const char *last_space = NULL;
        int w = 0;
        while (*p) {
            const char *cur = p;
            uint32_t cp = utf8_next(&p);
            const CfGlyph *g = get_glyph(f, px, cp);
            int adv = g ? g->adv : 0;
            if (w + adv > max_w && last_fit > start) {
                p = cur;
                break;
            }
            w += adv;
            last_fit = p;
            if (cp == ' ') last_space = cur;
        }
        const char *cut = (*p && last_space && last_space > start)
                              ? last_space
                              : last_fit;
        char buf[256];
        size_t len = (size_t)(cut - start);
        if (len >= sizeof(buf)) len = sizeof(buf) - 1;
        memcpy(buf, start, len);
        buf[len] = '\0';
        classic_font_draw(f, c, x, y + line * line_h, px, col, buf, max_w);
        p = cut;
        while (*p == ' ') p++;
        line++;
    }
    return line * line_h;
}
