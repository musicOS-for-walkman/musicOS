/* btsink.h - Bluetooth receiver (A2DP sink) mode page.
 *
 * A full-content page like Settings, the browsers and the USB DAC page: the
 * global status bar stays visible.  The page is entered from the main menu's
 * Bluetooth receiver tile; in solo mode the receiver owns the headphone
 * output and pauses local playback, while in mix mode (ADR-0091) it shares
 * the internal DAC mix session with local playback.
 *
 * The page embeds the same pairing/connection surface as the Settings
 * Bluetooth page (adapter state, paired device list, forget) because sink
 * mode only accepts incoming connections - there is nothing to scan for and
 * no local "connect" action.  Once a phone/PC connects, the page switches to
 * a USB-DAC-style dashboard: codec/rate, input waveform, meters, session
 * counters and a connection-details view.
 *
 * States:
 *   idle          Bluetooth off, or the receiver was never activated
 *   waiting       discoverable, no peer yet
 *   connecting    a peer is pairing/opening the transport
 *   streaming     peer is sending audio
 *   disconnected  the peer went away
 *   error         activation or transport failed
 */
#ifndef PLAYER_BTSINK_H
#define PLAYER_BTSINK_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"
#include "shared/btsink_status.h"

#include <stddef.h>
#include <stdint.h>

typedef struct BtSinkUI BtSinkUI;


typedef struct {
    /* 1 = started, 0 = already running, -1 = backend unavailable/failed. */
    int (*activate)(void *ctx);
    /* 1 = stopped, 0 = already idle, -1 = failed. */
    int (*deactivate)(void *ctx);
    void (*get_status)(void *ctx, BtSinkStatus *out);
    /* Latest S32 stereo frames for the input scope; optional. */
    int  (*get_scope)(void *ctx, int32_t *dst, int max_frames,
                      int *rate, int *channels);
    /* Remove a bond from the paired-device list; NULL when unsupported. */
    int  (*forget)(void *ctx, const char *address);
    /* Called after the page hides, so the host can drop page_depth, the
     * status-bar override and the external-output claim. */
    void (*on_close)(void *ctx);
    void (*on_toast)(void *ctx, const char *text);
    void *ctx;
} BtSinkHooks;

BtSinkUI *btsink_ui_create(lv_obj_t *parent, const UiFonts *fonts,
                           const BtSinkHooks *hooks);
void btsink_ui_open(BtSinkUI *u);
void btsink_ui_close(BtSinkUI *u);
int  btsink_ui_is_open(const BtSinkUI *u);
void btsink_ui_tick(BtSinkUI *u);
void btsink_ui_destroy(BtSinkUI *u);

/* Status-bar line, e.g. "蓝牙接收 · SBC 44.1 kHz".  Empty when closed. */
void btsink_ui_status_line(const BtSinkUI *u, char *buf, size_t size);

/* Deterministic states for --dump; never used by the live UI. */
void btsink_ui_set_demo(BtSinkUI *u, const char *which);
int  btsink_ui_is_demo(const BtSinkUI *u);

/* Builds without the sink transport (desktop target) call this once; the page
 * then explains why the mode cannot be entered and offers no activation. */
void btsink_ui_set_unavailable(BtSinkUI *u, const char *reason);

#endif /* PLAYER_BTSINK_H */
