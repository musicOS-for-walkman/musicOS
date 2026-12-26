/* core/queue.c - see core/queue.h.
 *
 * Split out of ui/ui_playback.c (ADR-0098 Phase 1).  The bodies are the same
 * ones that used to run on the UI thread; the only change is that widget
 * refresh goes through the `hooks` binding instead of a direct call into
 * ui.c.
 */
#define _GNU_SOURCE
#include "daemon/core/queue.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "daemon/audio/audio.h"
#include "daemon/core/playback.h"
#include "daemon/core/session.h"
#include "daemon/core/queue_order.h"
#include "daemon/library/library.h"
#include "shared/log.h"
#include "web_media.h"

/* Order identity: a cheap FNV-1a hash over the displayed order, used by the
 * queue sync to decide whether anything actually moved. */
static uint32_t order_hash(const int *order, int n) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < n; i++) {
        h ^= (uint32_t)order[i];
        h *= 16777619u;
    }
    return h;
}

static void notify(PlayerCore *core, unsigned dirty) {
    if (core && core->hooks.changed) core->hooks.changed(core->hooks.ctx, dirty);
}

void core_queue_sync_library(PlayerCore *core) {
    if (!core) return;
    if (core->queue.order_custom) return;
    int n = library_count();
    int old_count = core->queue.order_count;
    uint32_t old_hash = order_hash(core->queue.order, old_count);
    unsigned char seen[LIBRARY_MAX_TRACKS];
    memset(seen, 0, sizeof(seen));
    int k = 0;
    /* Keep the existing (possibly shuffled) order, drop ignored entries, then
     * append tracks that became visible. */
    for (int i = 0; i < core->queue.order_count && k < LIBRARY_MAX_TRACKS; i++) {
        int idx = core->queue.order[i];
        if (idx < 0 || idx >= n || seen[idx]) continue;
        const LibraryTrack *t = library_get(idx);
        if (!t || t->ignored) continue;
        seen[idx] = 1;
        core->queue.order[k++] = idx;
    }
    for (int i = 0; i < n && k < LIBRARY_MAX_TRACKS; i++) {
        if (seen[i]) continue;
        const LibraryTrack *t = library_get(i);
        if (!t || t->ignored) continue;
        core->queue.order[k++] = i;
    }
    core->queue.order_count = k;
    if (k != old_count || order_hash(core->queue.order, k) != old_hash)
        core->queue.queue_epoch++;
}

int core_queue_pos_of(const PlayerCore *core, int song) {
    if (!core) return 0;
    for (int i = 0; i < core->queue.order_count; i++)
        if (core->queue.order[i] == song) return i;
    return 0;
}

/* The engine consumes this at EOF.  MODE_ONE repeats through the same gapless
 * path so repeat-one does not close/reopen the PCM. */
const char *core_queue_next_path(PlayerCore *core) {
    if (!core || core->queue.order_count <= 0) return NULL;
    if (core->playback.play_mode == MODE_PAUSE) return NULL;
    if (core->playback.play_mode == MODE_ONE)
        return core->meta.audio_file[0] ? core->meta.audio_file : NULL;
    int next = core->queue.order_pos + 1;
    if (next < 0 || next >= core->queue.order_count) return NULL;
    const LibraryTrack *t = library_get(core->queue.order[next]);
    return t ? t->path : NULL;
}

void core_queue_arm_engine(PlayerCore *core) {
    const char *next = core_queue_next_path(core);
    audio_set_next(next);
    if (next) web_media_prefetch(next);
}

void core_queue_reset(PlayerCore *core) {
    if (!core) return;
    core->queue.order_custom = 0;
    core->queue.order_label[0] = 0;
    core->queue.shuffled = 0;
    core->queue.saved_count = 0;
    core->queue.shuffle_seed = 0;
    core->queue.shuffle_swap = 0;
    core->queue.shuffle_anchor = -1;
    memset(&core->queue.origin, 0, sizeof(core->queue.origin));
    core->queue.order_count = 0;
    core_queue_sync_library(core);
    core->queue.order_pos = 0;
    for (int i = 0; i < core->queue.order_count; i++)
        if (core->queue.order[i] == core->playback.song) {
            core->queue.order_pos = i;
            break;
        }
    /* Shuffle outlives a queue rebuild.  The boot session restore rebuilds the
     * whole-library queue while the first scan is still running, and the scan
     * finishing calls this again; without the re-shuffle the mode stayed
     * "random" but next/prev walked the rebuilt order sequentially. */
    core->queue.queue_epoch++;
    if (core->playback.play_mode == MODE_SHUFFLE)
        core_queue_shuffle(core, 1);
}

