/* ref_ui.c - software renderer of musicos-ui-ref (ADR-0100 Phase 2b).
 *
 * Pure C99 + the SDK's read-only projections: no LVGL, no EGL, no core
 * header.  The framebuffer is BGRA (SDL_PIXELFORMAT_ARGB8888 in memory), the
 * same layout bootui/present.c and host/present_sdl3.c upload.
 */
#include "ref_ui.h"

#include <stdio.h>
#include <string.h>

/* Generated PSF2 8x16 Latin-1 glyph table (bootui/font8x16.h): the same font
 * the boot UI ships, so the reference frontend needs no FreeType and no asset
 * file.  Non-Latin codepoints render as '?'. */
#include "font8x16.h"

#define REF_STATUS_H 48
#define REF_HEADER_H 104
#define REF_ROW_H 48
#define REF_FOOTER_H 56

/* 0xAARRGGBB in a uint32 is B,G,R,A in little-endian memory, i.e. the BGRA
 * layout the presenters expect. */
#define COL_BG      0xff0f1216u
#define COL_BAR     0xff1b2128u
#define COL_BAR_HI  0xff2a3440u
#define COL_TEXT    0xffe8edf2u
#define COL_DIM     0xff8b98a5u
#define COL_ACCENT  0xff4fa3ffu
#define COL_GOOD    0xff52c879u
#define COL_WARN    0xffe0b050u
#define COL_ROW_ALT 0xff151a20u
#define COL_ROW_CUR 0xff233a52u
#define COL_TRACK   0xff2a3440u

typedef struct RefCanvas {
    uint32_t *px;
    int w, h;
} RefCanvas;

void ref_ui_layout(RefLayout *out, int w, int h) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->w = w;
    out->h = h;
    out->status_h = REF_STATUS_H;
    out->header_h = REF_HEADER_H;
    out->row_h = REF_ROW_H;
    out->footer_h = REF_FOOTER_H;
    int rows = (h - REF_STATUS_H - REF_HEADER_H - REF_FOOTER_H) / REF_ROW_H;
    out->rows = rows > 0 ? rows : 1;
}

void ref_ui_init(RefUiState *st) {
    if (!st) return;
    memset(st, 0, sizeof(*st));
    st->page = 0;
}

void ref_ui_toast(RefUiState *st, const char *text, uint32_t now_ms,
                  uint32_t ms) {
    if (!st) return;
    snprintf(st->toast, sizeof(st->toast), "%s", text ? text : "");
    st->toast_until_ms = now_ms + (ms ? ms : 2000u);
}

static uint32_t page_size(const RefLayout *l) {
    return (uint32_t)(l->rows > 0 ? l->rows : 1);
}

static uint32_t page_count(const MfClient *mf, const RefLayout *l) {
    int64_t n = mf_lib_page_count(mf);
    if (n <= 0) return 1;
    return (uint32_t)((n + (int64_t)page_size(l) - 1) / (int64_t)page_size(l));
}

static void fill(RefCanvas *c, int x, int y, int w, int h, uint32_t col) {
    if (w <= 0 || h <= 0) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > c->w) w = c->w - x;
    if (y + h > c->h) h = c->h - y;
    for (int row = 0; row < h; row++) {
        uint32_t *p = c->px + (size_t)(y + row) * (size_t)c->w + x;
        for (int i = 0; i < w; i++) p[i] = col;
    }
}

/* Decode one UTF-8 codepoint; anything outside the Latin-1 glyph table becomes
 * '?'.  A truncated sequence consumes what is there instead of running off. */
static int next_codepoint(const char *s, unsigned *cp) {
    const unsigned char *p = (const unsigned char *)s;
    if (!p[0]) { *cp = 0; return 0; }
    if (p[0] < 0x80) {
        *cp = (p[0] >= 32 && p[0] < 127) ? p[0] : 0;
        return 1;
    }
    int n = 1;
    if ((p[0] & 0xe0) == 0xc0) n = 2;
    else if ((p[0] & 0xf0) == 0xe0) n = 3;
    else if ((p[0] & 0xf8) == 0xf0) n = 4;
    for (int i = 1; i < n; i++) {
        if (!p[i]) { *cp = 0; return i; }
    }
    *cp = '?';
    return n;
}

