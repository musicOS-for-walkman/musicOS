/* backend.h - the Bluetooth receiver's mode/transport surface.
 *
 * The page never talks to BlueZ, BlueALSA or ALSA.  This layer owns the
 * adapter's discoverable state, the paired-device snapshot, and the A2DP sink
 * transport (`btsink/backend.c` on device: BlueALSA capture -> 1 s jitter ring
 * -> +/-0.5% drift resampler -> `hw:0,0` or `audio/mix.c`; `btsink/stub.c`
 * with `transport_ready = 0` on host/wasm).
 */
#ifndef PLAYER_BTSINK_BACKEND_H
#define PLAYER_BTSINK_BACKEND_H

#include "shared/btsink_status.h"

#include <stdint.h>

/* 1 when the build has the Bluetooth stack and the sink page can be enabled. */
int btsink_backend_available(void);

/* Make the adapter discoverable and remember that sink mode is active.
 * 1 = started, 0 = already active, -1 = failed. */
int btsink_backend_activate(void);
/* 1 = stopped, 0 = already idle, -1 = failed. */
int btsink_backend_deactivate(void);

void btsink_backend_get_status(BtSinkStatus *out);

/* Remove a bond; the caller refreshes the page from the next snapshot. */
int btsink_backend_forget(const char *address);

/* S32 stereo frames for the input scope.  0 while there is no sink PCM. */
int btsink_backend_read_scope(int32_t *dst, int max_frames,
                              int *rate, int *channels);

#endif /* PLAYER_BTSINK_BACKEND_H */
