/* page/volume.c - the volume page (ADR-0091 D7).
 *
 * The status-bar volume button opens it below the status bar: the volume as a
 * large number and a vertical scale, and the digital output level.  While a
 * mix session is active it also shows the two source faders (D4: -inf..0 dB,
 * default x0.5); the overload mark shows up when something clips.
 *
 * Focus model: the hardware volume keys move the focused fader, the bright
 * one of the three; closing the page makes the keys mean "master" again.
 */
#include "frontends/lvgl/page/volume.h"
#include "frontends/lvgl/ui/ui_volume_types.h"
#include "shared/i18n.h"
#include "shared/log.h"
#include "frontends/lvgl/ui/ui_controls.h"
#include "frontends/lvgl/ui/ui_level.h"
#include "frontends/lvgl/ui/ui_motion.h"
#include "frontends/lvgl/ui/ui_rows.h"
#include "frontends/lvgl/ui/ui_shell.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Source-fader sliders use the volume_fader.h deci-dB coordinate. */
#define FADER_DB_MIN VOLUME_FADER_MIN
#define FADER_DB_MAX VOLUME_FADER_MAX

#define VOLUME_MAX 120
#define TICK_MS    16
/* The new value is on its way to the player and back; until then the page
 * keeps showing what the finger chose. */
#define ECHO_TICKS 20
#define PEAK_TICKS ((int)(UI_M_HOLD_S * 1000) / TICK_MS)
#define LAMP_TICKS 75      /* 1.2 s */

/* From the bottom up: the loudness row, the buttons or the source rows. */
#define LOUD_Y     UI_FROM_BOTTOM(UI_ROW_L)
#define BUTTONS_Y  (LOUD_Y - 12 - UI_BUTTON_H)
#define SOURCES_Y  (LOUD_Y - 2 * UI_SLIDER_ROW_H)
#define BUTTON_W   ((UI_SCREEN_W - 2 * UI_MARGIN - UI_GAP) / 2)
#define BODY_Y     (UI_HEADER_H + 4)
#define SCALE_X    (UI_SCREEN_W - UI_MARGIN - 120)
#define SCALE_H    (BUTTONS_Y - 24 - BODY_Y)
#define SCALE_MIX_H (SOURCES_Y - 16 - BODY_Y)
#define NUMBER_Y   (BODY_Y + 16)
#define OF_Y       (NUMBER_Y + 160)
#define LEVEL_Y    (OF_Y + 90)
#define LEVEL_MIX_Y (OF_Y + 44)

struct VolumePop {
    lv_obj_t *root;
    lv_obj_t *number;
    lv_obj_t *level;          /* name, meter and peak; moves up in mix mode */
    lv_obj_t *meter;
    lv_obj_t *peak;
    lv_obj_t *lamp;
    UiVolumeScale *scale;
    lv_obj_t *buttons[2];     /* down, up; no room for them in mix mode */
    UiRow src[2];
    lv_obj_t *src_slider[2];
    UiRow loud;
    lv_obj_t *loud_switch;
    int focus;                /* 0 master, 1 local, 2 external */
    int mix;                  /* the layout that is set; -1: none yet */
    int echo;                 /* ticks left, see ECHO_TICKS */
    int loud_echo;
    int lamp_hold;            /* overload lamp hold-down, timer ticks */
    int peak_hold;
    float meter_level;        /* smoothed level, 0..100 */
    float peak_level;
    int last_peak;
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
    ui_vscale_set_dim(v->scale, v->focus != 0);
    lv_obj_set_style_text_color(v->number, v->focus == 0 ? C_STRONG : C_DIM, 0);
    for (int s = 0; s < 2; s++) {
        const int on = v->focus == s + 1;
        lv_obj_set_style_bg_color(v->src_slider[s], on ? C_STRONG : C_MUTED,
                                  LV_PART_KNOB);
        lv_obj_set_style_text_color(v->src[s].title, on ? C_STRONG : C_MUTED, 0);
        lv_obj_set_style_text_color(v->src[s].value, on ? C_STRONG : C_MUTED, 0);
    }
}

static const char *sign_of(double db) { return db < 0 ? "−" : "+"; }

static void show_number(VolumePop *v) {
    char buf[8];
    snprintf(buf, sizeof(buf), "%d", ui_vscale_value(v->scale));
    ui_label_set_if_changed(v->number, buf);
}

