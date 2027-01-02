/* page_cover.c - see page_cover.h. */
#include "frontends/lvgl/page/cover.h"
#include "frontends/lvgl/ui/ui_art.h"
#include "frontends/lvgl/ui/assets/note_icon.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#include <stdlib.h>
#include <string.h>

struct CoverArt {
    lv_obj_t *frame;
    lv_obj_t *ph;       /* grey note tile shown when there is no artwork */
    lv_obj_t *img;
    int size;           /* design px */
    uint8_t *data;      /* decoded ARGB8888 pixels, owned */
    unsigned version;   /* bumped on image/placeholder changes */
    lv_image_dsc_t dsc;
    /* The same picture averaged down to UI_COVER_COMPACT.  Scaling the large
     * one to a third or less skips pixels and looks grainy. */
    uint8_t *small;
    lv_image_dsc_t small_dsc;
};

/* Average `c->dsc` into `c->small`; keeps the large picture on failure. */
static void make_small(CoverArt *c) {
    const int side = UI_COVER_COMPACT * ui_scale();
    const int w = c->dsc.header.w, h = c->dsc.header.h;
    const int longer = w > h ? w : h;
    if (longer <= side || c->dsc.header.cf != LV_COLOR_FORMAT_ARGB8888) return;
    const int dw = w * side / longer, dh = h * side / longer;
    if (dw < 1 || dh < 1) return;
    uint8_t *out = malloc((size_t)dw * (size_t)dh * 4);
    if (!out) return;
    const int stride = c->dsc.header.stride ? (int)c->dsc.header.stride : w * 4;
    for (int y = 0; y < dh; y++) {
        const int y0 = y * h / dh, y1 = (y + 1) * h / dh;
        for (int x = 0; x < dw; x++) {
            const int x0 = x * w / dw, x1 = (x + 1) * w / dw;
            unsigned sum[4] = {0};
            for (int sy = y0; sy < y1; sy++) {
                const uint8_t *p = c->data + (size_t)sy * (size_t)stride + x0 * 4;
                for (int sx = x0; sx < x1; sx++, p += 4)
                    for (int k = 0; k < 4; k++) sum[k] += p[k];
            }
            const unsigned n = (unsigned)((y1 - y0) * (x1 - x0));
            uint8_t *d = out + ((size_t)y * (size_t)dw + (size_t)x) * 4;
            for (int k = 0; k < 4; k++) d[k] = (uint8_t)((sum[k] + n / 2) / n);
        }
    }
    c->small = out;
    c->small_dsc = c->dsc;
    c->small_dsc.header.w = (uint32_t)dw;
    c->small_dsc.header.h = (uint32_t)dh;
    c->small_dsc.header.stride = (uint32_t)(dw * 4);
    c->small_dsc.data = out;
    c->small_dsc.data_size = (uint32_t)(dw * dh * 4);
}

static void free_images(CoverArt *c) {
    if (c->data) ui_art_free(c->data);
    free(c->small);
    c->data = c->small = NULL;
    memset(&c->dsc, 0, sizeof(c->dsc));
    memset(&c->small_dsc, 0, sizeof(c->small_dsc));
}

void cover_art_layout(CoverArt *c, int size) {
    if (!c) return;
    c->size = size;
    lv_obj_set_size(c->frame, size, size);
    if (c->img) {
        const lv_image_dsc_t *src = c->small && size <= UI_COVER_COMPACT
                                        ? &c->small_dsc : &c->dsc;
        lv_obj_set_size(c->img, size, size);
        if (c->data && lv_image_get_src(c->img) != src)
            lv_image_set_src(c->img, src);
    }
    if (c->ph) {
        /* Same note-to-tile ratio as the playlist rows (40 px note in an
         * 84 px row).  Two pre-rasterised A8 assets cover the two sizes we
         * actually draw — 80 px for the compact tile and 213 px for the
         * large one — so neither is an upscale of the other. */
        int want = size > 0 ? size * 40 / 84 : 80;
        const lv_image_dsc_t *src = want <= 120 ? &note_icon_80 : &note_icon_213;
        if (lv_image_get_src(c->ph) != src) lv_image_set_src(c->ph, src);
        lv_obj_set_size(c->ph, want, want);
        lv_obj_center(c->ph);
    }
}

