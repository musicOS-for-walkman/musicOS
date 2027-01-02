/* page/lockscreen.c - see page/lockscreen.h. */
#include "frontends/lvgl/page/lockscreen.h"
#include "frontends/lvgl/ui/assets/note_icon.h"
#include "frontends/lvgl/ui/ui_scale.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_unlock.h"
#include "frontends/lvgl/ui/ui_widgets.h"
#include "shared/i18n.h"
#include "shared/log.h"
#include "shared/region_config.h"
#include "frontends/lvgl/ui/ui_motion.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* The lower part holds the slider; the two parts leave in opposite ways. */
#define LOCK_BOT_H       110
#define LOCK_SPLIT_Y     (UI_CONTENT_H - LOCK_BOT_H)
#define LOCK_SLIDER_Y    16
/* The taller panel puts half of its extra space above the clock. */
#define LOCK_CLOCK_Y     (8 + UI_PANEL_EXTRA / 2)
#define LOCK_CLOCK_H     84
#define LOCK_COVER_SZ    UI_COVER_EXPANDED
#define LOCK_COVER_Y     (LOCK_CLOCK_Y + LOCK_CLOCK_H + 12)
#define LOCK_TITLE_Y     (LOCK_COVER_Y + LOCK_COVER_SZ + 14)

struct LockScreen {
    const UiFonts *fonts;
    LockScreenHooks hooks;

    lv_obj_t *overlay;
    lv_obj_t *top_pane;
    lv_obj_t *bot_pane;
    lv_obj_t *time_label;
    lv_obj_t *ampm_label;      /* only with the 12-hour clock */
    lv_obj_t *date_label;
    lv_obj_t *cover_frame;
    lv_obj_t *cover_ph;
    lv_obj_t *cover_img;

    lv_obj_t *title_label;
    lv_obj_t *credit_label;
    UiUnlock *slider;

    lv_draw_buf_t *top_snap;
    lv_draw_buf_t *bot_snap;
    lv_obj_t *top_img;
    lv_obj_t *bot_img;
    int unlocking;

    char time_text[24];
    char date_text[64];
    int visible;
};

static const UiStrId k_wday_ids[7] = {
    STR_WDAY_SUN, STR_WDAY_MON, STR_WDAY_TUE, STR_WDAY_WED,
    STR_WDAY_THU, STR_WDAY_FRI, STR_WDAY_SAT
};

static const UiStrId k_mon_ids[12] = {
    STR_MON_01, STR_MON_02, STR_MON_03, STR_MON_04,
    STR_MON_05, STR_MON_06, STR_MON_07, STR_MON_08,
    STR_MON_09, STR_MON_10, STR_MON_11, STR_MON_12
};

static void unlock_anim_exec_cb(void *var, int32_t v) {
    LockScreen *ls = (LockScreen *)var;
    int top_y = -(LOCK_SPLIT_Y * (int)v) / 1000;
    int bot_y = LOCK_SPLIT_Y + (LOCK_BOT_H * (int)v) / 1000;
    if (ls->top_img) lv_obj_set_y(ls->top_img, top_y);
    else if (ls->top_pane) lv_obj_set_y(ls->top_pane, top_y);
    if (ls->bot_img) lv_obj_set_y(ls->bot_img, bot_y);
    else if (ls->bot_pane) lv_obj_set_y(ls->bot_pane, bot_y);
}

static void cleanup_unlock_anim(LockScreen *ls) {
    lv_anim_delete(ls, unlock_anim_exec_cb);
    if (ls->top_img) {
        lv_obj_delete(ls->top_img);
        ls->top_img = NULL;
    }
    if (ls->bot_img) {
        lv_obj_delete(ls->bot_img);
        ls->bot_img = NULL;
    }
    if (ls->top_snap) {
        lv_draw_buf_destroy(ls->top_snap);
        ls->top_snap = NULL;
    }
    if (ls->bot_snap) {
        lv_draw_buf_destroy(ls->bot_snap);
        ls->bot_snap = NULL;
    }
    if (ls->top_pane) {
        lv_obj_set_y(ls->top_pane, 0);
        ui_set_hidden(ls->top_pane, 0);
    }
    if (ls->bot_pane) {
        lv_obj_set_y(ls->bot_pane, LOCK_SPLIT_Y);
        ui_set_hidden(ls->bot_pane, 0);
    }
    ls->unlocking = 0;
}

