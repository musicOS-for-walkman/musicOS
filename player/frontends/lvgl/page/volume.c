/* page_volume.c - the fullscreen volume popup (ADR-0091 D7).
 *
 * Replaces the old 242x52 popover: the status-bar volume button now opens a
 * full-screen popup with a digital output level meter and the master fader;
 * while a mix session is active it additionally shows the two source faders
 * (D4: -inf..0 dB, default x0.5) and the overload lamp.  The popup shows
 * state only (values, chips, lamp) - interaction hints live in the docs.
 *
 * Focus model: the focused fader row is highlighted and the hardware volume
 * keys adjust it; closing the popup makes the keys mean "master" again.
 */
#include "frontends/lvgl/page/volume.h"
#include "frontends/lvgl/ui/ui_volume_types.h"
#include "shared/i18n.h"
#include "shared/log.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Source-fader sliders use the volume_fader.h deci-dB coordinate. */
#define FADER_DB_MIN VOLUME_FADER_MIN
#define FADER_DB_MAX VOLUME_FADER_MAX

struct VolumePop {
    lv_obj_t *root;
    lv_obj_t *title;
    lv_obj_t *close_btn;
    lv_obj_t *meter_card;
    lv_obj_t *meter_name;
    lv_obj_t *meter_db;
    lv_obj_t *lamp;
    lv_obj_t *bar;
    lv_obj_t *master_row;
    lv_obj_t *master_chip;
    lv_obj_t *master_slider;
    lv_obj_t *master_val;
    lv_obj_t *src_row[2];
    lv_obj_t *src_chip[2];
    lv_obj_t *src_slider[2];
    lv_obj_t *src_val[2];
    int focus;                /* 0 master, 1 local, 2 external */
    int lamp_hold;            /* overload lamp hold-down, timer ticks */
    float meter_level;        /* smoothed VU level (0..100) for 60 fps display */
    int last_bar;
    int last_lamp_on;
    lv_timer_t *timer;
    const UiFonts *fonts;
    VolumeHooks hooks;
};

/* ---- fader mapping: slider pos (deci-dB) <-> Q20 (volume_fader.h) ------ */

static int q20_to_pos(int q20) {
    return volume_fader_q20_to_pos(q20);
}

static int pos_to_q20(int pos) {
    return volume_fader_pos_to_q20(pos);
}

static void fader_text(char *buf, size_t cap, int q20) {
    if (q20 <= 1) {
        snprintf(buf, cap, "%s", TR(STR_PAGE_VOL_MUTE));
        return;
    }
    double db = 20.0 * log10((double)q20 / (double)AUDIO_GAIN_UNITY_Q20);
    snprintf(buf, cap, "%.1f dB", db);
}

/* ---- focus + feedback ---------------------------------------------- */

static void refresh_focus(VolumePop *v) {
    lv_obj_t *rows[3] = { v->master_row, v->src_row[0], v->src_row[1] };
    for (int i = 0; i < 3; i++) {
        if (!rows[i]) continue;
        lv_obj_set_style_border_color(rows[i],
            i == v->focus ? C_ACCENT : C_LINE, 0);
        lv_obj_set_style_border_width(rows[i], i == v->focus ? 2 : 1, 0);
    }
    lv_obj_set_style_bg_color(v->master_slider, v->focus == 0 ? C_ACCENT : C_TEXT,
                              LV_PART_KNOB);
    for (int s = 0; s < 2; s++) {
        if (!v->src_slider[s]) continue;
        lv_obj_set_style_bg_color(v->src_slider[s],
            v->focus == s + 1 ? C_ACCENT : C_TEXT, LV_PART_KNOB);
    }
}

static void refresh_master(VolumePop *v) {
    if (!v->hooks.get || !v->master_slider) return;
    int value = v->hooks.get(v->hooks.ctx);
    if (!lv_slider_is_dragged(v->master_slider) &&
        lv_slider_get_value(v->master_slider) != value)
        lv_slider_set_value(v->master_slider, value, LV_ANIM_OFF);
    char buf[8];
    snprintf(buf, sizeof(buf), "%d",
             lv_slider_is_dragged(v->master_slider)
                 ? (int)lv_slider_get_value(v->master_slider) : value);
    if (v->master_val) ui_label_set_if_changed(v->master_val, buf);
    /* The chip makes the loudness trim visible (D7: not silent). */
    if (v->master_chip) {
        int db100 = v->hooks.trim_db_x100 ? v->hooks.trim_db_x100(v->hooks.ctx) : 0;
        if (db100 == 0) {
            ui_label_set_if_changed(v->master_chip, TR(STR_PAGE_VOL_LOUD_OFF));
        } else {
            char t[24];
            snprintf(t, sizeof(t), TR(STR_PAGE_VOL_LOUD_FMT), (double)db100 / 100.0);
            ui_label_set_if_changed(v->master_chip, t);
        }
    }
}

