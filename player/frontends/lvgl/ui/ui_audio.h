/* ui_audio.h - the visualizer/meter PCM tap (ADR-0100 Phase 3d).
 *
 * The shell reads the daemon-published SHM tap (mf_tap_*) while the
 * in-process/wasm builds keep the local engine tap.  Owner thread only.
 */
#ifndef PLAYER_UI_AUDIO_H
#define PLAYER_UI_AUDIO_H

#include <stdint.h>

#include "musicos_frontend/mf_client.h"

void ui_audio_bind(MfClient *mf);

/* Interleaved S16 stereo frames; returns frames read, 0 when nothing new.
 * `rate`/`channels` may be NULL; the shell leaves them at 0/2. */
int ui_audio_tap_read(int16_t *interleaved, int frames, int *rate,
                      int *channels);

/* High-frequency SHM peak & overload metering for the mixer popup.
 * Returns 1 when new frames were scanned, 0 when idle/paused, -1 when SHM is
 * unavailable. */
int ui_audio_tap_meter(int *peak_out);
int ui_audio_scope_meter(int *peak_out);
int ui_audio_clip_take(void);

#endif /* PLAYER_UI_AUDIO_H */
