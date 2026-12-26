/* core/usbdac_handover.c - give the DAC to the USB-DAC bridge, and take it
 * back.  Local playback keeps hw:0,0 open even while "paused", so the bridge
 * could never start ("打开输出 hw:0,0 失败：Device or resource busy"); these
 * two callbacks mirror the in-process player's enter/leave sequence.
 */
#include <stddef.h>
#include <string.h>
#include <time.h>

#include "daemon/audio/audio.h"
#include "daemon/audio/audio_settings.h"
#include "daemon/core/handover.h"
#include "daemon/core/player.h"
#include "daemon/core/route.h"
#include "daemon/core/usbdac_handover.h"
#include "daemon/usbdac/backend.h"
#include "shared/log.h"

static unsigned long long now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (unsigned long long)ts.tv_sec * 1000u +
           (unsigned long long)ts.tv_nsec / 1000000u;
}

static unsigned long long g_enter_ms;

/* ctx is the daemon's PlayerCore (the PCM and volume live there). */
int usbdac_handover_enter(void *ctx) {
    PlayerCore *core = (PlayerCore *)ctx;
    if (!core) return -1;
    if (handover_claim(HANDOVER_USBDAC) < 0) return -1;
    int ok = 0;
    /* Only open the mix session when the user enabled mixing; otherwise the
     * DAC is handed over exclusively, exactly like the legacy player
     * (2026-12-03 review P1-08). */
    if (audio_settings_mix()) {
        OutputSpec spec = {
            .rate = (unsigned)audio_settings_mix_rate(),
            .channels = 2,
            .bits = audio_settings_mix_bits(),
        };
        int mrc = audio_mix_enter(&spec);
        if (mrc == 0) {
            handover_set_mix_entered(1);
            audio_external_output_begin(core->volume);
            int rc = usbdac_backend_activate();
            if (rc < 0) {
                audio_external_output_end();
                audio_mix_exit();
                handover_set_mix_entered(0);
            } else {
                ok = 1;
                g_enter_ms = now_ms();
            }
            if (!ok) handover_release(HANDOVER_USBDAC);
            return rc;
        }
        if (mrc != -2) {            /* rollback: keep local playback running */
            handover_release(HANDOVER_USBDAC);
            return -1;
        }
    }
    core_pause_for_external(core);
    audio_external_output_begin(core->volume);
    int rc = usbdac_backend_activate();
    if (rc < 0) {
        audio_external_output_end();
        handover_release(HANDOVER_USBDAC);
    } else {
        g_enter_ms = now_ms();
    }
    return rc;
}

int usbdac_handover_leave(void *ctx) {
    (void)ctx;
    if (!handover_owned(HANDOVER_USBDAC)) return 0;
    int rc = usbdac_backend_deactivate();
    /* If the bridge still owns hw:0,0 after the timeout, keep the claim and
     * the external-output flag: handing the PCM back now would let local
     * playback race the closing stream (fix review P1-08). */
    if (rc > 0 && usbdac_backend_wait_stopped(1500) != 0) return -1;
    audio_external_output_end();
    if (handover_mix_entered()) {
        audio_mix_exit();
        handover_set_mix_entered(0);
    }
    handover_release(HANDOVER_USBDAC);
    return rc;
}

void usbdac_handover_reap(void) {
    if (!handover_owned(HANDOVER_USBDAC)) return;
    unsigned long long now = now_ms();
    /* The bridge activates asynchronously; give it a grace window before
     * treating "status is still OFF" as a failed start. */
    if (g_enter_ms && now - g_enter_ms < 3000) return;
    UsbDacStatus st;
    memset(&st, 0, sizeof(st));
    usbdac_backend_get_status(&st);
    /* ERROR + no live worker is the async activation failure path; a stream
     * error while still active is not (final review P1-08). */
    int failed = st.state == USB_DAC_OFF ||
                 (st.state == USB_DAC_ERROR && usbdac_backend_idle());
    if (!failed) return;
    LOG_I("usbdac", "handover claim released: bridge never started\n");
    audio_external_output_end();
    if (handover_mix_entered()) {
        audio_mix_exit();
        handover_set_mix_entered(0);
    }
    handover_release(HANDOVER_USBDAC);
    g_enter_ms = 0;
}
