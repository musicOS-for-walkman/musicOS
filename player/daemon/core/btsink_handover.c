/* core/btsink_handover.c - see btsink_handover.h.
 *
 * Mirrors the in-process player's btsink_activate_hook/deactivate_hook: the
 * RPC handler used to call btsink_backend_activate() directly, skipping the
 * local-PCM stop and the sink-mode trims rollback (2026-12-03 review P1-08).
 */
#include <stddef.h>

#include "daemon/audio/audio.h"
#include "daemon/audio/audio_settings.h"
#include "daemon/core/btsink_handover.h"
#include "daemon/core/handover.h"
#include "daemon/core/player.h"
#include "daemon/core/route.h"
#include "daemon/btsink/backend.h"

int btsink_handover_enter(void *ctx) {
    PlayerCore *core = (PlayerCore *)ctx;
    if (!core) return -1;
    if (handover_claim(HANDOVER_BTSINK) < 0) return -1;
    if (audio_settings_mix()) {
        OutputSpec spec = {
            .rate = (unsigned)audio_settings_mix_rate(),
            .channels = 2,
            .bits = audio_settings_mix_bits(),
        };
        int mrc = audio_mix_enter(&spec);
        if (mrc == 0) {
            handover_set_mix_entered(1);
            audio_sink_mode_set(1);
            audio_external_output_begin(core->volume);
            int rc = btsink_backend_activate();
            if (rc < 0) {
                audio_external_output_end();
                audio_sink_mode_set(0);
                audio_mix_exit();
                handover_set_mix_entered(0);
                handover_release(HANDOVER_BTSINK);
            }
            return rc;
        }
        if (mrc != -2) {            /* rolled back: keep local playback */
            handover_release(HANDOVER_BTSINK);
            return -1;
        }
    }
    core_pause_for_external(core);
    audio_sink_mode_set(1);
    audio_external_output_begin(core->volume);
    int rc = btsink_backend_activate();
    if (rc < 0) {
        audio_external_output_end();
        audio_sink_mode_set(0);
        handover_release(HANDOVER_BTSINK);
    }
    return rc;
}

int btsink_handover_leave(void *ctx) {
    (void)ctx;
    if (!handover_owned(HANDOVER_BTSINK)) return 0;
    int rc = btsink_backend_deactivate();
    audio_external_output_end();
    audio_sink_mode_set(0);
    if (handover_mix_entered()) {
        audio_mix_exit();
        handover_set_mix_entered(0);
    }
    handover_release(HANDOVER_BTSINK);
    return rc;
}