static int glyph_draw(RefCanvas *c, int x, int y, unsigned cp, int scale,
                      uint32_t col) {
    if (cp < 32 || cp > 126) cp = '?';
    const unsigned char *g = font8x16[cp - 32];
    for (int gy = 0; gy < 16; gy++) {
        unsigned bits = g[gy];
        if (!bits) continue;
        for (int gx = 0; gx < 8; gx++) {
            if (!(bits & (0x80u >> gx))) continue;
            fill(c, x + gx * scale, y + gy * scale, scale, scale, col);
        }
    }
    return 8 * scale;
}

static int text_width(const char *s, int scale) {
    int cells = 0;
    unsigned cp = 0;
    while (s && *s) {
        int n = next_codepoint(s, &cp);
        if (n == 0 || cp == 0) break;
        s += n;
        cells++;
    }
    return cells * 8 * scale;
}

/* Draw clipped to maxw (<= 0 means "to the panel edge").  Returns the drawn
 * width. */
static int text_draw(RefCanvas *c, int x, int y, const char *s, int scale,
                     uint32_t col, int maxw) {
    int drawn = 0;
    unsigned cp = 0;
    if (maxw <= 0) maxw = c->w - x;
    while (s && *s) {
        int n = next_codepoint(s, &cp);
        if (n == 0 || cp == 0) break;
        if (drawn + 8 * scale > maxw) break;
        glyph_draw(c, x + drawn, y, cp, scale, col);
        drawn += 8 * scale;
        s += n;
    }
    return drawn;
}

static void text_right(RefCanvas *c, int right, int y, const char *s, int scale,
                       uint32_t col) {
    int w = text_width(s, scale);
    text_draw(c, right - w, y, s, scale, col, w);
}

static const char *sync_name(MfSyncState s) {
    switch (s) {
    case MF_SYNC_OFFLINE: return "OFFLINE";
    case MF_SYNC_CONNECTING: return "CONNECTING";
    case MF_SYNC_SYNCING: return "SYNCING";
    case MF_SYNC_RESYNCING: return "RESYNC";
    case MF_SYNC_ONLINE: return "ONLINE";
    default: return "?";
    }
}

static void fmt_time(int64_t ms, char *out, size_t cap) {
    if (ms < 0) ms = 0;
    int64_t total = ms / 1000;
    int64_t h = total / 3600;
    int64_t m = (total / 60) % 60;
    int64_t s = total % 60;
    if (h > 0) snprintf(out, cap, "%lld:%02lld:%02lld", (long long)h,
                        (long long)m, (long long)s);
    else snprintf(out, cap, "%lld:%02lld", (long long)m, (long long)s);
}

static void draw_status(RefCanvas *c, const MfClient *mf) {
    const MfView *v = mf_view(mf);
    char buf[64];
    fill(c, 0, 0, c->w, REF_STATUS_H, COL_BAR);
    fill(c, 0, REF_STATUS_H - 2, c->w, 2, COL_TRACK);

    text_draw(c, 12, 16, "musicOS / ref", 1, COL_ACCENT, 200);

    const char *state = v ? sync_name(v->sync_state) : "OFFLINE";
    uint32_t sc = (v && v->sync_state == MF_SYNC_ONLINE) ? COL_GOOD : COL_WARN;
    text_draw(c, 190, 16, state, 1, sc, 100);

    if (v) {
        snprintf(buf, sizeof(buf), "%d%%", v->volume.value * 100 / 120);
        text_right(c, c->w - 96, 16, buf, 1, COL_DIM);
        if (v->power.battery_capacity >= 0) {
            snprintf(buf, sizeof(buf), "%s%d%%", v->power.charging ? "+" : "",
                     v->power.battery_capacity);
            text_right(c, c->w - 12, 16, buf, 1,
                       v->power.battery_capacity < 20 ? COL_WARN : COL_DIM);
        } else {
            text_right(c, c->w - 12, 16, "batt?", 1, COL_DIM);
        }
    }
}

