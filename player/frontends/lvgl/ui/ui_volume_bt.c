/* ui_volume_bt.c - the shell side of volume, AVRCP, the jack and BT routing.
 *
 * ADR-0098 Phase 1 moved every decision in this file's old form to
 * core/route.c (what the DAC/peer does, when to pause on unplug, how the
 * receiver-mode volume is shared).  What remains here is the screen: the
 * volume popup's hooks, the level meter (which has to know whether the USB DAC
 * or the BT receiver page is open), the Bluetooth enable prompt and the thin
 * entry points the app poll calls.
 */
#define _GNU_SOURCE
#include "frontends/lvgl/ui/ui.h"
#include "frontends/lvgl/app/app_runtime.h"
#include "frontends/lvgl/ui/ui_view.h"
#include "frontends/lvgl/ui/ui_audio.h"
#include "frontends/lvgl/ui/ui_internal.h"
#include "frontends/lvgl/ui/ui_module.h"

#include "musicos_frontend/mf_client.h"
#include "musicos_frontend/mf_commands.h"
#include "shared/i18n.h"
#include "shared/log.h"
#include "frontends/lvgl/settings/settings.h"
#include "frontends/lvgl/btsink/btsink.h"
#include "frontends/lvgl/usbdac/usbdac.h"
#include "frontends/lvgl/ui/gpu_home.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"
#include "frontends/lvgl/page/volume.h"
#include "frontends/lvgl/page/statusbar.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

/* Volume hooks for page_volume.c. The number lives in the core: the
 * status-bar readout, the media keys and the phone's AVRCP all drive the same
 * value. */
int volume_get_cb(void *ctx) {
    const MfView *v = ui_view((PlayerUI *)ctx);
    return v ? v->volume.value : 0;
}

void volume_set_cb(void *ctx, int value) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (!ui) return;
    if (ui->mf) {
        MfOpId op = 0;
        (void)mf_cmd_set_volume(ui->mf, value, &op);
    }
}

/* ADR-0091 D7: the rest of the popup's hooks - key step for the focused
 * master fader, source faders, the loudness trim chip, the meter points and
 * the external source name. */
void volume_adjust_cb(void *ctx, int dir) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (!ui) return;
    if (ui->mf) {
        MfOpId op = 0;
        (void)mf_cmd_step_volume(ui->mf, dir, &op);
    }
}

int volume_fader_get_cb(void *ctx, int source) {
    const MfView *v = ui_view((PlayerUI *)ctx);
    if (!v) return 0;
    return source == 1 ? v->route.mix_external : v->route.mix_local;
}

void volume_fader_set_cb(void *ctx, int source, int gain_q20) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (!ui) return;
    if (ui->mf) {
        MfOpId op = 0;
        (void)mf_cmd_route_set_mix(ui->mf, source, gain_q20, &op);
    }
}

int volume_mix_active_cb(void *ctx) {
    const MfView *v = ui_view((PlayerUI *)ctx);
    return v && v->route.mix_active ? 1 : 0;
}

int volume_trim_cb(void *ctx) {
    (void)ctx;
    return ui_audio_track_trim_db_x100();
}

void volume_toggle_loudness_cb(void *ctx) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (!ui) return;
    const MfView *v = ui_view(ui);
    int on = v ? !v->volume.loudness : 1;
    if (ui->mf) {
        MfOpId op = 0;
        (void)mf_cmd_set_loudness(ui->mf, on != 0, &op);
        return;
    }
    /* Review P2: go through the runtime policy (recomputes source gains),
     * not the raw settings write. */
    (void)ui_audio_set_loudness_enabled(on);
}

static int peak_s16_to_level(int peak, double extra_db) {
    if (peak <= 0) return 0;
    double db = 20.0 * log10((double)peak / 32768.0) + extra_db;
    if (db < -60.0) return 0;
    if (db > 0.0) db = 0.0;
    return (int)((db + 60.0) / 60.0 * 100.0);
}

