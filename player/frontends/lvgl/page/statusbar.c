/* page_statusbar.c - see page_statusbar.h. */
#include "frontends/lvgl/page/statusbar.h"
#include "shared/i18n.h"
#include "shared/log.h"
#include "shared/power.h"
#include "shared/region_config.h"

#include "frontends/lvgl/ui/assets/airplay_icon.h"
#include "frontends/lvgl/ui/assets/wifi_icon.h"
#include "frontends/lvgl/ui/ui_theme.h"
#include "frontends/lvgl/ui/ui_widgets.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define SCAN_STEP   14
#define SCAN_WIDTH  120

struct StatusBar {
    lv_obj_t *bar;
    lv_obj_t *state_icon;
    lv_obj_t *state_label;
    /* Last transport line requested by ui.c.  LV_LABEL_LONG_DOT rewrites the
     * label's own text in place (the tail becomes "...") between refreshes, so
     * comparing against lv_label_get_text() never matches and would mark the
     * status part dirty on every pull relayout. */
    char state_icon_text[8];
    char state_label_text[128];
    int secondary;      /* the label shows a title, not "Playing" */

    lv_obj_t *volume_btn;
    lv_obj_t *volume_icon;
    lv_obj_t *volume_label;

    lv_obj_t *clock_label;
    char clock_text[16];    /* last rendered "HH:MM" or "H:MM AM/PM" */
    int clock_visible;
    int lock_mode;
    lv_obj_t *bt_box;
    lv_obj_t *bt_icon;
    lv_obj_t *bt_dot;
    int bt_on;
    int bt_active;

    lv_obj_t *wifi_box;
    lv_obj_t *wifi_bg;
    lv_obj_t *wifi_fg;
    int wifi_on;
    int wifi_connected;
    int wifi_bars;          /* 0 = disconnected, 1 = weak, 2 = strong */

    lv_obj_t *airplay_box;
    lv_obj_t *airplay_icon;
    lv_obj_t *airplay_dot;
    int airplay_active;

    lv_obj_t *battery;
    lv_obj_t *battery_box;  /* hidden while the platform reports no battery */
    lv_obj_t *battery_bolt; /* shown while charging or full on the charger */
    lv_obj_t *battery_fill;
    lv_obj_t *battery_label;
    int battery_pct;        /* -1 unknown */
    int battery_charging;
    int show_battery_pct;

    lv_obj_t *scan_track;
    lv_obj_t *scan_bar;
    lv_timer_t *scan_timer;
    int scan_x;
    int scanning;

    char aux_text[64];
    int aux_active;

    const UiFonts *fonts;
    StatusBarHooks hooks;
};

/* ------------------------------------------------------------------ */
/* left cluster                                                        */
/* ------------------------------------------------------------------ */

/* "Playing" / "Paused" only repeats the icon beside it, so it goes when there
 * is no room for the whole word; a title or a mode's status shortens. */
static void fit_state_label(StatusBar *b) {
    int word = !b->aux_active && !b->secondary;
    int cut = word && ui_text_width(b->state_label, b->state_label_text) >
                          ui_un((int)lv_obj_get_width(b->state_label));
    lv_opa_t opa = cut ? LV_OPA_TRANSP : LV_OPA_COVER;
    if (lv_obj_get_style_text_opa(b->state_label, LV_PART_MAIN) != opa)
        lv_obj_set_style_text_opa(b->state_label, opa, 0);
}

static void state_size_cb(lv_event_t *e) {
    fit_state_label((StatusBar *)lv_event_get_user_data(e));
}

void statusbar_set_aux(StatusBar *b, const char *text) {
    if (!b) return;
    if (!text) {
        /* Release the line; the caller re-renders the transport state. */
        b->aux_active = 0;
        b->aux_text[0] = 0;
        return;
    }
    b->aux_active = 1;
    if (strcmp(b->aux_text, text) == 0) return;
    snprintf(b->aux_text, sizeof(b->aux_text), "%s", text);
    /* The transport cache is stale from now on: releasing the line must put
     * 播放中/已暂停 back even if that string was rendered before. */
    b->state_icon_text[0] = 0;
    b->state_label_text[0] = 0;
    /* An empty line is a real state: the mode page opened but has not reported
     * yet, so the bar shows the USB icon and no text. */
    lv_label_set_text(b->state_icon, LV_SYMBOL_USB);
    lv_obj_set_style_text_color(b->state_icon, C_ACCENT, 0);
    lv_label_set_text(b->state_label, b->aux_text);
    fit_state_label(b);
    lv_obj_set_style_text_color(b->state_label, C_TEXT_STRONG, 0);
}