void core_queue_shuffle_at(PlayerCore *core, int current, int current_pos) {
    if (!core) return;
    core_queue_sync_library(core);
    int n = core->queue.order_count;
    if (n <= 0) return;
    if (!core->queue.shuffled) {
        memcpy(core->queue.saved_order, core->queue.order,
               (size_t)n * sizeof(core->queue.saved_order[0]));
        core->queue.saved_count = n;
        core->queue.saved_custom = core->queue.order_custom;
        core->queue.shuffled = 1;
    }
    /* Base order of the pass: the whole library by index, or the temporary
     * playlist as it was before the first shuffle.  Rebuilding from the base
     * (instead of permuting the previous pass in place) keeps the result a
     * pure function of (base, seed, anchor), which the session file replays
     * after a reboot (ADR-0081). */
    if (!core->queue.order_custom) {
        for (int i = 0; i < n; i++) core->queue.order[i] = i;
    } else if (core->queue.saved_count == n) {
        memcpy(core->queue.order, core->queue.saved_order,
               (size_t)n * sizeof(core->queue.order[0]));
    }

    uint32_t seed = queue_order_new_seed();
    int row = queue_order_build(core->queue.order, core->queue.order, n, seed,
                                current_pos, current, current);
    core->queue.shuffle_seed = seed;
    core->queue.shuffle_swap = current_pos;
    core->queue.shuffle_anchor = current;
    core->queue.order_count = n;
    core->queue.order_pos = row < 0 ? 0 : row;
    core->queue.queue_epoch++;
    if (row < 0) {
        /* The current track is not in this queue (library changed under us).
         * Keep the shuffled order and start at its first row. */
        LOG_I("core", "playlist shuffled, current not in queue\n");
    } else {
        LOG_I("core", "playlist shuffled, current order_pos=%d seed=%u\n",
              core->queue.order_pos, seed);
    }
}

void core_queue_shuffle(PlayerCore *core, int current_pos) {
    if (!core) return;
    core_queue_shuffle_at(core, core->playback.song, current_pos);
}

void core_queue_unshuffle(PlayerCore *core) {
    if (!core) return;
    if (!core->queue.shuffled || core->queue.saved_count <= 0) {
        core_queue_reset(core);
        return;
    }
    int n = core->queue.saved_count;
    memcpy(core->queue.order, core->queue.saved_order,
           (size_t)n * sizeof(core->queue.order[0]));
    core->queue.order_count = n;
    core->queue.order_custom = core->queue.saved_custom;
    core->queue.shuffled = 0;
    core->queue.saved_count = 0;
    core->queue.order_pos = core_queue_pos_of(core, core->playback.song);
    core->queue.shuffle_seed = 0;
    core->queue.shuffle_swap = 0;
    core->queue.shuffle_anchor = -1;
    core->queue.queue_epoch++;
    LOG_I("core", "playlist unshuffled, order_pos=%d custom=%d\n",
          core->queue.order_pos, core->queue.order_custom);
}

