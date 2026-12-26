/* volume_state.h - always-on output volume memory.
 *
 * The UI volume is 0..120, aligned with the CXD3778GF master-volume table.
 * It is part of the player's persistent state even when
 * "持久化播放状态" is off: it is a device preference, not a playback session.
 * The value lives in /opt3/musicOS/data/volume.conf and is written after a short
 * idle period so dragging the slider does not fsync on every pixel.
 */
#ifndef PLAYER_VOLUME_STATE_H
#define PLAYER_VOLUME_STATE_H

/* UI volume axis: 0..120, the same index as the DAC master-volume table. */
#define VOLUME_STATE_MAX 120

/* Default when no valid file exists.  This is the old 35% (0..100) mapped to
 * the raw axis: 35 * 120 / 100 = 42. */
#define VOLUME_STATE_DEFAULT 42

/* Volume-key step.  The old hard-coded step was 5; keep it as the default so
 * existing volume.conf files (which have no step= line) behave unchanged. */
#define VOLUME_STEP_DEFAULT 5
#define VOLUME_STEP_MIN 1
#define VOLUME_STEP_MAX 10

/* Load the saved value.  Returns 0..120, or -1 when the file is missing or
 * invalid (callers should then use VOLUME_STATE_DEFAULT).  The saved step is
 * loaded as a side effect; a missing step keeps VOLUME_STEP_DEFAULT.
 *
 * Older volume.conf files have no scale= line and store 0..100; they are
 * migrated once to the raw 0..120 axis and rewritten with scale=120. */
int  volume_state_load(void);

/* Current volume-key step, clamped to 1..10. */
int  volume_state_step(void);

/* Set and persist the step together with the current volume.  Returns 0 on
 * success, -1 when the file could not be written (the previous step is
 * kept so the UI and the persisted value stay consistent). */
int  volume_state_set_step(int step);

/* Record the latest UI value.  `volume_state_tick()` persists it after the
 * debounce window; equal values are ignored. */
void volume_state_note(int volume);

/* Called once per second from the UI tick: writes a dirty value after 1 s. */
void volume_state_tick(void);

/* Write a dirty value immediately (graceful exit/shutdown). */
void volume_state_flush(void);

#endif /* PLAYER_VOLUME_STATE_H */