static void refresh_master(VolumePop *v) {
    if (v->hooks.get) {
        const int value = v->hooks.get(v->hooks.ctx);
        if (value == ui_vscale_value(v->scale)) v->echo = 0;
        if (!v->echo) ui_vscale_set(v->scale, value);
    }
    show_number(v);

    if (v->hooks.loudness_on) {
        const int on = v->hooks.loudness_on(v->hooks.ctx) != 0;
        const int shown = lv_obj_has_state(v->loud_switch, LV_STATE_CHECKED);
        if (on == shown) v->loud_echo = 0;
        else if (!v->loud_echo)
            lv_obj_set_state(v->loud_switch, LV_STATE_CHECKED, on != 0);
    }
    /* What it does to this track (D7: not silent). */
    const int db100 = v->hooks.trim_db_x100 ? v->hooks.trim_db_x100(v->hooks.ctx) : 0;
    if (db100 == 0) {
        ui_label_set_if_changed(v->loud.sub, TR(STR_PAGE_VOL_LOUD_SUB));
    } else {
        char t[48];
        snprintf(t, sizeof(t), TR(STR_PAGE_VOL_LOUD_NOW_FMT), sign_of(db100),
                 abs(db100) / 100.0);
        ui_label_set_if_changed(v->loud.sub, t);
    }
}

/* The source rows take the place of the buttons and some of the scale. */
static void set_layout(VolumePop *v, int mix) {
    if (v->mix == mix) return;
    v->mix = mix;
    for (int i = 0; i < 2; i++) {
        ui_set_hidden(v->src[i].row, !mix);
        ui_set_hidden(v->buttons[i], mix);
    }
    ui_vscale_set_height(v->scale, mix ? SCALE_MIX_H : SCALE_H);
    lv_obj_set_y(v->level, mix ? LEVEL_MIX_Y : LEVEL_Y);
    if (!mix && v->focus) {
        v->focus = 0;
        refresh_focus(v);
    }
}

static void refresh_sources(VolumePop *v) {
    const int mix = v->hooks.mix_active && v->hooks.fader_get &&
                    v->hooks.mix_active(v->hooks.ctx);
    set_layout(v, mix);
    if (!mix) return;
    for (int s = 0; s < 2; s++) {
        const int dragged = lv_slider_is_dragged(v->src_slider[s]);
        const int q = dragged
                          ? pos_to_q20((int)lv_slider_get_value(v->src_slider[s]))
                          : v->hooks.fader_get(v->hooks.ctx, s);
        if (!dragged && lv_slider_get_value(v->src_slider[s]) != q20_to_pos(q))
            lv_slider_set_value(v->src_slider[s], q20_to_pos(q), LV_ANIM_OFF);
        int (*trim)(void *) = s == 0 ? v->hooks.trim_db_x100
                                     : v->hooks.ext_trim_db_x100;
        const int db100 = trim ? trim(v->hooks.ctx) : 0;
        char level[16], t[32], buf[64];
        fader_text(level, sizeof(level), q);
        snprintf(t, sizeof(t),
                 TR(s == 0 ? STR_PAGE_VOL_SRC_LOUD_FMT : STR_PAGE_VOL_SRC_ROUTE_FMT),
                 (double)db100 / 100.0);
        snprintf(buf, sizeof(buf), "%s%s%s", db100 ? t : "", db100 ? " · " : "",
                 level);
        ui_label_set_if_changed(v->src[s].value, buf);
    }
    const char *name = v->hooks.ext_name ? v->hooks.ext_name(v->hooks.ctx) : NULL;
    if (name && name[0]) ui_label_set_if_changed(v->src[1].title, name);
}

static void show_peak(VolumePop *v) {
    const int level = (int)(v->peak_level + 0.5f);
    const int db = level > 0 ? (int)lround(60.0 - level * 0.6) : -1;
    if (db == v->last_peak) return;
    v->last_peak = db;
    if (db < 0) {
        ui_label_set_if_changed(v->peak, TR(STR_PAGE_VOL_SILENT));
        return;
    }
    char buf[32];
    snprintf(buf, sizeof(buf), TR(STR_PAGE_VOL_PEAK_FMT), db ? "−" : "", db);
    ui_label_set_if_changed(v->peak, buf);
}