int core_queue_restore(PlayerCore *core, const int *base, int base_count,
                       int custom, const char *label,
                       const QueueOrigin *origin,
                       uint32_t seed, int swap, int anchor, int current) {
    if (!core) return 0;
    int n = base_count;
    if (!custom) {
        /* The whole-library queue is shuffled from the library index order. */
        n = library_count();
        base = NULL;
    }
    if (n > LIBRARY_MAX_TRACKS) n = LIBRARY_MAX_TRACKS;
    if (n <= 0) return 0;
    if (custom && !base) return 0;

    int *tmp = malloc((size_t)n * sizeof(*tmp));
    if (!tmp) return 0;
    if (base) memcpy(tmp, base, (size_t)n * sizeof(*tmp));
    else for (int i = 0; i < n; i++) tmp[i] = i;

    if (seed) {
        /* saved_order is what "leave shuffle" restores later, so it has to be
         * the same base the pass was derived from. */
        memcpy(core->queue.saved_order, tmp, (size_t)n * sizeof(*tmp));
        core->queue.saved_count = n;
        core->queue.saved_custom = custom ? 1 : 0;
        core->queue.shuffled = 1;
    } else {
        core->queue.shuffled = 0;
        core->queue.saved_count = 0;
    }
    int row = queue_order_build(core->queue.order, tmp, n, seed, swap, anchor,
                                current);
    free(tmp);

    core->queue.order_count = n;
    core->queue.order_custom = custom ? 1 : 0;
    core->queue.shuffle_seed = seed;
    core->queue.shuffle_swap = seed ? swap : 0;
    core->queue.shuffle_anchor = seed ? anchor : -1;
    core->queue.order_label[0] = 0;
    if (label)
        snprintf(core->queue.order_label, sizeof(core->queue.order_label), "%s",
                 label);
    if (origin) core->queue.origin = *origin;
    else memset(&core->queue.origin, 0, sizeof(core->queue.origin));
    core->queue.order_pos = row < 0 ? 0 : row;
    core->queue.queue_epoch++;
    LOG_I("core", "queue restored custom=%d rows=%d shuffled=%d row=%d label=%s\n",
          custom ? 1 : 0, n, seed ? 1 : 0, core->queue.order_pos,
          core->queue.order_label);
    return 1;
}

int core_queue_set(PlayerCore *core, const int *indices, int count, int start,
                   const char *label, const QueueOrigin *origin) {
    if (!core || !indices || count <= 0 || count > LIBRARY_MAX_TRACKS) return 0;
    if (start < 0 || start >= count) return 0;
    int n = library_count();
    for (int i = 0; i < count; i++)
        if (indices[i] < 0 || indices[i] >= n) return 0;

    memcpy(core->queue.order, indices, (size_t)count * sizeof(indices[0]));
    core->queue.order_count = count;
    core->queue.order_custom = 1;
    core->queue.order_pos = start;
    core->queue.shuffled = 0;
    core->queue.saved_count = 0;
    core->queue.shuffle_seed = 0;
    core->queue.shuffle_swap = 0;
    core->queue.shuffle_anchor = -1;
    core->queue.queue_epoch++;
    snprintf(core->queue.order_label, sizeof(core->queue.order_label), "%s",
             label ? label : "");
    if (origin) core->queue.origin = *origin;
    else memset(&core->queue.origin, 0, sizeof(core->queue.origin));
    LOG_I("core", "queue set count=%d start=%d label=%s origin=%d\n",
          count, start, core->queue.order_label, core->queue.origin.kind);

    if (core->playback.play_mode == MODE_SHUFFLE)
        core_queue_shuffle_at(core, indices[start], 1);

    /* core_play_index() keeps the USB DAC / Bluetooth receiver exclusivity
     * check; core_select_index() would start a local stream underneath. */
    core_play_index(core, indices[start]);
    return 1;
}

int core_queue_set_shuffled(PlayerCore *core, const int *indices, int count,
                            const char *label, const QueueOrigin *origin) {
    if (!core || !indices || count <= 0 || count > LIBRARY_MAX_TRACKS) return 0;
    int old_mode = core->playback.play_mode;
    int start = rand() % count;
    /* core_queue_set() only re-shuffles when the mode is already random; set
     * it first so the first track is the random pick and the rest is a fresh
     * permutation of this scope (not the previous queue). */
    core->playback.play_mode = MODE_SHUFFLE;
    if (!core_queue_set(core, indices, count, start, label, origin)) {
        core->playback.play_mode = old_mode;
        return 0;
    }
    notify(core, CORE_DIRTY_MODE);
    session_save(core);
    LOG_I("core", "random queue set count=%d start=%d label=%s\n",
          count, start, label ? label : "");
    return 1;
}