int volume_level_cb(void *ctx) {
    PlayerUI *ui = (PlayerUI *)ctx;
    const MfView *rv = ui_view(ui);
    int mix_on = rv && rv->route.mix_active;
    int ext_on = rv && rv->route.external;
    if (mix_on) {
        /* Mix mode: daemon publishes post-sum mix output at 100 Hz into the
         * SHM tap (plus clip_seq for the overload lamp). */
        int peak = 0;
        int rc = ui_audio_tap_meter(&peak);
        return rc > 0 ? peak_s16_to_level(peak, 0.0) : 0;
    }
    if (ext_on) {
        /* Exclusive external stream: prefer the 50 Hz SHM scope ring over the
         * 2.4 s RPC round-robin level scalar. */
        int peak = 0;
        int rc = ui_audio_scope_meter(&peak);
        if (rc >= 0) return rc > 0 ? peak_s16_to_level(peak, 0.0) : 0;
        if (ui->usbdac && usbdac_ui_is_open(ui->usbdac)) {
            int level = rv ? rv->usbdac.level : 0;
            double amp = (double)level / 100.0;
            double sdb = 20.0 * log10(amp * amp + 1e-12);
            if (sdb < -60.0) return 0;
            if (sdb > 0.0) sdb = 0.0;
            return (int)((sdb + 60.0) / 60.0 * 100.0);
        }
        if (ui->btsink && btsink_ui_is_open(ui->btsink)) {
            return rv ? rv->btsink.level : 0;
        }
        return 0;
    }
    /* Solo: incremental SHM tap peak (100 Hz writer cadence). */
    int peak = 0;
    int rc = ui_audio_tap_meter(&peak);
    if (rc <= 0 || peak <= 0) return 0;
    double extra = ui_audio_track_trim_in_dac()
                       ? (double)ui_audio_track_trim_db_x100() / 100.0
                       : 0.0;
    return peak_s16_to_level(peak, extra);
}

int volume_ext_trim_cb(void *ctx) {
    PlayerUI *ui = (PlayerUI *)ctx;
    int route =
        (ui->usbdac && usbdac_ui_is_open(ui->usbdac))
            ? UI_LOUDNESS_ROUTE_USBDAC : UI_LOUDNESS_ROUTE_SINK;
    int q = ui_audio_external_trim_q20(route);
    if (q <= 1) return 0;
    return (int)lround(20.0 * log10((double)q /
                                    1048576.0) * 100.0);
}

int volume_clip_cb(void *ctx) {
    (void)ctx;
    return ui_mix_clip_take();
}

const char *volume_ext_name_cb(void *ctx) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (ui->usbdac && usbdac_ui_is_open(ui->usbdac)) return TR(STR_UI_EXT_USBDAC);
    if (ui->btsink && btsink_ui_is_open(ui->btsink)) return TR(STR_UI_EXT_BTSINK);
    return TR(STR_PAGE_VOL_EXT);
}

/* CORE_DIRTY_VOLUME: repaint the popup slider, the status-bar readout and any
 * open source fader from the core's value. */
void ui_volume_refresh(PlayerUI *ui) {
    if (!ui) return;
    const MfView *v = ui_view(ui);
    if (!v) return;
    /* The GPU home scene caches the status-bar strip; without this the
     * LVGL label changes but the cached snapshot keeps the old number. */
    gpu_home_mark_dirty(GPU_HOME_DIRTY_STATUS);
    player_ui_statusbar_dirty();
    volume_pop_set_value(ui->volume_pop, v->volume.value);
    statusbar_set_volume(ui->statusbar, v->volume.value);
    if (ui->volume_pop) volume_pop_sync_sources(ui->volume_pop);
}

/* Status-bar volume cluster tapped: toggle the popover. */
void statusbar_volume_cb(void *ctx) {
    PlayerUI *ui = (PlayerUI *)ctx;
    if (!ui) return;
    /* VolumePop is a full-screen opaque mixer: stop GPU home right away so
     * LVGL paints the meter and sliders directly at 60 fps instead of 10 Hz
     * full-screen overlay_tex snapshots. */
    if (!volume_pop_is_open(ui->volume_pop) && gpu_home_active())
        home_gpu_stop(ui);
    volume_pop_toggle(ui->volume_pop);
}

/* ------------------------------------------------------------------ */
/* Bluetooth enable prompt (pure widgets)                              */
/* ------------------------------------------------------------------ */

void bt_prompt_close(PlayerUI *ui) {
    if (ui->bt_prompt) {
        lv_obj_delete(ui->bt_prompt);
        ui->bt_prompt = NULL;
    }
}

void bt_open_target(PlayerUI *ui, int target) {
    if (target == BT_TARGET_SOURCE) {
        player_ui_open_settings(ui, "bt-pair");
    } else {
        player_ui_open_bt_sink(ui);
    }
}

void bt_prompt_confirm_cb(lv_event_t *e) {
    PlayerUI *ui = (PlayerUI *)lv_event_get_user_data(e);
    if (!ui) return;
    int target = ui->bt_prompt_target;
    bt_prompt_close(ui);
    if (ui->mf) {
        MfOpId op = 0;
        if (mf_cmd_bt_power(ui->mf, true, &op) != MF_OK) {
            ui_show_toast(ui, TR(STR_UI_BT_ENABLE_ERR));
            return;
        }
        bt_open_target(ui, target);
        return;
    }
    ui_show_toast(ui, TR(STR_UI_BT_ENABLE_ERR));
}