static void timer_cb(lv_timer_t *t) {
    VolumePop *v = (VolumePop *)lv_timer_get_user_data(t);
    if (!v) return;
    if (v->echo > 0) v->echo--;
    if (v->loud_echo > 0) v->loud_echo--;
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
    ui_meter_set(v->meter, (int)ceilf(v->meter_level * UI_METER_CELLS / 100.0f));
    /* The number waits at a peak, then falls with the meter. */
    if (v->meter_level >= v->peak_level) {
        v->peak_level = v->meter_level;
        v->peak_hold = PEAK_TICKS;
    } else if (v->peak_hold > 0) {
        v->peak_hold--;
    } else {
        v->peak_level -= 1.2f;
        if (v->peak_level < v->meter_level) v->peak_level = v->meter_level;
    }
    show_peak(v);

    if (v->hooks.clip_take && v->hooks.clip_take(v->hooks.ctx))
        v->lamp_hold = LAMP_TICKS;
    else if (v->lamp_hold > 0) v->lamp_hold--;
    ui_set_hidden(v->lamp, v->lamp_hold == 0);
}

/* ---- widget construction -------------------------------------------- */

static void close_cb(lv_event_t *e) {
    VolumePop *v = (VolumePop *)lv_event_get_user_data(e);
    volume_pop_close(v);
}

static void focus_on(VolumePop *v, int focus) {
    if (v->focus == focus) return;
    v->focus = focus;
    refresh_focus(v);
}

/* A touch on a fader or its row moves the focus, even without a change. */
static void src_focus_cb(lv_event_t *e) {
    VolumePop *v = (VolumePop *)lv_event_get_user_data(e);
    lv_obj_t *o = lv_event_get_current_target(e);
    focus_on(v, o == v->src[1].row || o == v->src_slider[1] ? 2 : 1);
}

static void master_focus_cb(lv_event_t *e) {
    focus_on((VolumePop *)lv_event_get_user_data(e), 0);
}

static void set_master(VolumePop *v) {
    focus_on(v, 0);
    v->echo = ECHO_TICKS;
    if (v->hooks.set) v->hooks.set(v->hooks.ctx, ui_vscale_value(v->scale));
    show_number(v);
}

static void master_cb(lv_event_t *e) {
    set_master((VolumePop *)lv_event_get_user_data(e));
}

static void button_cb(lv_event_t *e) {
    VolumePop *v = (VolumePop *)lv_event_get_user_data(e);
    /* Always one step: the keys have the size that is set for them, and
     * holding a button must not get loud in a moment. */
    const int dir = lv_event_get_current_target(e) == v->buttons[1] ? 1 : -1;
    ui_vscale_set(v->scale, ui_vscale_value(v->scale) + dir);
    set_master(v);
}

static void src_cb(lv_event_t *e) {
    VolumePop *v = (VolumePop *)lv_event_get_user_data(e);
    if (!v->hooks.fader_set) return;
    lv_obj_t *s = lv_event_get_current_target(e);
    const int src = s == v->src_slider[1] ? 1 : 0;
    focus_on(v, src + 1);
    v->hooks.fader_set(v->hooks.ctx, src, pos_to_q20((int)lv_slider_get_value(s)));
    refresh_sources(v);
}

static void loud_cb(lv_event_t *e) {
    VolumePop *v = (VolumePop *)lv_event_get_user_data(e);
    if (!v->hooks.toggle_loudness) return;
    v->loud_echo = ECHO_TICKS;
    v->hooks.toggle_loudness(v->hooks.ctx);
}

static void build_level(VolumePop *v, const UiFonts *fonts) {
    v->level = ui_obj_new(v->root, UI_MARGIN, LEVEL_Y, UI_METER_W, 118);
    ui_label_new(v->level, TR(STR_PAGE_VOL_LEVEL), fonts->text_base, C_TEXT, 0, 0);
    v->meter = ui_meter_new(v->level, 0, 42);
    v->peak = ui_label_new(v->level, "", fonts->text_sm, C_MUTED, 0, 82);
    v->lamp = ui_label_new(v->level, TR(STR_PAGE_VOL_CLIP), fonts->text_sm,
                           C_WARN, 0, 0);
    lv_obj_align(v->lamp, LV_ALIGN_TOP_RIGHT, 0, 82);
    ui_set_hidden(v->lamp, 1);
}

