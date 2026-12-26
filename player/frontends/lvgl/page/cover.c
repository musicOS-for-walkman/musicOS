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
    uint8_t *data;      /* decoded ARGB8888 pixels, owned */
    unsigned version;   /* bumped on image/placeholder changes */
    lv_image_dsc_t dsc;
};

void cover_art_layout(CoverArt *c, int size) {
    if (!c) return;
    lv_obj_set_size(c->frame, size, size);
    if (c->img) lv_obj_set_size(c->img, size, size);
    if (c->ph) {
        /* Same note-to-tile ratio as the playlist rows (40 px note in an
         * 84 px row).  Two pre-rasterised A8 assets cover the two sizes we
         * actually draw — 80 px for the compact tile and 224 px for the
         * 448 px pop-out — so neither is an upscale of the other. */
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
    lv_obj_set_style_radius(cover, 2, 0);
    lv_obj_set_style_clip_corner(cover, true, 0);
    c->frame = cover;

    /* No built-in artwork: the empty state is the same dark art tile + note icon
     * used by the playlist rows, so the player and the lists share one
     * placeholder instead of a second hand-drawn cover motif. */
    c->ph = lv_image_create(cover);
    lv_image_set_src(c->ph, &note_icon_213);
    lv_obj_set_style_image_recolor(c->ph, C_ART_INK, 0);
    
    lv_obj_set_style_image_recolor_opa(c->ph, LV_OPA_COVER, 0);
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
    if (c->data) {
        ui_art_free(c->data);
        c->data = NULL;
    }
    memset(&c->dsc, 0, sizeof(c->dsc));
}

void cover_art_set_image(CoverArt *c, uint8_t *data, const lv_image_dsc_t *dsc) {
    if (!c || !c->img || !data) return;
    c->version++;
    if (c->data) ui_art_free(c->data);
    c->data = data;
    c->dsc = *dsc;
    lv_image_set_src(c->img, &c->dsc);
    ui_set_hidden(c->img, 0);
    ui_set_hidden(c->ph, 1);
}

void cover_art_set_long_press_cb(CoverArt *c, lv_event_cb_t cb, void *user) {
    if (!c || !c->frame || !cb) return;
    lv_obj_set_clickable(c->frame, true);
    lv_obj_add_event_cb(c->frame, cb, LV_EVENT_LONG_PRESSED, user);
}

lv_obj_t *cover_art_obj(const CoverArt *c) { return c ? c->frame : NULL; }

unsigned cover_art_version(const CoverArt *c) { return c ? c->version : 0; }

lv_draw_buf_t *cover_art_snapshot(CoverArt *c, int size)
{
    if (!c || !c->frame || size <= 0) return NULL;
    /* lv_obj_get_width() returns physical pixels; cover_art_layout() takes
     * design units.  Without ui_un() each snapshot doubled the frame again
     * (2x -> 4x) (2026-11-26 review P1-06). */
    int old = (int)ui_un(lv_obj_get_width(c->frame));
    if (old <= 0) old = 168;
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
    if (c->data) {
        ui_art_free(c->data);
        c->data = NULL;
    }
    free(c);
}
