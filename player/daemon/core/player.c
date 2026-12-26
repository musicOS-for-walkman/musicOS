/* core/player.c - see core/player.h. */
#include "daemon/core/player.h"

#include <string.h>
#include <time.h>

#include "daemon/audio/jack.h"

void player_core_init(PlayerCore *core) {
    if (!core) return;
    memset(core, 0, sizeof(*core));
    core->playback.song = -1;
    core->playback.play_mode = MODE_SEQ;
    core->queue.shuffle_anchor = -1;
    core->headphone = JACK_STATE_UNKNOWN;
}

uint32_t core_now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint32_t)((uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u);
}

void core_set_hooks(PlayerCore *core, const PlayerCoreHooks *hooks) {
    if (!core) return;
    if (hooks) core->hooks = *hooks;
    else memset(&core->hooks, 0, sizeof(core->hooks));
}