static void unlock_anim_done_cb(lv_anim_t *a) {
    LockScreen *ls = (LockScreen *)lv_anim_get_user_data(a);
    if (!ls) return;
    cleanup_unlock_anim(ls);
    ls->visible = 0;
    ui_set_hidden(ls->overlay, 1);
    lv_obj_t *parent = lv_obj_get_parent(ls->overlay);
    if (parent) lv_obj_invalidate(parent);
    LOG_I("ui", "lockscreen unlock done\n");
    if (ls->hooks.on_unlock) ls->hooks.on_unlock(ls->hooks.ctx);
}

static void start_unlock_anim(LockScreen *ls) {
    if (!ls || ls->unlocking) return;
    if (ls->hooks.on_unlock_start) ls->hooks.on_unlock_start(ls->hooks.ctx);

    lv_obj_update_layout(ls->top_pane);
    lv_obj_update_layout(ls->bot_pane);
    ls->top_snap = lv_snapshot_take(ls->top_pane, LV_COLOR_FORMAT_RGB565);
    ls->bot_snap = lv_snapshot_take(ls->bot_pane, LV_COLOR_FORMAT_RGB565);
    if (ls->top_snap && ls->bot_snap) {
        ls->top_img = lv_image_create(ls->overlay);
        lv_image_set_src(ls->top_img, ls->top_snap);
        lv_obj_set_pos(ls->top_img, 0, 0);
        lv_obj_set_clickable(ls->top_img, false);

        ls->bot_img = lv_image_create(ls->overlay);
        lv_image_set_src(ls->bot_img, ls->bot_snap);
        lv_obj_set_pos(ls->bot_img, 0, LOCK_SPLIT_Y);
        lv_obj_set_clickable(ls->bot_img, false);

        ui_set_hidden(ls->top_pane, 1);
        ui_set_hidden(ls->bot_pane, 1);
    } else {
        if (ls->top_snap) {
            lv_draw_buf_destroy(ls->top_snap);
            ls->top_snap = NULL;
        }
        if (ls->bot_snap) {
            lv_draw_buf_destroy(ls->bot_snap);
            ls->bot_snap = NULL;
        }
    }

    ls->unlocking = 1;
    lv_obj_t *parent = lv_obj_get_parent(ls->overlay);
    if (parent) lv_obj_invalidate(parent);

    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, ls);
    lv_anim_set_user_data(&a, ls);
    lv_anim_set_values(&a, 0, 1000);
    lv_anim_set_duration(&a, UI_T_SLOW);
    lv_anim_set_path_cb(&a, UI_EASE_OUT);
    lv_anim_set_exec_cb(&a, unlock_anim_exec_cb);
    lv_anim_set_completed_cb(&a, unlock_anim_done_cb);
    lv_anim_start(&a);
    LOG_I("ui", "lockscreen unlock anim\n");
}

static void slider_done_cb(void *ctx) {
    LockScreen *ls = (LockScreen *)ctx;
    if (ls->visible) start_unlock_anim(ls);
}

