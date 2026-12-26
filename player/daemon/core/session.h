/* session.h - playback session persistence.
 *
 * Saved: the current track, its position, the play mode, and the queue that
 * track came from - source (album/artist/folder/m3u) plus the shuffle pass
 * (seed, anchor placement, anchor track) so a whole-library random queue comes
 * back in the same order without storing the permutation (ADR-0081).
 *
 * Not saved: the queue's current scroll page, the "playing" flag (restore is
 * always paused) and the shuffled order itself, which is replayed from the
 * seed.  A temporary playlist's base order is saved as paths, so it survives a
 * rescan; library indices are never written.
 *
 * Files: /opt3/musicOS/data/session.conf (switch), session.state (small, written on
 * every event and at most every 5 s while playing) and session.queue (written
 * only when the queue changes).
 */
#ifndef PLAYER_CORE_SESSION_H
#define PLAYER_CORE_SESSION_H

#include "daemon/core/player.h"

int  session_enabled_get(void);
int  session_enabled_set(int enabled);

/* Restore the saved track/position/mode/queue if enabled.  Returns 1 when a
 * valid session was applied, 2 when the saved track is not usable yet (SD not
 * mounted or the first scan still running; the 1 s poll retries), and 0 when
 * there is nothing to restore or the saved track is gone.  Playback is left
 * paused so resume starts at the saved position. */
int  session_restore(PlayerCore *core);

/* Retry a deferred restore.  Called from the 1 s tick; returns 1 when the
 * pending session was applied now. */
int  session_restore_poll(PlayerCore *core);

/* 1 while a deferred restore is waiting for its track.  The UI uses this to
 * avoid auto-selecting track 0 (and overwriting the saved state) during the
 * first scan. */
int  session_restore_pending(void);

/* Write the state (and the queue snapshot when it changed). */
void session_save(PlayerCore *core);

/* Called once per second: rewrite the state at most every 5 s.  The queue
 * snapshot is skipped unless PlayQueue.queue_epoch moved. */
void session_tick(PlayerCore *core);

#endif /* PLAYER_CORE_SESSION_H */
