/* audio/internal.h - state shared inside the audio layer only.
 *
 * `audio/volume.c` owns these globals; `audio/audio.c` (and the engine code
 * that includes it) reads them to decide the gain of the stream it is about to
 * start.  They used to be declared with a bare `extern int g_volume;` in
 * audio.c, which made the coupling invisible to the compiler's dependency
 * graph and would have let a second translation unit re-declare them with a
 * different type (arch-check A9 now rejects that pattern).
 *
 * Nothing outside `player/audio/` may include this header: the rest of the
 * player goes through audio_set_volume()/audio_get_volume()/
 * audio_volume_snapshot() and the rest of audio.h.  This is not a public
 * interface.
 */
#ifndef PLAYER_AUDIO_INTERNAL_H
#define PLAYER_AUDIO_INTERNAL_H

/* User volume on the 0..120 DAC axis.  Written by audio_set_volume() under the
 * volume mutex, read by the engine when it programs the table. */
extern int g_volume;
/* 1 while the DAC table (not the PCM) carries the level for this route. */
extern int g_hw_volume;
/* 1 while an external stream (USB DAC / A2DP sink) is the one playing. */
extern int g_external;
/* 1 once the mix session has configured its sources. */
extern int g_mixer_ready;
/* Which table the codec currently holds: -1 unknown, else a cached index. */
extern int g_volume_table_state;

#endif /* PLAYER_AUDIO_INTERNAL_H */
