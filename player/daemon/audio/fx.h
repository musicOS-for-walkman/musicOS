/* daemon/audio/fx.h - Sound Effects: Vinyl Processor and DSEE HX.
 *
 * The effects are the Walkman's own code, run by a helper process per effect
 * (fx/musicos_fx.c).  fx.c owns the helpers; fx_stage.c places them in the
 * audio path:
 *
 *   decoder -> [DSEE HX, 44.1/48 -> 176.4/192 kHz] -> FIFO -> [Vinyl] -> output
 *
 * Only the headphone jacks are processed: not Bluetooth, AirPlay, the mix
 * session or the calibration tone.  With both effects off no sample is
 * touched and no helper runs.  A helper that fails or answers late is killed
 * and the music goes on without it.
 */
#ifndef PLAYER_AUDIO_FX_H
#define PLAYER_AUDIO_FX_H

#include <stddef.h>
#include <stdint.h>

typedef enum { FX_VINYL = 0, FX_DSEE, FX_COUNT } FxKind;

/* What the settings page shows next to a switch. */
typedef enum {
    FX_ST_OFF = 0,
    FX_ST_IDLE,         /* on; nothing is playing */
    FX_ST_ACTIVE,       /* on and processing the current track */
    FX_ST_FORMAT,       /* on, but this file's format is not processed */
    FX_ST_OUTPUT,       /* on, but this output is not processed */
    FX_ST_FAILED,       /* on, but Sony's code is missing or stopped */
} FxStatus;

/* ---- helper client (fx.c) -------------------------------------------- */

/* Start or stop a helper; returns at once. */
void fx_client_want(FxKind kind, int on);
/* 1 when ready.  Waits up to wait_ms while it is still starting. */
int  fx_client_ready(FxKind kind, int wait_ms);
int  fx_client_failed(FxKind kind);
/* Select type/mode and input rate, clearing the effect's memory. 0 = ok. */
int  fx_client_config(FxKind kind, int variant, int rate);
int  fx_client_reset(FxKind kind);
/* One block of fx_block_frames(rate) stereo frames; returns the frames
 * written to `out` (up to FX_MAX_FRAMES), or -1 after dropping the helper. */
int  fx_client_process(FxKind kind, const int32_t *in, int32_t *out);
/* Stop both and wait for them to exit (daemon shutdown). */
void fx_client_shutdown(void);

/* ---- settings and placement (fx_stage.c) ------------------------------ */

/* Start or stop the helpers to match the saved switches; call at startup and
 * after a change that does not reopen the track. */
void audio_fx_apply(void);
/* DSEE HX changes the stream's sample rate, so a change reopens the current
 * track where it is (a short gap). */
void audio_fx_dsee_changed(void);
FxStatus audio_fx_status(FxKind kind);

/* Stream start, before the FIFO exists: how many output frames DSEE HX will
 * make of one source frame.  1 = not processed. */
int  dsee_stage_open(int rate, int channels, int local);
/* Decoder thread.  push takes any number of frames; whole blocks go to the
 * FIFO and the rest waits for the next call, across gapless track changes. */
int  dsee_stage_push(const int32_t *pcm, size_t frames, int hw);
size_t dsee_stage_pending(void);    /* waiting, in output frames */
void dsee_stage_seek(void);
void dsee_stage_finish(int hw);

/* Writer thread.  The block Vinyl wants for this stream, 0 = not processed. */
int  vinyl_stage_block(int rate, int channels, int local);
/* In place; `pcm` must have room for the whole block. */
void vinyl_stage_run(int32_t *pcm, size_t frames, int block);

#endif /* PLAYER_AUDIO_FX_H */