int statusbar_set_transport(StatusBar *b, int playing, int secondary,
                            const char *title) {
    if (!b) return 0;
    /* A mode page owns the left cluster; statusbar_set_aux() renders it. */
    if (b->aux_active) return 0;

    int changed = 0;
    const char *icon = playing ? LV_SYMBOL_PLAY : LV_SYMBOL_PAUSE;
    if (strncmp(b->state_icon_text, icon, sizeof(b->state_icon_text) - 1) != 0) {
        snprintf(b->state_icon_text, sizeof(b->state_icon_text), "%s", icon);
        lv_label_set_text(b->state_icon, icon);
        changed = 1;
    }
    /* Writing a style that is already set invalidates the label every frame
     * (the caller runs on every pull relayout); only touch it when it moves. */
    if (!lv_color_eq(lv_obj_get_style_text_color(b->state_icon, 0), C_ACCENT))
        lv_obj_set_style_text_color(b->state_icon, C_ACCENT, 0);

    const char *label;
    if (secondary) label = title ? title : "";
    else label = TR(playing ? STR_PAGE_PLAYING : STR_PAGE_PAUSED);
    if (strncmp(b->state_label_text, label, sizeof(b->state_label_text) - 1)
        != 0) {
        snprintf(b->state_label_text, sizeof(b->state_label_text), "%s", label);
        lv_label_set_text(b->state_label, label);
        changed = 1;
    }
    b->secondary = secondary;
    fit_state_label(b);
    lv_color_t color = secondary ? C_TEXT_STRONG : C_MUTED;
    if (!lv_color_eq(lv_obj_get_style_text_color(b->state_label, 0), color)) {
        lv_obj_set_style_text_color(b->state_label, color, 0);
        changed = 1;
    }
    return changed;
}

/* ------------------------------------------------------------------ */
/* right cluster                                                       */
/* ------------------------------------------------------------------ */

void statusbar_set_volume(StatusBar *b, int value) {
    if (!b) return;
    char buf[8];
    snprintf(buf, sizeof(buf), "%d", value);
    if (b->volume_label) lv_label_set_text(b->volume_label, buf);
    if (b->volume_icon) {
        lv_label_set_text(b->volume_icon,
                          value == 0 ? LV_SYMBOL_MUTE : LV_SYMBOL_VOLUME_MAX);
    }
}

void statusbar_set_bt(StatusBar *b, int on, int active) {
    if (!b) return;
    on = on ? 1 : 0;
    active = on && active ? 1 : 0;
    if (b->bt_on == on && b->bt_active == active) return;
    b->bt_on = on;
    b->bt_active = active;
    ui_set_hidden(b->bt_box, !on);
    ui_set_hidden(b->bt_dot, !active);
    LOG_I("ui", "bt indicator on=%d active=%d\n", on, active);
}

static int wifi_bars_from_rssi(int connected, int rssi, int prev_bars) {
    if (!connected) return 0;
    if (rssi == 0) return 2;
    if (prev_bars == 1) return rssi >= -67 ? 2 : 1;
    if (prev_bars == 2) return rssi < -73 ? 1 : 2;
    return rssi >= -70 ? 2 : 1;
}

void statusbar_set_wifi(StatusBar *b, int on, int connected, int rssi) {
    if (!b || !b->wifi_box) return;
    on = on ? 1 : 0;
    connected = on && connected ? 1 : 0;
    int bars = wifi_bars_from_rssi(connected, rssi, b->wifi_bars);
    if (b->wifi_on == on && b->wifi_connected == connected &&
        b->wifi_bars == bars)
        return;
    b->wifi_on = on;
    b->wifi_connected = connected;
    b->wifi_bars = bars;
    ui_set_hidden(b->wifi_box, !on);
    if (bars == 0) {
        ui_set_hidden(b->wifi_fg, 1);
    } else {
        lv_image_set_src(b->wifi_fg, ui_wifi_icon_src(bars, 22));
        ui_set_hidden(b->wifi_fg, 0);
    }
    LOG_I("ui", "wifi indicator on=%d connected=%d rssi=%d bars=%d\n",
          on, connected, rssi, bars);
}

