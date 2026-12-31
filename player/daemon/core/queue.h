/* core/queue.h - the play queue: ordered library indices plus the shuffle
 * pass that produced them (ADR-0081, ADR-0098 Phase 1).
 *
 * The queue is domain state, not screen state: next/prev, gapless advance,
 * session restore and the playlist page all read and write the same
 * `PlayerCore.queue`.  Everything here is LVGL-free; a frontend only calls
 * these entry points and then reads the resulting state.
 *
 * Shuffle contract: `order[]` is always a pure function of
 * (base order, seed, anchor placement).  The session file stores that triple
 * instead of the permutation, so a whole-library queue replays exactly after a
 * reboot without writing every index on every change.
 */
#ifndef PLAYER_CORE_QUEUE_H
#define PLAYER_CORE_QUEUE_H

#include <stdint.h>

#include "daemon/core/player.h"

/* Rebuild the whole-library order after a scan: keep the existing (possibly
 * shuffled) order, drop ignored/removed tracks, append newly visible ones.
 * Bumps queue_epoch only when the visible order really moved. */
void core_queue_sync_library(PlayerCore *core);

/* Position of library index `song` in order[] (0 when it is not there). */
int core_queue_pos_of(const PlayerCore *core, int song);

/* The path the audio engine should queue after the current track (gapless
 * next).  NULL when there is no next track or the mode forbids one. */
const char *core_queue_next_path(PlayerCore *core);

/* Hand the next path to the engine (`audio_set_next`). */
void core_queue_arm_engine(PlayerCore *core);

/* Back to the whole library, ordered by library index; keeps the shuffle
 * mode by re-running a pass (the boot restore and the first scan both call
 * this while the mode is already random). */
void core_queue_reset(PlayerCore *core);

/* Shuffle `current` into the queue (keeping it at `current_pos`).  The first
 * pass of a shuffle snapshots the base order so leaving shuffle restores the
 * album/folder/m3u playlist instead of expanding to the whole library. */
void core_queue_shuffle_at(PlayerCore *core, int current, int current_pos);
void core_queue_shuffle(PlayerCore *core, int current_pos);

/* Leave shuffle: restore the base order saved by the first pass. */
void core_queue_unshuffle(PlayerCore *core);

/* Rebuild order[]/saved_order from a playback-session snapshot: `base` is the
 * queue's base order as library indices (ignored when `custom` == 0, where the
 * whole library is the base), `seed`/`swap`/`anchor` replay the shuffle pass,
 * and `current` is the track that should end up at order_pos.  Returns 1 when
 * the queue was replaced, 0 when there was nothing usable. */
int core_queue_restore(PlayerCore *core, const int *base, int base_count,
                       int custom, const char *label,
                       const QueueOrigin *origin,
                       uint32_t seed, int swap, int anchor, int current);

/* Replace the play queue with `count` library indices and start at
 * indices[start] (via core_play_index(), so the USB DAC / BT receiver
 * exclusivity check still applies).  The queue stays fixed until replaced or
 * reset; `label` names it in the queue view and may be NULL.  Returns 1 on
 * success, 0 when any index is out of range or start is not in the list. */
int core_queue_set(PlayerCore *core, const int *indices, int count, int start,
                   const char *label, const QueueOrigin *origin);

/* Same, but switch to 随机播放 first and pick a random first track: the whole
 * scope is permuted by the same pass, not the previous queue.  Same return
 * contract. */
int core_queue_set_shuffled(PlayerCore *core, const int *indices, int count,
                            const char *label, const QueueOrigin *origin);

#endif /* PLAYER_CORE_QUEUE_H */
