/* usbdac/status.h - the USB DAC mode snapshot, without any LVGL.
 *
 * ADR-0098 Phase 1: the UAC bridge backend lives in libmusicos_core.a, so the
 * status struct it fills cannot be declared in a header that includes LVGL.
 * The page (usbdac/usbdac.h) and the backend (usbdac/backend.h) both include
 * this file.
 */
#ifndef PLAYER_USBDAC_STATUS_H
#define PLAYER_USBDAC_STATUS_H

#include <stdint.h>

typedef enum {
    USB_DAC_OFF = 0,
    USB_DAC_CONNECTING,
    USB_DAC_READY,
    USB_DAC_STREAMING,
    USB_DAC_DISCONNECTED,
    USB_DAC_ERROR
} UsbDacState;

/* Snapshot supplied by the mode owner once per second.  All values describe
 * what the host and the audio bridge actually negotiated; unknown fields stay
 * zero and the page shows a neutral placeholder instead of inventing a rate. */
typedef struct {
    UsbDacState state;

    char host[64];          /* e.g. "Windows 11" */
    int usb_speed;          /* 0 unknown, 1 full, 2 high */
    int uptime_s;           /* seconds since the host enumerated */
    int charging;           /* 1 when the host supplies VBUS */

    int rate;               /* Hz as negotiated, 0 unknown */
    int bits;
    int channels;
    char format[16];        /* "PCM", "DoP", "DSD64", ... */
    uint64_t bytes_per_sec;
    int latency_ms;
    int buffer_ms;          /* selected per-direction ALSA buffer, default 160 */
    int xrun;
    int data_mb;            /* transferred during this session */
    int level;              /* 0..100 activity for the meter */

    char error[96];         /* reason for disconnected/error */

    /* Connection-details page. */
    char host_detail[96];
    char alt[48];
    char endpoint[64];
} UsbDacStatus;

#endif /* PLAYER_USBDAC_STATUS_H */