void bt_prompt_cancel_cb(lv_event_t *e) {
    PlayerUI *ui = (PlayerUI *)lv_event_get_user_data(e);
    if (ui) bt_prompt_close(ui);
}

void bt_prompt_show(PlayerUI *ui, int target) {
    bt_prompt_close(ui);
    /* Stop the GPU home before adding the modal overlay.  Waiting for the
     * next poll is too late: one more GPU frame can wedge the MTK overlay
     * engine, leaving the prompt invisible and the UI apparently frozen. */
    if (gpu_home_active()) home_gpu_stop(ui);
    ui->bt_prompt_target = target;
    lv_obj_t *ov = ui->bt_prompt = ui_obj_new(ui->content, 0, 0, UI_SCREEN_W, UI_CONTENT_H);
    lv_obj_set_style_bg_color(ov, C_SCRIM, 0);
    lv_obj_set_style_bg_opa(ov, LV_OPA_70, 0);
    lv_obj_add_flag(ov, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *card = ui_obj_new(ov, 40, 248 + UI_PANEL_EXTRA / 2, 400, 238);
    lv_obj_set_style_bg_color(card, C_ELEV, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 18, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, C_LINE, 0);
    lv_obj_set_style_border_opa(card, LV_OPA_COVER, 0);

    ui_label_new(card, TR(STR_UI_BT_OFF_TITLE), ui->fonts.text_lg, C_STRONG, 24, 22);
    lv_obj_t *body = ui_label_new(card,
        TR(target == BT_TARGET_SINK
               ? STR_UI_BT_ENABLE_SINK_Q
               : STR_UI_BT_ENABLE_PAIR_Q),
        ui->fonts.text_base, C_DIM, 24, 70);
    lv_obj_set_width(body, 352);
    lv_label_set_long_mode(body, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_line_space(body, 6, 0);

    ui_button(card, 24, 164, 160, 48, TR(STR_CANCEL), ui->fonts.text_base,
              UI_BTN_OUTLINE, bt_prompt_cancel_cb, ui);
    ui_button(card, 200, 164, 176, 48, TR(STR_UI_BT_ENABLE_BTN), ui->fonts.text_base,
              UI_BTN_ACCENT, bt_prompt_confirm_cb, ui);
}

void bt_open_flow(PlayerUI *ui, int target) {
    const MfView *v = ui_view(ui);
    if (!v || !v->bt.powered) {
        bt_prompt_show(ui, target);
        return;
    }
    bt_open_target(ui, target);
}

/* Status-bar Bluetooth glyph policy: hidden while BT is off, glyph only while
 * the adapter is up but no peer is connected, glyph+dot for a connected or
 * otherwise in-use peer.  Owned by the app's snapshot poll so USB DAC and
 * local playback share one source of truth. */
void player_ui_set_bt_indicator(PlayerUI *ui, int on, int active) {
    if (!ui) return;
    statusbar_set_bt(ui->statusbar, on, active);
    player_ui_statusbar_dirty();
}

void player_ui_set_wifi_indicator(PlayerUI *ui, int on, int connected) {
    if (!ui) return;
    statusbar_set_wifi(ui->statusbar, on, connected);
    player_ui_statusbar_dirty();
}

void player_ui_set_airplay_indicator(PlayerUI *ui, int active) {
    if (!ui) return;
    statusbar_set_airplay(ui->statusbar, active);
    player_ui_statusbar_dirty();
}

/* ------------------------------------------------------------------ */
/* app-facing entry points (forward to core/route.c)                   */
/* ------------------------------------------------------------------ */

/* Output routing and AVRCP volume sync belong to the daemon in the split
 * stack; the in-process builds keep the core implementation. */
void player_ui_set_bt_output(PlayerUI *ui, const char *address, int sample_rate) {
    (void)ui; (void)address; (void)sample_rate;
}

void player_ui_sink_volume_push(PlayerUI *ui) {
    (void)ui;
}

void player_ui_sync_sink_volume(PlayerUI *ui, int level) {
    (void)ui; (void)level;
}

void player_ui_sync_bt_volume(PlayerUI *ui, int level) {
    (void)ui; (void)level;
}

void player_ui_halve_volume(PlayerUI *ui) {
    (void)ui;
}

void player_ui_set_volume(PlayerUI *ui, int value) {
    if (!ui) return;
    if (ui->mf) {
        MfOpId op = 0;
        (void)mf_cmd_set_volume(ui->mf, value, &op);
    }
}

void player_ui_set_headphone(PlayerUI *ui, int state) {
    (void)ui; (void)state;
}
