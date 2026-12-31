/* audio_engine.h - the audio engine's state in one object.
 *
 * audio.c used to keep ~50 file-scope statics: threads, the decoded FIFO, the
 * seek counters, the gapless boundary, the output spec.  They are one engine,
 * so they are one struct - which is also what makes it possible to split the
 * decoder and writer out of audio.c later (REF-08) without moving state.
 *
 * Private to the audio module: audio.c defines g_eng; the volume file and the
 * two output backends use it.
 */
#ifndef PLAYER_AUDIO_ENGINE_H
#define PLAYER_AUDIO_ENGINE_H

#include "daemon/audio/output.h"
#include "daemon/media/media.h"

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

#define FIFO_SECONDS 1
#define READ_FRAMES 2048
#define OUT_MAX_FRAMES 16384
#define WRITER_WAIT_MS 10

/* Calibration PCM trim: Q20 gain, unity = 1 << 20.  Q20 covers +12 dB
 * (about 4x) without overflowing the 32x32 -> 64 bit product. */
#define AUDIO_CAL_UNITY_Q20 (1 << 20)

/* Visualizer tap.  The writer publishes each chunk it takes from the FIFO for
 * output, so the UI sees roughly the current stream (ahead of the audible
 * output by the backend buffer) instead of the decoder's up-to-1 s read-ahead.
 * Stereo is kept even for mono sources. */
#define AUDIO_TAP_FRAMES 32768

typedef struct {
    pthread_t dec_thread;
    pthread_t wr_thread;
    pthread_mutex_t mu;
    pthread_cond_t cv;
    int started;
    int dec_started;
    int wr_started;
    volatile int run;
    int finished;
    int decode_done;
    MediaDecoder * dec;
    int rate;           /* engine/output rate (BT: negotiated codec rate) */
    int channels;       /* engine/output channels (BT: always 2) */
    int src_rate;       /* current source rate (BT resamples to `rate`) */
    int src_channels;   /* current source channels */
    int src_bits;       /* bit depth of the current source (16/24/32) */
    int dsp_ratio;      /* integer DSP upsampling ratio (1, 2, or 4) */
    int bt_rate;        /* negotiated A2DP codec rate requested by the UI */
    OutputSpec spec;
    char path[512];
    char next_path[512];
    char pcm_device[256];
    int bt_output;
    int airplay_output;
    size_t stream_written;
    size_t track_start_written;
    double track_start_sec;
    size_t writer_inflight;
    int writer_ready;   /* writer completed its one-time startup/open and is
                         * at the loop boundary (handover may close safely) */
    int writer_ops;     /* writer is inside an output/backend operation
                         * (open/close/drop/prepare/pause/write/start) */
    volatile int pause_req;
    int pause_applied;
    int pause_dropped;
    double pause_pos;
    int seek_req;
    int dec_seek_req;
    int seek_in_progress;
    int seek_while_paused;
    int need_start;
    int output_closing;
    unsigned seek_seq;
    unsigned seek_done;
    unsigned dec_seek_seq;
    double seek_sec;
    double seek_target;
    double seek_display_sec;
    double dec_seek_sec;
    int boundary_pending;
    size_t boundary_target;
    char boundary_path[512];
    char changed_path[512];
    int track_changed;
    char auto_path[512];
    int eos;
    int output_error;   /* writer/device failure: pause, do not advance */
    int mix_output;     /* ADR-0091: the mix session owns the device; the
                         * writer feeds MIX_SRC_LOCAL instead of the ops */
    int handover;       /* ADR-0091: output ownership is changing; the writer
                         * holds at a chunk boundary */
    int cal_active;     /* synthetic calibration tone is playing */
    int cal_gain_q20;   /* software trim used as the calibration ruler */
    int track_gain_q20; /* loudness-normalization PCM trim (BT/software path) */
    int auto_request;   /* decoder asks for a new PCM at EOF */
    int auto_pending;   /* writer drained and is ready for the caller */
    int32_t * fifo;     /* interleaved, full 32-bit scale */
    size_t fifo_cap;
    size_t fifo_rd;
    size_t fifo_wr;
    size_t fifo_count;
    pthread_mutex_t ring_mu;
    int16_t ring[AUDIO_TAP_FRAMES * 2];   /* interleaved L/R, 16-bit tap */
    int ring_n;                           /* write index in frames */
    int ring_count;                       /* valid frames (saturates at N) */
} AudioEngine;

extern AudioEngine g_eng;

/* ---- audio_decoder.c ------------------------------------------------- */
void *decoder_thread(void *arg);
int decoder_next_track(void);
int fifo_push(const int32_t *pcm, size_t frames, int channels, int hw);
void push_ring(const int32_t *pcm, size_t frames, int channels);
/* Forget the tap window; called on stop/seek so the visualizer cannot show
 * audio from the previous position. */
void audio_ring_clear(void);
void commit_boundary_locked(void);

/* ---- audio_writer.c -------------------------------------------------- */
void *writer_thread(void *arg);
long out_delay_frames(void);
/* Output-rate notification for the hardware EQ clock family (audio.c). */
void audio_notify_output_rate(int rate);

/* Volume state (audio_volume.c): the decoder applies software gain and the
 * writer decides whether hardware volume is in use. */
extern int g_volume;
/* Calibration DAC-table override (audio_volume.c). */
int audio_cal_ready(void);
int audio_cal_set_raw_step(int raw);
int audio_cal_raw_step(void);
extern int g_hw_volume;
extern int g_external;

#endif /* PLAYER_AUDIO_ENGINE_H */