static void refresh_clock(LockScreen *ls) {
    char tbuf[24];
    char dbuf[64];
    const char *ampm = "";
    const char *pinned = getenv("MUSICOS_CLOCK_OVERRIDE");
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);

    if (pinned && strlen(pinned) == 5) {
        snprintf(tbuf, sizeof(tbuf), "%s", pinned);
    } else if (region_config_clock_24h()) {
        snprintf(tbuf, sizeof(tbuf), "%02d:%02d", tm.tm_hour, tm.tm_min);
    } else {
        int h12 = tm.tm_hour % 12;
        if (h12 == 0) h12 = 12;
        snprintf(tbuf, sizeof(tbuf), "%d:%02d", h12, tm.tm_min);
        ampm = tm.tm_hour >= 12 ? "PM" : "AM";
    }

    int mon = tm.tm_mon;
    if (mon < 0 || mon > 11) mon = 0;
    int wday = tm.tm_wday;
    if (wday < 0 || wday > 6) wday = 0;
    snprintf(dbuf, sizeof(dbuf), TR(STR_LOCK_DATE_FMT),
             TR(k_mon_ids[mon]), tm.tm_mday, TR(k_wday_ids[wday]));

    if (strcmp(tbuf, ls->time_text) != 0) {
        snprintf(ls->time_text, sizeof(ls->time_text), "%s", tbuf);
        lv_label_set_text(ls->time_label, tbuf);
    }
    ui_label_set_if_changed(ls->ampm_label, ampm);
    if (strcmp(dbuf, ls->date_text) != 0) {
        snprintf(ls->date_text, sizeof(ls->date_text), "%s", dbuf);
        lv_label_set_text(ls->date_label, dbuf);
    }
}

