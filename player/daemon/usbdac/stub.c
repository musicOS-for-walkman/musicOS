/* usbdac_stub.c - the desktop build's USB DAC backend.
 *
 * The real backend (uac_gadget.c / uac_guard.c / uac_stream.c / uac_events.c
 * and usbdac_backend.c) talks to the Android USB gadget, netlink and ALSA.
 * None of that exists on a desktop, so this file provides the same public API
 * and reports why the mode is unavailable.  Keeping it apart means the device
 * files contain no host #ifdefs and can be read as one thing.
 */
#include "daemon/usbdac/backend.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

int usbdac_backend_available(void) { return 0; }
int usbdac_backend_activate(void) { return -1; }
int usbdac_backend_deactivate(void) { return 0; }
int usbdac_backend_wait_stopped(int timeout_ms) { (void)timeout_ms; return 0; }
int usbdac_backend_reconnect(void) { return -1; }
void usbdac_backend_shutdown(void) {}

int usbdac_backend_set_buffer_ms(int ms) { (void)ms; return -1; }
int usbdac_backend_get_buffer_ms(void) { return 160; }

int usbdac_backend_read_scope(int32_t *dst, int max_frames,
                              int *rate, int *channels) {
    (void)dst; (void)max_frames; (void)rate; (void)channels;
    return 0;
}

void usbdac_backend_get_status(UsbDacStatus *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->state = USB_DAC_OFF;
    snprintf(out->error, sizeof(out->error),
             "桌面构建没有 UAC gadget 与本地音频桥接。");
}
