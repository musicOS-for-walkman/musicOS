/* usbdac_backend.h - USB DAC mode owner and PCM bridge.
 *
 * The LVGL page in usbdac.c never switches USB functions or touches ALSA.
 * This module owns the mode: it reconfigures the legacy android_usb gadget to
 * `audio_func,adb`, waits for the UAC2 card, listens to Sony's private
 * NETLINK_UAC2 events, and bridges the gadget capture stream to the local
 * CXD3778GF output at the host-negotiated rate.
 *
 * All hooks are asynchronous: activate()/deactivate()/reconnect() only start
 * or signal the worker; get_status() is a lock-protected snapshot.  A detached
 * shell guard restores adb-only if the player dies while the mode is active.
 * Non-Linux/host builds compile the `#else` stub in `usbdac/backend.c`.
 */
#ifndef PLAYER_USBDAC_BACKEND_H
#define PLAYER_USBDAC_BACKEND_H

#include "shared/usbdac_status.h"

int  usbdac_backend_available(void);
int  usbdac_backend_activate(void);
int  usbdac_backend_deactivate(void);
/* Wait until the worker has closed the PCM and restored adb.  Returns 0 when
 * the output ownership is free, -1 on timeout. */
int  usbdac_backend_wait_stopped(int timeout_ms);
/* 1 when no worker/stream is alive (used to reap a failed activation). */
int  usbdac_backend_idle(void);
int  usbdac_backend_reconnect(void);
void usbdac_backend_get_status(UsbDacStatus *out);
void usbdac_backend_shutdown(void);

/* Set the per-direction capture/playback buffer in ms (10..160).  The value
 * is stored immediately and, while streaming, the worker reopens the stream
 * once so the change takes effect. */
int  usbdac_backend_set_buffer_ms(int ms);
int  usbdac_backend_get_buffer_ms(void);

/* Latest interleaved stereo S32 frames from the UAC capture ring, for the
 * page oscilloscope.  Returns the number of frames copied (0 when idle). */
int  usbdac_backend_read_scope(int32_t *dst, int max_frames,
                               int *rate, int *channels);

#endif
