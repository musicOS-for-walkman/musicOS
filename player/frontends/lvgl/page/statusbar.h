/* page_statusbar.h - the global status bar (always on screen).
 *
 * Third per-page slice.  It owned 20 PlayerUI fields: the bar itself, the
 * transport icon/label, the volume readout and button, the clock, the Bluetooth
 * dot, the battery gauge, the scan indicator and its 60 ms timer.
 *
 * What to *show* is player policy and stays in ui.c (which knows whether a
 * secondary page is open, whether a mode owns the line, and what the current
 * track is); the bar only renders.  The mode-owned line ("USB 声卡 · 96 kHz") is
 * the one piece of state that lives here, because two producers race for it:
 * the transport line must not overwrite it while a mode page is open.
 */
#ifndef PLAYER_PAGE_STATUSBAR_H
#define PLAYER_PAGE_STATUSBAR_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"

typedef struct StatusBar StatusBar;

typedef struct {
    /* Volume cluster tapped; ui.c opens the popover (page_volume.c). */
    void (*on_volume)(void *ctx);
    /* Battery snapshot (capacity, charging, voltage mV); NULL falls back to the
     * platform sysfs reader.  The split frontend gets it from power.battery. */
    int (*battery)(void *ctx, int *pct, int *charging, int *mv);
    void *battery_ctx;
    void *ctx;
} StatusBarHooks;

/* Parent is the screen root; the bar sits at y=0 and owns the top band. */
StatusBar *statusbar_create(lv_obj_t *root, const UiFonts *fonts,
                            const StatusBarHooks *hooks);

/* The time as the bar writes it: 24 or 12 hours as chosen. */
void statusbar_clock_text(char *buf, size_t cap);

/* A mode page owns the left cluster (icon + text).  "" takes ownership with an
 * empty line; NULL releases it back to the transport line.  Re-renders only
 * when the text actually changed. */
void statusbar_set_aux(StatusBar *bar, const char *text);

/* Transport / current-track line.  `secondary` means a non-player page (or the
 * mini state) is showing, so the bar shows the track title instead of
 * 播放中/已暂停.  `title` may be NULL when secondary is 0.  Ignored while a mode
 * owns the line.
 *
 * Returns 1 when the rendered glyph, text or colour actually changed, so the
 * GPU home scene can mark the status part dirty instead of waiting for its
 * polling interval (the caller runs on every pull relayout; an unconditional
 * write would invalidate the label 60 times a second). */
int statusbar_set_transport(StatusBar *bar, int playing, int secondary,
                            const char *title);

/* 1 when a tap on the volume would reach it: the bar is on screen and no lock
 * screen, dialog or sheet covers it. */
int statusbar_volume_reachable(const StatusBar *bar);

/* Volume readout + mute glyph. */
void statusbar_set_volume(StatusBar *bar, int value);

/* Bluetooth indicator.  Off hides the glyph and dot; on (adapter enabled,
 * no peer) shows the glyph; active (a peer is connected/in use) adds the
 * small accent dot at the top-right. */
void statusbar_set_bt(StatusBar *bar, int on, int active);
/* Wi-Fi signal icon: hidden when off, dark-grey full glyph when powered and
 * disconnected, 1-bar (weak) or 2-bar (good) bright glyph when connected.
 * No separate indicator dot (only Bluetooth keeps one). */
void statusbar_set_wifi(StatusBar *bar, int on, int connected, int rssi);
/* AirPlay Sender indicator: hidden when idle, accent glyph + dot when active. */
void statusbar_set_airplay(StatusBar *bar, int active);

/* Show/hide the numeric battery percentage label next to the battery icon. */
void statusbar_set_battery_pct_visible(StatusBar *bar, int visible);

/* Lock screen simplified status bar: hides only the clock (since the lock
 * screen itself shows a large clock) while keeping playback/track and icons. */
void statusbar_set_lock_mode(StatusBar *bar, int locked);

/* 1 Hz: clock and battery gauge. */
void statusbar_tick(StatusBar *bar);

/* Indeterminate scan indicator along the bottom edge (60 ms timer). */
void statusbar_scan_begin(StatusBar *bar);
void statusbar_scan_end(StatusBar *bar);
int  statusbar_scanning(const StatusBar *bar);

/* Root object of the bar (for GPU scenes that snapshot only the top band). */
lv_obj_t *statusbar_obj(const StatusBar *bar);

/* --dump helper: park the indicator at a fixed x and show it. */
void statusbar_scan_debug(StatusBar *bar, int x);

/* Deletes the scan timer and frees the struct; the widgets are children of the
 * root and go away with it. */
void statusbar_destroy(StatusBar *bar);

#endif /* PLAYER_PAGE_STATUSBAR_H */