CoverArt *cover_art_create(lv_obj_t *parent, int x, int y, int size) {
    if (!parent) return NULL;
    CoverArt *c = calloc(1, sizeof(*c));
    if (!c) return NULL;

    lv_obj_t *cover = ui_obj_new(parent, x, y, size, size);
    lv_obj_set_style_bg_color(cover, C_ART_BG, 0);
    lv_obj_set_style_bg_opa(cover, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(cover, UI_RADIUS_M, 0);
    lv_obj_set_style_clip_corner(cover, true, 0);
    c->frame = cover;

    /* No built-in artwork: the empty state is the same dark art tile + note icon
     * used by the playlist rows, so the player and the lists share one
     * placeholder instead of a second hand-drawn cover motif. */
    c->ph = lv_image_create(cover);
    lv_image_set_src(c->ph, &note_icon_213);
    lv_obj_set_style_image_recolor(c->ph, C_ART_INK, 0);
    
    lv_obj_set_style_image_recolor_opa(c->ph, LV_OPA_COVER, 0);
    lv_image_set_inner_align(c->ph, LV_IMAGE_ALIGN_CONTAIN);
    lv_obj_set_pos(c->ph, 0, 0);
    lv_obj_set_size(c->ph, size, size);
    lv_obj_center(c->ph);

    c->img = lv_image_create(cover);
    lv_obj_set_pos(c->img, 0, 0);
    lv_obj_set_size(c->img, size, size);
    lv_image_set_inner_align(c->img, LV_IMAGE_ALIGN_COVER);
    ui_set_hidden(c->img, 1);

    cover_art_layout(c, size);
    return c;
}

void cover_art_clear(CoverArt *c) {
    if (!c || !c->img) return;
    c->version++;
    lv_image_set_src(c->img, NULL);
    ui_set_hidden(c->img, 1);
    ui_set_hidden(c->ph, 0);
    free_images(c);
}

void cover_art_set_image(CoverArt *c, uint8_t *data, const lv_image_dsc_t *dsc) {
    if (!c || !c->img || !data) return;
    c->version++;
    lv_image_set_src(c->img, NULL);
    free_images(c);
    c->data = data;
    c->dsc = *dsc;
    make_small(c);
    cover_art_layout(c, c->size);
    ui_set_hidden(c->img, 0);
    ui_set_hidden(c->ph, 1);
}

void cover_art_set_long_press_cb(CoverArt *c, lv_event_cb_t cb, void *user) {
    if (!c || !c->frame || !cb) return;
    lv_obj_set_clickable(c->frame, true);
    lv_obj_add_event_cb(c->frame, cb, LV_EVENT_LONG_PRESSED, user);
}

lv_obj_t *cover_art_obj(const CoverArt *c) { return c ? c->frame : NULL; }

const lv_image_dsc_t *cover_art_dsc(const CoverArt *c) {
    return (c && c->data) ? &c->dsc : NULL;
}

const lv_image_dsc_t *cover_art_small_dsc(const CoverArt *c) {
    return (c && c->small) ? &c->small_dsc : cover_art_dsc(c);
}

unsigned cover_art_version(const CoverArt *c) { return c ? c->version : 0; }

lv_draw_buf_t *cover_art_snapshot(CoverArt *c, int size)
{
    if (!c || !c->frame || size <= 0) return NULL;
    const int old = c->size;
    cover_art_layout(c, size);
    lv_obj_update_layout(c->frame);
    lv_draw_buf_t *buf = lv_snapshot_take(c->frame, LV_COLOR_FORMAT_ARGB8888);
    cover_art_layout(c, old);
    lv_obj_update_layout(c->frame);
    return buf;
}

void cover_art_destroy(CoverArt *c) {
    if (!c) return;
    /* The widgets are children of the player layer, which ui.c deletes. */
    free_images(c);
    free(c);
}