static void draw_header(RefCanvas *c, const MfClient *mf, const RefLayout *l) {
    const MfView *v = mf_view(mf);
    const MfPlaybackView *pb = v ? &v->playback : NULL;
    int x = 12;
    int y = REF_STATUS_H + 8;

    if (!pb || pb->song < 0) {
        text_draw(c, x, y, "No track selected", 2, COL_TEXT, c->w - 24);
        text_draw(c, x, y + 40, "tap a row below to start playback", 1,
                  COL_DIM, c->w - 24);
        return;
    }
    text_draw(c, x, y, pb->title[0] ? pb->title : "(untitled)", 2, COL_TEXT,
              c->w - 24);
    char sub[MF_MAX_ARTIST + MF_MAX_ALBUM + 8];
    if (pb->album[0])
        snprintf(sub, sizeof(sub), "%s - %s", pb->artist, pb->album);
    else
        snprintf(sub, sizeof(sub), "%s", pb->artist);
    text_draw(c, x, y + 36, sub, 1, COL_DIM, c->w - 24);

    char cur[24], dur[24], line[64];
    fmt_time(pb->position_ms, cur, sizeof(cur));
    fmt_time(pb->duration_ms, dur, sizeof(dur));
    snprintf(line, sizeof(line), "%s / %s  %s", cur, dur,
             pb->playing ? "PLAYING" : "PAUSED");
    text_draw(c, x, y + 56, line, 1, pb->playing ? COL_GOOD : COL_DIM,
              c->w - 24);

    int bar_x = x, bar_y = REF_STATUS_H + REF_HEADER_H - 14;
    int bar_w = l->w - 24;
    fill(c, bar_x, bar_y, bar_w, 6, COL_TRACK);
    int64_t total = pb->duration_ms;
    int64_t pos = pb->position_ms;
    if (total > 0 && pos > 0) {
        int64_t fw = (int64_t)bar_w * (pos > total ? total : pos) / total;
        fill(c, bar_x, bar_y, (int)fw, 6, COL_ACCENT);
    }
}

static void draw_list(RefCanvas *c, const MfClient *mf, const RefUiState *st,
                      const RefLayout *l) {
    const MfView *v = mf_view(mf);
    int64_t count = mf_lib_page_count(mf);
    uint32_t rows = page_size(l);
    int top = REF_STATUS_H + REF_HEADER_H;
    int64_t first = (int64_t)st->page * (int64_t)rows;

    if (count <= 0) {
        int64_t tracks = mf_lib_track_count(mf);
        char buf[128];
        snprintf(buf, sizeof(buf), "Library loading... %lld track(s)",
                 (long long)tracks);
        text_draw(c, 16, top + 32, buf, 1, COL_DIM, c->w - 32);
        return;
    }

    for (uint32_t i = 0; i < rows; i++) {
        int64_t idx = first + (int64_t)i;
        int y = top + (int)i * l->row_h;
        uint32_t bg = (i & 1u) ? COL_ROW_ALT : COL_BG;
        if (v && v->playback.song >= 0 && idx == (int64_t)v->playback.song)
            bg = COL_ROW_CUR;
        fill(c, 0, y, c->w, l->row_h, bg);
        fill(c, 0, y + l->row_h - 1, c->w, 1, COL_TRACK);
        MfTrackInfo t;
        if (!mf_lib_track_at(mf, (int)idx, &t)) break;
        char num[32];
        snprintf(num, sizeof(num), "%lld", (long long)(idx + 1));
        text_draw(c, 10, y + 8, num, 1, COL_DIM, 48);
        text_draw(c, 52, y + 6, t.title[0] ? t.title : t.path, 1, COL_TEXT,
                  c->w - 64);
        char sub[MF_MAX_ARTIST + MF_MAX_ALBUM + 8];
        snprintf(sub, sizeof(sub), "%s%s%s", t.artist,
                 t.album[0] ? " - " : "", t.album);
        text_draw(c, 52, y + 26, sub, 1, COL_DIM, c->w - 64);
        if (v && v->playback.song >= 0 && idx == (int64_t)v->playback.song)
            fill(c, 0, y, 4, l->row_h, COL_ACCENT);
    }
}