LockScreen *lockscreen_create(lv_obj_t *parent, const UiFonts *fonts,
                              const LockScreenHooks *hooks) {
    if (!parent || !fonts) return NULL;
    LockScreen *ls = calloc(1, sizeof(*ls));
    if (!ls) return NULL;
    ls->fonts = fonts;
    if (hooks) ls->hooks = *hooks;

    lv_obj_t *ov = ui_obj_new(parent, 0, 0, UI_SCREEN_W, UI_CONTENT_H);
    lv_obj_set_style_bg_opa(ov, LV_OPA_TRANSP, 0);
    lv_obj_set_clickable(ov, true);
    ui_mark_interactive(ov);
    ls->overlay = ov;

    ls->top_pane = ui_obj_new(ov, 0, 0, UI_SCREEN_W, LOCK_SPLIT_Y);
    lv_obj_set_style_bg_color(ls->top_pane, C_BG, 0);
    lv_obj_set_style_bg_opa(ls->top_pane, LV_OPA_COVER, 0);
    lv_obj_set_clickable(ls->top_pane, false);

    ls->bot_pane = ui_obj_new(ov, 0, LOCK_SPLIT_Y, UI_SCREEN_W, LOCK_BOT_H);
    lv_obj_set_style_bg_color(ls->bot_pane, C_BG, 0);
    lv_obj_set_style_bg_opa(ls->bot_pane, LV_OPA_COVER, 0);
    lv_obj_set_clickable(ls->bot_pane, false);

    /* Clock and date stand on one line above the cover.  The large face keeps
     * its digits above a 13 px base line. */
    lv_obj_t *clock = ui_obj_new(ls->top_pane, UI_MARGIN - 3, LOCK_CLOCK_Y,
                                 UI_SCREEN_W - 2 * UI_MARGIN, LOCK_CLOCK_H);
    lv_obj_set_flex_flow(clock, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(clock, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END,
                          LV_FLEX_ALIGN_END);
    lv_obj_set_style_pad_column(clock, 10, 0);
    ls->time_label = ui_label_new(clock, "--:--", fonts->letter, C_STRONG, 0, 0);
    lv_obj_set_style_text_letter_space(ls->time_label, -3, 0);
    ls->ampm_label = ui_label_new(clock, "", fonts->text_md, C_MUTED, 0, 0);
    lv_obj_set_style_pad_bottom(ls->ampm_label, 7, 0);

    ls->date_label = ui_label_new(ls->top_pane, "", fonts->text_base, C_MUTED, 0, 0);
    lv_obj_align(ls->date_label, LV_ALIGN_TOP_RIGHT, -UI_MARGIN,
                 LOCK_CLOCK_Y + LOCK_CLOCK_H - 7 - 29);

    ls->cover_frame = ui_obj_new(ls->top_pane, UI_MARGIN, LOCK_COVER_Y,
                                 LOCK_COVER_SZ, LOCK_COVER_SZ);
    lv_obj_set_style_bg_color(ls->cover_frame, C_ART_BG, 0);
    lv_obj_set_style_bg_opa(ls->cover_frame, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(ls->cover_frame, UI_RADIUS_M, 0);
    lv_obj_set_style_clip_corner(ls->cover_frame, true, 0);

    ls->cover_ph = lv_image_create(ls->cover_frame);
    lv_image_set_src(ls->cover_ph, &note_icon_213);
    lv_obj_set_style_image_recolor(ls->cover_ph, C_ART_INK, 0);
    lv_obj_set_style_image_recolor_opa(ls->cover_ph, LV_OPA_COVER, 0);
    int note_sz = LOCK_COVER_SZ * 40 / 84;
    lv_obj_set_size(ls->cover_ph, note_sz, note_sz);
    lv_image_set_inner_align(ls->cover_ph, LV_IMAGE_ALIGN_CONTAIN);
    lv_obj_center(ls->cover_ph);

    ls->cover_img = lv_image_create(ls->cover_frame);
    lv_obj_set_pos(ls->cover_img, 0, 0);
    lv_obj_set_size(ls->cover_img, LOCK_COVER_SZ, LOCK_COVER_SZ);
    lv_image_set_inner_align(ls->cover_img, LV_IMAGE_ALIGN_COVER);
    ui_set_hidden(ls->cover_img, 1);

    ls->title_label = ui_label_new(ls->top_pane, "", fonts->text_xl, C_STRONG,
                                   UI_MARGIN, LOCK_TITLE_Y);
    ui_label_dot(ls->title_label, LOCK_COVER_SZ, 46, LV_TEXT_ALIGN_LEFT);
    ls->credit_label = ui_label_new(ls->top_pane, "", fonts->text_base, C_MUTED,
                                    UI_MARGIN, LOCK_TITLE_Y + 46);
    ui_label_dot(ls->credit_label, LOCK_COVER_SZ, 29, LV_TEXT_ALIGN_LEFT);

    ls->slider = ui_unlock_new(ls->bot_pane, LOCK_SLIDER_Y, fonts,
                               TR(STR_LOCK_SLIDE_UNLOCK), slider_done_cb, ls);
    ui_set_hidden(ov, 1);
    return ls;
}

void lockscreen_show(LockScreen *ls) {
    if (!ls) return;
    cleanup_unlock_anim(ls);
    ui_unlock_reset(ls->slider, 0);
    refresh_clock(ls);
    ls->visible = 1;
    ui_set_hidden(ls->overlay, 0);
    lv_obj_move_foreground(ls->overlay);
    LOG_I("ui", "lockscreen show\n");
}

void lockscreen_hide(LockScreen *ls) {
    if (!ls || !ls->visible) return;
    cleanup_unlock_anim(ls);
    ui_unlock_reset(ls->slider, 0);
    ls->visible = 0;
    ui_set_hidden(ls->overlay, 1);
    LOG_I("ui", "lockscreen hide\n");
}

void lockscreen_raise(LockScreen *ls) {
    if (ls && ls->visible) lv_obj_move_foreground(ls->overlay);
}

int lockscreen_is_open(const LockScreen *ls) {
    return ls && ls->visible;
}

void lockscreen_tick(LockScreen *ls) {
    if (!ls || !ls->visible) return;
    refresh_clock(ls);
}

void lockscreen_set_track(LockScreen *ls, const char *title,
                          const char *credit) {
    if (!ls) return;
    lv_label_set_text(ls->title_label, title ? title : "");
    lv_label_set_text(ls->credit_label, credit ? credit : "");
}

void lockscreen_set_cover_dsc(LockScreen *ls, const lv_image_dsc_t *dsc) {
    if (!ls || !ls->cover_img) return;
    if (!dsc) {
        lv_image_set_src(ls->cover_img, NULL);
        ui_set_hidden(ls->cover_img, 1);
        ui_set_hidden(ls->cover_ph, 0);
        return;
    }
    lv_image_set_src(ls->cover_img, dsc);
    ui_set_hidden(ls->cover_img, 0);
    ui_set_hidden(ls->cover_ph, 1);
}

void lockscreen_destroy(LockScreen *ls) {
    if (!ls) return;
    cleanup_unlock_anim(ls);
    if (ls->cover_img) lv_image_set_src(ls->cover_img, NULL);
    if (ls->overlay) lv_obj_delete(ls->overlay);
    free(ls);
}