void statusbar_set_airplay(StatusBar *b, int active) {
    if (!b || !b->airplay_box) return;
    active = active ? 1 : 0;
    if (b->airplay_active == active) return;
    b->airplay_active = active;
    ui_set_hidden(b->airplay_box, !active);
    ui_set_hidden(b->airplay_dot, !active);
    LOG_I("ui", "airplay indicator active=%d\n", active);
}

static void update_battery(StatusBar *b) {
    /* The frontend may supply the gauge (split stack: power.battery RPC); the
     * in-process player falls back to the platform sysfs reader. */
    int pct = -1;
    int charging = 0;
    if (b->hooks.battery) {
        int mv = -1;
        if (b->hooks.battery(b->hooks.battery_ctx, &pct, &charging, &mv) != 0)
            pct = -1;
    }
    if (pct < 0) {
        /* No gauge on this platform: keep the space for the clock/BT cluster
         * instead of showing a dead "--%" forever. */
        ui_set_hidden(b->battery_box, 1);
        if (b->battery_pct != -1) {
            b->battery_pct = -1;
            lv_label_set_text(b->battery_label, "--%");
            lv_obj_set_width(b->battery_fill, 0);
        }
        return;
    }
    ui_set_hidden(b->battery_box, 0);
    if (pct > 100) pct = 100;
    if (pct == b->battery_pct && charging == b->battery_charging) return;
    b->battery_pct = pct;
    b->battery_charging = charging;
    char buf[16];
    snprintf(buf, sizeof(buf), "%d%%", pct);
    lv_label_set_text(b->battery_label, buf);
    /* Keep a 1 px gap to the shell's right border at 100%. */
    lv_obj_set_width(b->battery_fill, (22 * pct + 50) / 100);
    lv_obj_set_style_bg_color(b->battery_fill,
        charging ? C_ACCENT : C_BATTERY_FILL, 0);
    ui_set_hidden(b->battery_bolt, !charging);
}

/* Frame dumps pin the clock so the pixels are comparable and the regression
 * mask can stay narrow (ADR-0100 Phase 3 review P2). */
static const char *pinned_clock(void) {
    const char *pinned = getenv("MUSICOS_CLOCK_OVERRIDE");
    return pinned && strlen(pinned) == 5 ? pinned : NULL;
}

void statusbar_clock_text(char *buf, size_t cap) {
    if (pinned_clock()) {
        snprintf(buf, cap, "%s", pinned_clock());
        return;
    }
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    if (region_config_clock_24h()) {
        snprintf(buf, cap, "%02d:%02d", tm.tm_hour, tm.tm_min);
        return;
    }
    int h12 = tm.tm_hour % 12;
    snprintf(buf, cap, "%d:%02d %s", h12 ? h12 : 12, tm.tm_min,
             tm.tm_hour >= 12 ? "PM" : "AM");
}

static void update_clock(StatusBar *b) {
    char buf[16];
    int show = !b->lock_mode && (pinned_clock() || region_config_statusbar_clock());
    if (b->clock_visible != show) {
        b->clock_visible = show;
        ui_set_hidden(b->clock_label, !show);
    }
    if (!show) return;
    statusbar_clock_text(buf, sizeof(buf));
    /* lv_label_set_text() invalidates even when the text is identical, and the
     * tick runs every second: the settled GPU home page would repaint itself
     * once a second for a label that did not change (2026-11-26 F-03). */
    if (strcmp(buf, b->clock_text) == 0) return;
    snprintf(b->clock_text, sizeof(b->clock_text), "%s", buf);
    lv_label_set_text(b->clock_label, buf);
}