static void build_sources(VolumePop *v, const UiFonts *fonts) {
    const char *names[2] = { TR(STR_PAGE_VOL_LOCAL), TR(STR_PAGE_VOL_EXT) };
    for (int s = 0; s < 2; s++) {
        v->src[s] = ui_slider_row(v->root, SOURCES_Y + s * UI_SLIDER_ROW_H, fonts,
                                  names[s], "", 0, FADER_DB_MIN, FADER_DB_MAX,
                                  q20_to_pos(AUDIO_GAIN_UNITY_Q20 / 2),
                                  &v->src_slider[s]);
        lv_obj_add_flag(v->src[s].row, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(v->src[s].row, src_focus_cb, LV_EVENT_CLICKED, v);
        lv_obj_add_event_cb(v->src_slider[s], src_focus_cb, LV_EVENT_PRESSED, v);
        lv_obj_add_event_cb(v->src_slider[s], src_cb, LV_EVENT_VALUE_CHANGED, v);
    }
}

VolumePop *volume_pop_create(lv_obj_t *parent, const UiFonts *fonts,
                             const VolumeHooks *hooks) {
    if (!parent || !fonts) return NULL;
    VolumePop *v = calloc(1, sizeof(*v));
    if (!v) return NULL;
    v->fonts = fonts;
    v->mix = -1;
    if (hooks) v->hooks = *hooks;

    /* Takes every touch beside the controls, so a miss does nothing. */
    lv_obj_t *root = ui_obj_new(parent, 0, UI_STATUS_H, UI_SCREEN_W, UI_CONTENT_H);
    lv_obj_set_style_bg_color(root, C_BG, 0);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    lv_obj_add_flag(root, LV_OBJ_FLAG_CLICKABLE);
    ui_set_hidden(root, 1);
    v->root = root;

    UiHeader header;
    ui_header(&header, root, &(UiShellParams){ .title = TR(STR_PAGE_VOL_TITLE),
                                               .fonts = fonts, .back_cb = close_cb,
                                               .user = v });

    /* The digits get their face when the page first opens. */
    v->number = ui_label_new(root, "", fonts->text_xl, C_STRONG, UI_MARGIN - 6,
                             NUMBER_Y);
    lv_obj_set_style_text_letter_space(v->number, -8, 0);
    char of[24];
    snprintf(of, sizeof(of), TR(STR_PAGE_VOL_OF_FMT), VOLUME_MAX);
    ui_label_new(root, of, fonts->text_md, C_MUTED, UI_MARGIN, OF_Y);
    build_level(v, fonts);

    v->scale = ui_vscale_new(root, SCALE_X, BODY_Y, SCALE_H, VOLUME_MAX, fonts,
                             master_cb, v);
    lv_obj_add_event_cb(ui_vscale_obj(v->scale), master_focus_cb,
                        LV_EVENT_PRESSED, v);

    for (int i = 0; i < 2; i++) {
        v->buttons[i] = ui_button(root, UI_MARGIN + i * (BUTTON_W + UI_GAP),
                                  BUTTONS_Y, BUTTON_W, UI_BUTTON_H,
                                  i ? LV_SYMBOL_PLUS : LV_SYMBOL_MINUS,
                                  ui_icon(32), UI_BTN_TONAL, button_cb, v);
        lv_obj_add_event_cb(v->buttons[i], button_cb,
                            LV_EVENT_LONG_PRESSED_REPEAT, v);
    }
    build_sources(v, fonts);

    v->loud = ui_row(root, LOUD_Y, fonts,
                     &(UiRowParams){ .title = TR(STR_SET_SND_LOUDNESS),
                                     .sub = TR(STR_PAGE_VOL_LOUD_SUB) });
    v->loud_switch = ui_row_switch(&v->loud, 0, loud_cb, v);

    v->timer = lv_timer_create(timer_cb, TICK_MS, v);
    lv_timer_pause(v->timer);
    set_layout(v, 0);
    refresh_focus(v);
    return v;
}

void volume_pop_set_value(VolumePop *v, int value) {
    (void)value;
    if (volume_pop_is_open(v)) refresh_master(v);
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
    lv_obj_set_style_text_font(v->number, ui_font_number(1), 0);
    ui_set_hidden(v->root, 0);
    lv_obj_move_foreground(v->root);
    v->focus = 0;
    v->echo = v->loud_echo = 0;
    v->meter_level = v->peak_level = 0.0f;
    v->last_peak = -2;
    v->lamp_hold = 0;
    ui_meter_set(v->meter, 0);
    show_peak(v);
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