static void draw_footer(RefCanvas *c, const MfClient *mf, const RefUiState *st,
                        const RefLayout *l) {
    int y = l->h - REF_FOOTER_H;
    fill(c, 0, y, c->w, REF_FOOTER_H, COL_BAR);
    fill(c, 0, y, c->w, 1, COL_TRACK);

    uint32_t pages = page_count(mf, l);
    if (st->page > 0) fill(c, 8, y + 12, 96, 32, COL_BAR_HI);
    if ((uint32_t)st->page + 1 < pages) fill(c, c->w - 104, y + 12, 96, 32,
                                             COL_BAR_HI);
    text_draw(c, 24, y + 20, "<", 1,
              st->page > 0 ? COL_TEXT : COL_DIM, 16);
    text_draw(c, 40, y + 20, "PREV", 1, st->page > 0 ? COL_TEXT : COL_DIM, 64);
    text_draw(c, c->w - 72, y + 20, "NEXT", 1,
              (uint32_t)st->page + 1 < pages ? COL_TEXT : COL_DIM, 48);
    text_draw(c, c->w - 24, y + 20, ">", 1,
              (uint32_t)st->page + 1 < pages ? COL_TEXT : COL_DIM, 8);

    char buf[96];
    snprintf(buf, sizeof(buf), "PAGE %d/%u  %lld track(s)", st->page + 1,
             pages, (long long)mf_lib_page_count(mf));
    int w = text_width(buf, 1);
    text_draw(c, (c->w - w) / 2, y + 12, buf, 1, COL_DIM, w);
    text_draw(c, (c->w - text_width("tap a track to play", 1)) / 2, y + 32,
              "tap a track to play", 1, COL_TRACK, c->w);
}

void ref_ui_draw(RefUiState *st, const MfClient *mf, const RefLayout *l,
                 uint32_t *fb, uint32_t now_ms) {
    if (!st || !mf || !l || !fb) return;
    RefCanvas c = { fb, l->w, l->h };
    uint32_t pages = page_count(mf, l);
    if (st->page >= (int)pages) st->page = (int)pages - 1;
    if (st->page < 0) st->page = 0;

    fill(&c, 0, 0, l->w, l->h, COL_BG);
    draw_status(&c, mf);
    draw_header(&c, mf, l);
    draw_list(&c, mf, st, l);
    draw_footer(&c, mf, st, l);

    if (st->toast[0] && st->toast_until_ms != 0 &&
        (int32_t)(st->toast_until_ms - now_ms) >= 0) {
        int y = l->h - REF_FOOTER_H - 64;
        fill(&c, 16, y, l->w - 32, 40, COL_BAR_HI);
        text_draw(&c, 28, y + 12, st->toast, 1, COL_TEXT, l->w - 56);
    }
}

RefUiAction ref_ui_tap(RefUiState *st, const MfClient *mf, const RefLayout *l,
                       int x, int y, int *index_arg) {
    if (index_arg) *index_arg = -1;
    if (!st || !mf || !l) return REF_ACT_NONE;
    if (y >= REF_STATUS_H && y < REF_STATUS_H + REF_HEADER_H)
        return REF_ACT_TOGGLE;

    int top = REF_STATUS_H + REF_HEADER_H;
    int footer = l->h - REF_FOOTER_H;
    if (y >= top && y < footer) {
        int row = (y - top) / l->row_h;
        int64_t idx = (int64_t)st->page * (int64_t)l->rows + row;
        if (idx < mf_lib_page_count(mf)) {
            MfTrackInfo t;
            if (mf_lib_track_at(mf, (int)idx, &t)) {
                if (index_arg) *index_arg = (int)idx;
                return REF_ACT_PLAY_ROW;
            }
        }
        return REF_ACT_NONE;
    }
    if (y >= footer) {
        uint32_t pages = page_count(mf, l);
        if (x < l->w / 3) {
            if (st->page > 0) st->page--;
            return REF_ACT_PREV_PAGE;
        }
        if (x > l->w * 2 / 3) {
            if ((uint32_t)st->page + 1 < pages) st->page++;
            return REF_ACT_NEXT_PAGE;
        }
    }
    return REF_ACT_NONE;
}