void statusbar_set_battery_pct_visible(StatusBar *b, int visible) {
    if (!b || !b->battery_label) return;
    int show = visible ? 1 : 0;
    if (b->show_battery_pct == show) return;
    b->show_battery_pct = show;
    ui_set_hidden(b->battery_label, !show);
}

void statusbar_set_lock_mode(StatusBar *b, int locked) {
    if (!b) return;
    locked = locked ? 1 : 0;
    if (b->lock_mode == locked) return;
    b->lock_mode = locked;
    update_clock(b);
}

void statusbar_tick(StatusBar *b) {
    if (!b) return;
    update_battery(b);
    update_clock(b);
}

/* ------------------------------------------------------------------ */
/* scan indicator                                                      */
/* ------------------------------------------------------------------ */

static void scan_cb(lv_timer_t *t) {
    StatusBar *b = (StatusBar *)lv_timer_get_user_data(t);
    if (!b || !b->scanning) {
        if (b) statusbar_scan_end(b);
        else lv_timer_pause(t);
        return;
    }
    b->scan_x += SCAN_STEP;
    if (b->scan_x > UI_SCREEN_W) b->scan_x = -SCAN_WIDTH;
    lv_obj_set_x(b->scan_bar, b->scan_x);
}

void statusbar_scan_begin(StatusBar *b) {
    if (!b || b->scanning) return;
    LOG_I("ui", "scan indicator on\n");
    b->scanning = 1;
    b->scan_x = -SCAN_WIDTH;
    lv_obj_set_x(b->scan_bar, b->scan_x);
    ui_set_hidden(b->scan_track, 0);
    ui_set_hidden(b->scan_bar, 0);
    lv_timer_reset(b->scan_timer);
    lv_timer_resume(b->scan_timer);
}

void statusbar_scan_end(StatusBar *b) {
    if (!b || !b->scanning) return;
    LOG_I("ui", "scan indicator off\n");
    b->scanning = 0;
    ui_set_hidden(b->scan_track, 1);
    ui_set_hidden(b->scan_bar, 1);
    if (b->scan_timer) lv_timer_pause(b->scan_timer);
}

int statusbar_scanning(const StatusBar *b) {
    return b ? b->scanning : 0;
}

lv_obj_t *statusbar_obj(const StatusBar *b) {
    return b ? b->bar : NULL;
}

void statusbar_scan_debug(StatusBar *b, int x) {
    if (!b) return;
    b->scanning = 0;
    b->scan_x = x;
    lv_obj_set_x(b->scan_bar, x);
    ui_set_hidden(b->scan_track, 0);
    ui_set_hidden(b->scan_bar, 0);
}

/* ------------------------------------------------------------------ */
/* construction                                                        */
/* ------------------------------------------------------------------ */

