/* core/daemon_scope.c - external-input scope SHM publishing (ARCH-04).
 *
 * The daemon owns the BT sink / USB DAC capture windows; this module copies
 * their recent frames into the <tap>-scope ring so frontends read PCM over
 * SHM instead of polling btsink.scope/usbdac.scope JSON.
 */
#include "daemon/core/daemon_internal.h"

#include <stdio.h>
#include <string.h>

#include "daemon/rpc/rpc_internal.h"

#include "daemon/audio/audio.h"
#include "daemon/btsink/backend.h"
#include "daemon/usbdac/backend.h"

/* External input (BT sink / USB DAC) scope: publish the backend's recent
 * capture window into a small SHM ring so the frontend visualizer reads PCM
 * instead of polling btsink.scope/usbdac.scope JSON (ADR-0100 ARCH-04). */
void daemon_scope_publish(MusicosDaemon *d) {
    if (!d->scope_tap) return;
    int32_t frames[512 * 2];
    int rate = 0, channels = 0;
    /* Read only the transport that is actually streaming.  Both backends keep
     * their last capture window after a stream stops (the BT sink's ring is
     * reset only when its next stream opens), so preferring a merely non-empty
     * ring pinned the published scope to stale BT frames and left the USB DAC
     * page flat after the receiver had been used once. */
    BtSinkStatus bs;
    UsbDacStatus ud;
    memset(&bs, 0, sizeof(bs));
    memset(&ud, 0, sizeof(ud));
    btsink_backend_get_status(&bs);
    usbdac_backend_get_status(&ud);
    int n = 0;
    if (bs.state == BT_SINK_STREAMING)
        n = btsink_backend_read_scope(frames, 512, &rate, &channels);
    if (n <= 0 && ud.state == USB_DAC_STREAMING)
        n = usbdac_backend_read_scope(frames, 512, &rate, &channels);
    if (n <= 0) {
        tap_shm_publish(d->scope_tap, NULL, 0, 0,
                        audio_external_output_active() ? 2u : 0u);
        return;
    }
    int16_t pcm[512 * 2];
    for (int i = 0; i < n * 2; i++) pcm[i] = (int16_t)(frames[i] >> 16);
    tap_shm_publish(d->scope_tap, pcm, n, rate, 2u);
}


void daemon_scope_open(MusicosDaemon *d) {
    if (!d || !d->tap_name) return;
    snprintf(d->scope_name, sizeof(d->scope_name), "%s-scope", d->tap_name);
    d->scope_tap = tap_shm_create(d->scope_name);
    /* session.hello/system.info must name the ring this daemon actually
     * created, otherwise a frontend maps a stale/global path. */
    if (d->rpc) {
        snprintf(d->rpc->shm_tap_path, sizeof(d->rpc->shm_tap_path),
                 "/dev/shm%s", d->tap_name);
        snprintf(d->rpc->shm_scope_path, sizeof(d->rpc->shm_scope_path),
                 "/dev/shm%s", d->scope_name);
    }
}

void daemon_scope_close(MusicosDaemon *d) {
    if (!d) return;
    if (d->scope_name[0]) tap_shm_unlink(d->scope_name);
    tap_shm_destroy(d->scope_tap);
    d->scope_tap = NULL;
}

void daemon_scope_tick(MusicosDaemon *d) {
    uint32_t now = core_now_ms();
    if (now - d->last_scope_ms < 20) return;
    d->last_scope_ms = now;
    daemon_scope_publish(d);
}
