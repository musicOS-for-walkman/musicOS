/* usbdac.h - USB DAC (USB audio class sink) mode page.
 *
 * The page is a full-content child of the player, like Settings and the m3u /
 * library browsers: the global status bar stays visible.  It never touches
 * ALSA or the USB gadget itself; a later backend owns mode switching through
 * UsbDacHooks.  Until that backend lands the page is reachable from the main
 * menu, explains that the audio bridge is not wired yet, and the active states
 * are available through --dump for layout review.
 *
 * States:
 *   off           not activated (entry page with "启用 USB 声卡")
 *   connecting    gadget re-enumeration in progress
 *   ready         host enumerated, no stream yet
 *   streaming     host is sending audio; rate/format/latency are live
 *   disconnected  host went away
 *   error         activation/enumeration failed
 */
#ifndef PLAYER_USBDAC_H
#define PLAYER_USBDAC_H

#include "lvgl/lvgl.h"
#include "frontends/lvgl/ui/ui_fonts.h"
#include "shared/usbdac_status.h"

#include <stddef.h>
#include <stdint.h>

typedef struct UsbDacUI UsbDacUI;



typedef struct {
    /* 1 = started, 0 = already running, -1 = backend unavailable/failed. */
    int (*activate)(void *ctx);
    /* 1 = started, 0 = already stopping, -1 = failed. */
    int (*deactivate)(void *ctx);
    /* Re-enumerate after a host disconnect.  NULL when unsupported. */
    int (*reconnect)(void *ctx);
    void (*get_status)(void *ctx, UsbDacStatus *out);
    /* Latest S32 stereo frames for the page oscilloscope; optional. */
    int  (*get_scope)(void *ctx, int32_t *dst, int max_frames,
                      int *rate, int *channels);
    /* Capture/playback buffer in ms; returns the applied value or -1. */
    int  (*set_buffer_ms)(void *ctx, int ms);
    /* Called after the overlay hides, so the host can drop page_depth and the
     * status-bar override. */
    void (*on_close)(void *ctx);
    void (*on_toast)(void *ctx, const char *text);
    void *ctx;
} UsbDacHooks;

UsbDacUI *usbdac_ui_create(lv_obj_t *parent, const UiFonts *fonts,
                           const UsbDacHooks *hooks);
void usbdac_ui_open(UsbDacUI *u);
void usbdac_ui_close(UsbDacUI *u);
int  usbdac_ui_is_open(const UsbDacUI *u);
void usbdac_ui_tick(UsbDacUI *u);
void usbdac_ui_destroy(UsbDacUI *u);

/* Status-bar line, e.g. "USB 声卡 · 96 kHz".  Empty when the page is closed. */
void usbdac_ui_status_line(const UsbDacUI *u, char *buf, size_t size);

/* Deterministic states for --dump; never used by the live UI. */
void usbdac_ui_set_demo(UsbDacUI *u, const char *which);

/* Builds without a USB gadget (the desktop target) call this once; the page
 * then renders a "not available" explanation and never offers to enable. */
void usbdac_ui_set_unavailable(UsbDacUI *u, const char *reason);

#endif