int statusbar_volume_reachable(const StatusBar *b) {
    if (!b || !b->volume_btn) return 0;
    lv_obj_update_layout(b->volume_btn);
    lv_area_t a;
    lv_obj_get_coords(b->volume_btn, &a);
    lv_point_t p = { (a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2 };
    lv_obj_t *layers[] = { lv_layer_sys(), lv_layer_top(), lv_screen_active() };
    for (int i = 0; i < 3; i++) {
        lv_obj_t *hit = lv_indev_search_obj(layers[i], &p);
        if (hit) return hit == b->volume_btn;
    }
    return 0;
}

static void volume_cb(lv_event_t *e) {
    StatusBar *b = (StatusBar *)lv_event_get_user_data(e);
    if (b && b->hooks.on_volume) b->hooks.on_volume(b->hooks.ctx);
}

StatusBar *statusbar_create(lv_obj_t *root, const UiFonts *fonts,
                            const StatusBarHooks *hooks) {
    if (!root || !fonts) return NULL;
    StatusBar *b = calloc(1, sizeof(*b));
    if (!b) return NULL;
    b->fonts = fonts;
    b->battery_pct = -1;
    b->show_battery_pct = 1;
    b->clock_visible = 1;
    if (hooks) b->hooks = *hooks;

    lv_obj_t *bar = ui_obj_new(root, 0, 0, UI_SCREEN_W, UI_STATUS_H);
    lv_obj_set_style_bg_color(bar, C_BG, 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    /* Flex row: the state label grows into whatever space the right-hand
     * cluster leaves, so its width never has to be hardcoded. */
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_left(bar, UI_MARGIN, 0);
    lv_obj_set_style_pad_right(bar, UI_MARGIN, 0);
    lv_obj_set_style_pad_column(bar, 8, 0);
    b->bar = bar;

    b->state_icon = ui_label_new_overflow(bar, LV_SYMBOL_PLAY, fonts->icon_md,
                                          C_ACCENT, 0, 0);
    lv_obj_set_width(b->state_icon, 20);
    lv_obj_set_style_text_align(b->state_icon, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_translate_y(b->state_icon, 2, 0);

    b->state_label = ui_label_new_overflow(bar, TR(STR_PAGE_PLAYING), fonts->text_xs,
                                          C_MUTED, 0, 0);
    lv_label_set_long_mode(b->state_label, LV_LABEL_LONG_DOT);
    lv_obj_set_height(b->state_label, 26);
    lv_obj_set_flex_grow(b->state_label, 1);
    lv_obj_set_style_text_align(b->state_label, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_clear_flag(b->state_label, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    lv_obj_set_style_translate_y(b->state_label, 1, 0);
    lv_obj_add_event_cb(b->state_label, state_size_cb, LV_EVENT_SIZE_CHANGED, b);

    lv_obj_t *right = ui_obj_new(bar, 0, 0, LV_SIZE_CONTENT, UI_STATUS_H);
    lv_obj_set_flex_flow(right, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(right, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(right, 12, 0);

    b->volume_btn = ui_obj_new(right, 0, 0, LV_SIZE_CONTENT, 34);
    lv_obj_add_flag(b->volume_btn, LV_OBJ_FLAG_CLICKABLE);
    ui_mark_interactive(b->volume_btn);
    lv_obj_set_flex_flow(b->volume_btn, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(b->volume_btn, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(b->volume_btn, 5, 0);
    lv_obj_set_style_pad_left(b->volume_btn, 6, 0);
    lv_obj_set_style_pad_right(b->volume_btn, 6, 0);
    lv_obj_set_style_radius(b->volume_btn, 3, 0);
    ui_style_pressed(b->volume_btn, C_HOVER);
    lv_obj_add_event_cb(b->volume_btn, volume_cb, LV_EVENT_CLICKED, b);

    b->volume_icon = ui_label_new_overflow(b->volume_btn, LV_SYMBOL_VOLUME_MAX,
                                           fonts->icon_md, C_MUTED, 0, 0);
    lv_obj_set_style_translate_y(b->volume_icon, 2, 0);
    b->volume_label = ui_label_new_overflow(b->volume_btn, "42", fonts->text_xs,
                                            C_MUTED, 0, 0);
    /* Three digits; the rest goes to the state text beside a charging bolt. */
    lv_obj_set_width(b->volume_label, 34);
    lv_obj_set_style_text_align(b->volume_label, LV_TEXT_ALIGN_CENTER, 0);

    b->clock_label = ui_label_new_overflow(right, "--:--", fonts->text_xs,
                                           C_MUTED, 0, 0);

    b->bt_box = ui_obj_new(right, 0, 0, 22, 22);
    b->bt_icon = ui_label_new_overflow(b->bt_box, LV_SYMBOL_BLUETOOTH,
                                       fonts->icon_md, C_MUTED, 0, 1);
    b->bt_dot = ui_obj_new(b->bt_box, 18, 0, 3, 3);
    lv_obj_set_style_radius(b->bt_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(b->bt_dot, C_ACCENT, 0);
    lv_obj_set_style_bg_opa(b->bt_dot, LV_OPA_COVER, 0);
    /* Off until the app publishes the first snapshot. */
    ui_set_hidden(b->bt_box, 1);
    ui_set_hidden(b->bt_dot, 1);

    b->wifi_box = ui_obj_new(right, 0, 0, 22, 22);
    b->wifi_bg = ui_wifi_icon_new(b->wifi_box, 2, 22, C_DIVIDER, 0, 0);
    b->wifi_fg = ui_wifi_icon_new(b->wifi_box, 2, 22, C_STRONG, 0, 0);
    ui_set_hidden(b->wifi_box, 1);
    ui_set_hidden(b->wifi_fg, 1);

    b->airplay_box = ui_obj_new(right, 0, 0, 22, 22);
    b->airplay_icon = ui_airplay_icon_new(b->airplay_box, 18, C_STRONG, 0, 2);
    b->airplay_dot = ui_obj_new(b->airplay_box, 18, 0, 3, 3);
    lv_obj_set_style_radius(b->airplay_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(b->airplay_dot, C_ACCENT, 0);
    lv_obj_set_style_bg_opa(b->airplay_dot, LV_OPA_COVER, 0);
    ui_set_hidden(b->airplay_box, 1);
    ui_set_hidden(b->airplay_dot, 1);

    lv_obj_t *bat_group = ui_obj_new(right, 0, 0, LV_SIZE_CONTENT, 26);
    b->battery_box = bat_group;
    lv_obj_set_flex_flow(bat_group, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bat_group, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(bat_group, 6, 0);

    /* The fill tint alone is too close to the idle fill to read as charging. */
    b->battery_bolt = ui_label_new_overflow(bat_group, LV_SYMBOL_CHARGE,
                                            fonts->icon_xs, C_ACCENT, 0, 0);
    lv_obj_set_style_translate_y(b->battery_bolt, 1, 0);
    lv_obj_set_style_margin_right(b->battery_bolt, -3, 0);
    ui_set_hidden(b->battery_bolt, 1);

    lv_obj_t *bat = ui_obj_new(bat_group, 0, 0, 30, 16);
    b->battery = bat;
    lv_obj_t *body = ui_obj_new(bat, 0, 2, 28, 14);
    lv_obj_set_style_border_width(body, 1, 0);
    lv_obj_set_style_border_color(body, C_BATTERY_LINE, 0);
    lv_obj_set_style_border_opa(body, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(body, 2, 0);
    b->battery_fill = ui_obj_new(body, 2, 2, 0, 8);
    lv_obj_set_style_radius(b->battery_fill, 1, 0);
    lv_obj_set_style_bg_color(b->battery_fill, C_BATTERY_FILL, 0);
    lv_obj_set_style_bg_opa(b->battery_fill, LV_OPA_COVER, 0);
    lv_obj_t *nub = ui_obj_new(bat, 28, 6, 2, 7);
    lv_obj_set_style_bg_color(nub, C_BATTERY_LINE, 0);
    lv_obj_set_style_bg_opa(nub, LV_OPA_COVER, 0);

    b->battery_label = ui_label_new_overflow(bat_group, "--%", fonts->text_xs,
                                             C_MUTED, 0, 0);
    /* Both clusters start hidden and are published by their owners: the
     * battery gauge by update_battery() (no battery -> stays hidden), the
     * Bluetooth glyph by the 1 s bt snapshot. */
    ui_set_hidden(bat_group, 1);

    /* Indeterminate scan indicator: a moving accent segment on a dim track
     * along the bottom edge of the status bar. */
    b->scan_track = ui_obj_new(bar, 0, UI_STATUS_H - 3, UI_SCREEN_W, 3);
    lv_obj_add_flag(b->scan_track, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_set_style_bg_color(b->scan_track, C_TRACK, 0);
    lv_obj_set_style_bg_opa(b->scan_track, LV_OPA_60, 0);
    ui_set_hidden(b->scan_track, 1);

    b->scan_bar = ui_obj_new(bar, -SCAN_WIDTH, UI_STATUS_H - 3, SCAN_WIDTH, 3);
    lv_obj_add_flag(b->scan_bar, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_set_style_bg_color(b->scan_bar, C_ACCENT, 0);
    lv_obj_set_style_bg_opa(b->scan_bar, LV_OPA_COVER, 0);
    ui_set_hidden(b->scan_bar, 1);

    b->scan_timer = lv_timer_create(scan_cb, 60, b);
    lv_timer_pause(b->scan_timer);
    return b;
}

void statusbar_destroy(StatusBar *b) {
    if (!b) return;
    if (b->scan_timer) {
        lv_timer_delete(b->scan_timer);
        b->scan_timer = NULL;
    }
    free(b);
}
