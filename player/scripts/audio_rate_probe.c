/* scripts/audio_rate_probe.c - device-side rate/continuity probe for the real
 * audio engine (audio/*.c + media.c + the ALSA output backend).
 *
 * Build:  make rate-probe
 * Run:    adb push audio_rate_probe /tmp/ && \
 *         adb shell 'LD_LIBRARY_PATH=/usr/lib /tmp/audio_rate_probe /tmp/test44.wav'
 *
 * A correct engine plays N seconds of a file in ~N seconds and the final
 * position equals the file duration.  A file that finishes early means samples
 * never reached ALSA - the original 44.1 kHz "plays fast" bug lost the tail of
 * chunks on non-blocking short writes and finished a 30 s file in 24 s.
 * Generate files with e.g.
 *   ffmpeg -f lavfi -i anullsrc=r=44100:cl=stereo -t 30 -c:a pcm_s16le test44.wav
 */
#include <stdlib.h>
#include "daemon/audio/audio.h"
#include "daemon/media/media.h"

#include <stdio.h>
#include <time.h>
#include <unistd.h>

/* media.c calls TagLib for tags; this probe only decodes. */
int taglib_probe(const char *path, MediaInfo *info) { (void)path; (void)info; return 0; }

static double now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

int main(int argc, char **argv) {
    double max_s = 600.0;
    if (argc < 2) {
        fprintf(stderr, "usage: %s FILE [PCM] [MAX_SEC]\n", argv[0]);
        return 2;
    }
    if (argc >= 4) {
        double v = strtod(argv[3], NULL);
        if (v > 0) max_s = v;
    }
    if (argc >= 3 && audio_set_pcm_device(argv[2]) != 0) {
        fprintf(stderr, "cannot select PCM %s\n", argv[2]);
        return 2;
    }

    MediaInfo info;
    if (media_probe(argv[1], &info) == 0)
        printf("file=%s rate=%d ch=%d dur=%d codec=%s\n",
               argv[1], info.rate, info.channels, info.duration, info.codec);

    if (audio_start(argv[1]) != 0) { printf("audio_start failed\n"); return 1; }
    printf("RESULT source_bits=%d output_bits=%d device=%s\n",
           audio_source_bit_depth(), audio_output_bit_depth(), audio_pcm_device());
    fflush(stdout);
    double t0 = now(), tprev = 0.0;
    while (audio_active()) {
        double t = now() - t0;
        if (t - tprev >= 1.0) {
            printf("wall=%.3f pos=%.3f\n", t, audio_position_seconds());
            fflush(stdout);
            tprev = t;
        }
        if (t > max_s) break;
        usleep(100000);
    }
    printf("RESULT wall_total=%.3f\n", now() - t0);
    printf("RESULT eos=%d final_pos=%.3f xruns=%u\n",
           audio_take_eos(), audio_position_seconds(), audio_xrun_count());
    audio_stop();
    return 0;
}