static void refresh_sources(VolumePop *v) {
    if (!v->hooks.fader_get) return;
    int mix = v->hooks.mix_active ? v->hooks.mix_active(v->hooks.ctx) : 0;
    for (int s = 0; s < 2; s++) {
        if (!v->src_row[s]) continue;
        ui_set_hidden(v->src_row[s], !mix);
        if (!mix) continue;
        int dragged = v->src_slider[s] && lv_slider_is_dragged(v->src_slider[s]);
        int q = dragged
                    ? pos_to_q20((int)lv_slider_get_value(v->src_slider[s]))
                    : v->hooks.fader_get(v->hooks.ctx, s);
        if (!dragged && lv_slider_get_value(v->src_slider[s]) != q20_to_pos(q))
            lv_slider_set_value(v->src_slider[s], q20_to_pos(q), LV_ANIM_OFF);
        char buf[16];
        fader_text(buf, sizeof(buf), q);
        ui_label_set_if_changed(v->src_val[s], buf);
        if (v->src_chip[s]) {
            int db100 = 0;
            if (s == 0)
                db100 = v->hooks.trim_db_x100 ? v->hooks.trim_db_x100(v->hooks.ctx) : 0;
            else
                db100 = v->hooks.ext_trim_db_x100
                            ? v->hooks.ext_trim_db_x100(v->hooks.ctx) : 0;
            char t[24];
            snprintf(t, sizeof(t),
                     TR(s == 0 ? STR_PAGE_VOL_SRC_LOUD_FMT : STR_PAGE_VOL_SRC_ROUTE_FMT),
                     (double)db100 / 100.0);
            ui_label_set_if_changed(v->src_chip[s], db100 == 0 ? "—" : t);
        }
    }
    if (v->hooks.ext_name) {
        const char *name = v->hooks.ext_name(v->hooks.ctx);
        if (name && name[0] && v->src_row[1]) {
            /* Row identity lives in the row's first label child. */
            lv_obj_t *lab = lv_obj_get_child(v->src_row[1], 0);
            if (lab) ui_label_set_if_changed(lab, name);
        }
    }
}

static void timer_cb(lv_timer_t *t) {
    VolumePop *v = (VolumePop *)lv_timer_get_user_data(t);
    if (!v) return;
    refresh_master(v);
    refresh_sources(v);
    /* Meter: 60 Hz with fast-attack / smooth-decay VU ballistics (~45 dB/s). */
    int raw = 0;
    if (v->hooks.get_level) raw = v->hooks.get_level(v->hooks.ctx);
    if (raw < 0) raw = 0;
    if (raw > 100) raw = 100;
    if ((float)raw >= v->meter_level) {
        v->meter_level = (float)raw;
    } else {
        v->meter_level -= 1.2f;
        if (v->meter_level < (float)raw) v->meter_level = (float)raw;
        if (v->meter_level < 0.5f) v->meter_level = 0.0f;
    }
    int level = (int)(v->meter_level + 0.5f);
    if (level != v->last_bar) {
        v->last_bar = level;
        if (v->bar) lv_bar_set_value(v->bar, level, LV_ANIM_OFF);
        if (v->meter_db) {
            char buf[16];
            if (level <= 0) snprintf(buf, sizeof(buf), "−∞");
            else snprintf(buf, sizeof(buf), "%.1f",
                          (double)level / 100.0 * 60.0 - 60.0);
            ui_label_set_if_changed(v->meter_db, buf);
        }
    }
    if (v->lamp) {
        int clip = v->hooks.clip_take ? v->hooks.clip_take(v->hooks.ctx) : 0;
        if (clip) v->lamp_hold = 75;   /* ~1.2 s at 60 Hz */
        if (v->lamp_hold > 0) v->lamp_hold--;
        int lamp_on = v->lamp_hold > 0 ? 1 : 0;
        if (lamp_on != v->last_lamp_on) {
            v->last_lamp_on = lamp_on;
            lv_obj_set_style_bg_color(v->lamp, lamp_on ? C_WARN : C_ELEV, 0);
            lv_obj_set_style_text_color(v->lamp, lamp_on ? C_BG : C_DIM, 0);
        }
    }
}

