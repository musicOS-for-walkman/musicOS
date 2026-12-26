/* core/snapshot.h - serialize the player state as the control plane sees it.
 *
 * Used by both the socket server and the in-process (wasm) dispatcher, so the
 * two transports cannot drift. */
#ifndef PLAYER_CORE_SNAPSHOT_H
#define PLAYER_CORE_SNAPSHOT_H

#include "shared/wire/json.h"
#include "daemon/core/player.h"

void core_write_snapshot(PlayerCore *core, JsonWriter *w);

/* The sub-objects, for the event builders: {"playback":{...}} / {"queue":{...}}. */
void core_write_playback(PlayerCore *core, JsonWriter *w);
void core_write_queue(PlayerCore *core, JsonWriter *w);

/* "seq" | "shuffle" | "one" | "pause" - the same names the events use. */
const char *core_mode_name(int mode);

#endif /* PLAYER_CORE_SNAPSHOT_H */