/* ---- widget construction -------------------------------------------- */

static lv_obj_t *row_new(VolumePop *v, lv_obj_t *parent, const char *name) {
    lv_obj_t *row = ui_obj_new(parent, 0, 0, 432, 118);
    lv_obj_set_style_bg_color(row, C_ELEV, 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(row, 1, 0);
    lv_obj_set_style_border_color(row, C_LINE, 0);
    lv_obj_set_style_radius(row, 8, 0);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *lab = ui_label_new_overflow(row, name, v->fonts->text_md,
                                          C_TEXT, 20, 24);
    lv_obj_set_pos(lab, 20, 14);
    return row;
}

static lv_obj_t *slider_new(VolumePop *v, lv_obj_t *row, int min, int max) {
    lv_obj_t *s = lv_slider_create(row);
    lv_obj_set_pos(s, 20, 62);
    lv_obj_set_size(s, 320, 10);
    lv_slider_set_range(s, min, max);
    lv_obj_set_style_bg_color(s, C_TRACK, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(s, 3, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s, C_ACCENT, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s, C_TEXT, LV_PART_KNOB);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_set_style_pad_all(s, 6, LV_PART_KNOB);
    return s;
}

static void close_cb(lv_event_t *e) {
    VolumePop *v = (VolumePop *)lv_event_get_user_data(e);
    volume_pop_close(v);
}

static void row_click_cb(lv_event_t *e) {
    VolumePop *v = (VolumePop *)lv_event_get_user_data(e);
    lv_obj_t *row = lv_event_get_target(e);
    if (row == v->master_row) v->focus = 0;
    else if (row == v->src_row[0]) v->focus = 1;
    else if (row == v->src_row[1]) v->focus = 2;
    refresh_focus(v);
}

static void slider_press_cb(lv_event_t *e) {
    /* Review round 2 P2: touching a slider without moving it must still
     * move the focus. */
    VolumePop *v = (VolumePop *)lv_event_get_user_data(e);
    lv_obj_t *s = lv_event_get_target(e);
    if (!v) return;
    if (s == v->master_slider) v->focus = 0;
    else if (s == v->src_slider[0]) v->focus = 1;
    else if (s == v->src_slider[1]) v->focus = 2;
    refresh_focus(v);
}

static void master_cb(lv_event_t *e) {
    VolumePop *v = (VolumePop *)lv_event_get_user_data(e);
    if (!v || !v->hooks.set) return;
    v->focus = 0;                 /* dragging master focuses it (review P2) */
    v->hooks.set(v->hooks.ctx, (int)lv_slider_get_value(v->master_slider));
    refresh_focus(v);
    refresh_master(v);
}

static void src_cb(lv_event_t *e) {
    VolumePop *v = (VolumePop *)lv_event_get_user_data(e);
    if (!v || !v->hooks.fader_set) return;
    lv_obj_t *s = lv_event_get_target(e);
    int src = (s == v->src_slider[1]) ? 1 : 0;
    v->focus = src + 1;
    v->hooks.fader_set(v->hooks.ctx, src, pos_to_q20((int)lv_slider_get_value(s)));
    refresh_focus(v);
    refresh_sources(v);
}

static void chip_cb(lv_event_t *e) {
    VolumePop *v = (VolumePop *)lv_event_get_user_data(e);
    if (v && v->hooks.toggle_loudness) {
        v->hooks.toggle_loudness(v->hooks.ctx);
        refresh_master(v);
        refresh_sources(v);
    }
}

VolumePop *volume_pop_create(lv_obj_t *parent, const UiFonts *fonts,
                             const VolumeHooks *hooks) {
    if (!parent || !fonts) return NULL;
    VolumePop *v = calloc(1, sizeof(*v));
    if (!v) return NULL;
    v->fonts = fonts;
    if (hooks) v->hooks = *hooks;

    lv_obj_t *root = ui_obj_new(parent, 0, 0, UI_SCREEN_W, UI_SCREEN_H);
    lv_obj_set_style_bg_color(root, C_BG, 0);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    lv_obj_add_flag(root, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(root, close_cb, LV_EVENT_CLICKED, v);
    ui_set_hidden(root, 1);
    v->root = root;

    v->title = ui_label_new_overflow(root, TR(STR_PAGE_VOL_TITLE), fonts->text_lg, C_TEXT_STRONG,
                                     24, 28);
    lv_obj_set_pos(v->title, 24, 26);

    v->close_btn = lv_btn_create(root);
    lv_obj_set_size(v->close_btn, 44, 44);
    lv_obj_align(v->close_btn, LV_ALIGN_TOP_RIGHT, -20, 22);
    lv_obj_set_style_bg_color(v->close_btn, C_ELEV, 0);
    lv_obj_set_style_bg_opa(v->close_btn, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(v->close_btn, 22, 0);
    /* Render the close glyph from an icon face: the text fonts are the user's
     * OTF chain and carry no FontAwesome range, so LV_SYMBOL_CLOSE came out as
     * a blank box (2026-11-24 review). */
    lv_obj_t *x = lv_label_create(v->close_btn);
    lv_label_set_text(x, LV_SYMBOL_CLOSE);
    lv_obj_set_style_text_font(x, ui_icon(24), 0);
    lv_obj_set_style_text_color(x, C_MUTED, 0);
    lv_obj_center(x);
    lv_obj_add_event_cb(v->close_btn, close_cb, LV_EVENT_CLICKED, v);

    /* Output meter card */
    lv_obj_t *card = ui_obj_new(root, 0, 0, 432, 118);
    lv_obj_set_pos(card, 24, 84);
    lv_obj_set_style_bg_color(card, C_ELEV, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, C_LINE, 0);
    lv_obj_set_style_radius(card, 8, 0);
    v->meter_card = card;
    v->meter_name = ui_label_new_overflow(card, TR(STR_PAGE_VOL_LEVEL), fonts->text_md,
                                          C_TEXT, 17, 20);
    lv_obj_set_pos(v->meter_name, 20, 14);
    v->meter_db = ui_label_new_overflow(card, "−∞", fonts->text_lg, C_TEXT_STRONG,
                                        24, 28);
    lv_obj_set_pos(v->meter_db, 250, 10);
    lv_obj_t *unit = ui_label_new_overflow(card, "dBFS", fonts->text_xs,
                                           C_DIM, 13, 16);
    lv_obj_set_pos(unit, 330, 20);
    v->lamp = ui_label_new_overflow(card, TR(STR_PAGE_VOL_CLIP), fonts->text_xs, C_DIM,
                                    13, 16);
    lv_obj_set_pos(v->lamp, 372, 12);
    lv_obj_set_style_bg_color(v->lamp, C_ELEV, 0);
    lv_obj_set_style_bg_opa(v->lamp, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(v->lamp, 8, 0);
    lv_obj_set_style_pad_ver(v->lamp, 3, 0);
    lv_obj_set_style_radius(v->lamp, 10, 0);
    v->bar = lv_bar_create(card);
    lv_obj_set_pos(v->bar, 20, 66);
    lv_obj_set_size(v->bar, 392, 14);
    lv_bar_set_range(v->bar, 0, 100);
    lv_obj_set_style_bg_color(v->bar, C_TRACK, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(v->bar, C_TRACK, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(v->bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(v->bar, C_ACCENT, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(v->bar, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(v->bar, 4, 0);

    /* Master row */
    lv_obj_t *mrow = row_new(v, root, "master");
    lv_obj_set_pos(mrow, 24, 214);
    v->master_row = mrow;
    lv_obj_t *chip = ui_label_new_overflow(mrow, TR(STR_PAGE_VOL_LOUD_OFF), fonts->text_xs,
                                           C_DIM, 13, 16);
    lv_obj_set_pos(chip, 110, 18);
    lv_obj_add_flag(chip, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(chip, C_BG, 0);
    lv_obj_set_style_bg_opa(chip, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(chip, 10, 0);
    lv_obj_set_style_pad_ver(chip, 3, 0);
    lv_obj_set_style_radius(chip, 10, 0);
    lv_obj_set_style_border_width(chip, 1, 0);
    lv_obj_set_style_border_color(chip, C_LINE, 0);
    lv_obj_add_event_cb(chip, chip_cb, LV_EVENT_CLICKED, v);
    v->master_chip = chip;
    v->master_slider = slider_new(v, mrow, 0, 120);
    lv_obj_add_event_cb(v->master_slider, master_cb, LV_EVENT_VALUE_CHANGED, v);
    lv_obj_add_event_cb(v->master_slider, slider_press_cb, LV_EVENT_PRESSED, v);
    v->master_val = ui_label_new_overflow(mrow, "60", fonts->text_md,
                                         C_TEXT_STRONG, 18, 22);
    lv_obj_set_pos(v->master_val, 372, 12);
    lv_obj_add_event_cb(mrow, row_click_cb, LV_EVENT_CLICKED, v);

    /* Source rows (mix mode only) */
    const char *names[2] = { TR(STR_PAGE_VOL_LOCAL), TR(STR_PAGE_VOL_EXT) };
    for (int s = 0; s < 2; s++) {
        lv_obj_t *row = row_new(v, root, names[s]);
        lv_obj_set_pos(row, 24, 344 + (lv_coord_t)s * 130);
        v->src_row[s] = row;
        lv_obj_t *chip2 = ui_label_new_overflow(row, "—", fonts->text_xs,
                                                C_DIM, 13, 16);
        lv_obj_set_pos(chip2, 90, 18);
        v->src_chip[s] = chip2;
        v->src_slider[s] = slider_new(v, row, FADER_DB_MIN, FADER_DB_MAX);
        lv_slider_set_value(v->src_slider[s], q20_to_pos(AUDIO_GAIN_UNITY_Q20 / 2),
                            LV_ANIM_OFF);
        lv_obj_add_event_cb(v->src_slider[s], src_cb, LV_EVENT_VALUE_CHANGED, v);
        lv_obj_add_event_cb(v->src_slider[s], slider_press_cb, LV_EVENT_PRESSED, v);
        v->src_val[s] = ui_label_new_overflow(row, "", fonts->text_md,
                                              C_TEXT_STRONG, 18, 22);
        lv_obj_set_pos(v->src_val[s], 342, 12);
        lv_obj_add_event_cb(row, row_click_cb, LV_EVENT_CLICKED, v);
        ui_set_hidden(row, 1);
    }

    v->last_bar = -1;
    v->last_lamp_on = -1;
    v->timer = lv_timer_create(timer_cb, 16, v);
    lv_timer_pause(v->timer);
    refresh_focus(v);
    return v;
}

void volume_pop_set_value(VolumePop *v, int value) {
    if (!v) return;
    if (v->master_slider && lv_slider_get_value(v->master_slider) != value)
        lv_slider_set_value(v->master_slider, value, LV_ANIM_OFF);
    if (v->master_val) {
        char buf[8];
        snprintf(buf, sizeof(buf), "%d", value);
        lv_label_set_text(v->master_val, buf);
    }
}

void volume_pop_sync_sources(VolumePop *v) {
    if (!v || !volume_pop_is_open(v)) return;
    refresh_sources(v);
}

int volume_pop_key(VolumePop *v, int dir) {
    if (!v || !volume_pop_is_open(v) || dir == 0) return 0;
    /* Focus model (D7): the volume keys drive the focused fader. */
    if (v->focus == 0) {
        if (v->hooks.adjust) v->hooks.adjust(v->hooks.ctx, dir);
        refresh_master(v);
    } else if (v->hooks.fader_get && v->hooks.fader_set) {
        int s = v->focus - 1;
        int pos = q20_to_pos(v->hooks.fader_get(v->hooks.ctx, s)) + dir * 10;
        if (pos > FADER_DB_MAX) pos = FADER_DB_MAX;
        if (pos < FADER_DB_MIN) pos = FADER_DB_MIN;
        v->hooks.fader_set(v->hooks.ctx, s, pos_to_q20(pos));
        refresh_sources(v);
    }
    return 1;
}

void volume_pop_open(VolumePop *v) {
    if (!v) return;
    LOG_I("volume", "popup open\n");
    ui_set_hidden(v->root, 0);
    lv_obj_move_foreground(v->root);
    v->focus = 0;
    v->meter_level = 0.0f;
    v->last_bar = -1;
    v->last_lamp_on = -1;
    refresh_focus(v);
    refresh_master(v);
    refresh_sources(v);
    if (v->timer) lv_timer_resume(v->timer);
}

void volume_pop_toggle(VolumePop *v) {
    if (!v) return;
    if (lv_obj_has_flag(v->root, LV_OBJ_FLAG_HIDDEN)) volume_pop_open(v);
    else volume_pop_close(v);
}

void volume_pop_close(VolumePop *v) {
    if (!v) return;
    LOG_I("volume", "popup close\n");
    ui_set_hidden(v->root, 1);
    if (v->timer) lv_timer_pause(v->timer);
}

lv_obj_t *volume_pop_obj(const VolumePop *v) { return v ? v->root : NULL; }

int volume_pop_is_open(const VolumePop *v) {
    if (!v || !v->root) return 0;
    return !lv_obj_has_flag(v->root, LV_OBJ_FLAG_HIDDEN);
}

void volume_pop_destroy(VolumePop *v) {
    if (!v) return;
    if (v->timer) lv_timer_del(v->timer);
    free(v);
}
