/* Host integration test for the audio engine v2.
 *
 *   make audio-test
 *   ./audio_test
 *
 * Uses SDL's disk driver so no sound card is required.  It writes short WAVs
 * into a temp directory and checks same-spec gapless, pause/resume, precise
 * seek, paused seek, cross-spec auto-next, 16/24-bit source detection, the
 * int32->S16/S24 packing helpers, and the writer-side visualizer tap.
 */
#define _GNU_SOURCE
#include "daemon/audio/audio.h"
#include "daemon/audio/sample_convert.h"
#include "daemon/media/media.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int g_fail;

static void check(int ok, const char *what) {
    printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) g_fail = 1;
}

static void msleep(int ms) { usleep((useconds_t)ms * 1000); }

static void write_wav(const char *path, unsigned rate, double seconds, double freq) {
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); exit(2); }
    uint32_t n = (uint32_t)((double)rate * seconds);
    uint32_t data_bytes = n * 4;
    uint32_t riff = 36 + data_bytes;
    uint32_t fmt = 16;
    uint16_t pcm = 1, ch = 2, block = 4, bits = 16;
    uint32_t byte_rate = rate * 4;
    fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVE", 1, 4, f);
    fwrite("fmt ", 1, 4, f); fwrite(&fmt, 4, 1, f);
    fwrite(&pcm, 2, 1, f); fwrite(&ch, 2, 1, f);
    fwrite(&rate, 4, 1, f); fwrite(&byte_rate, 4, 1, f);
    fwrite(&block, 2, 1, f); fwrite(&bits, 2, 1, f);
    fwrite("data", 1, 4, f); fwrite(&data_bytes, 4, 1, f);
    for (uint32_t i = 0; i < n; i++) {
        int16_t v = (int16_t)(12000.0 * sin(2.0 * M_PI * freq * (double)i / (double)rate));
        fwrite(&v, 2, 1, f); fwrite(&v, 2, 1, f);
    }
    fclose(f);
}

/* 24-bit PCM WAV: 3-byte little-endian samples, the format the device's
 * 24-bit FLAC/ALAC/WAV library is expected to contain. */
static void write_wav24(const char *path, unsigned rate, double seconds, double freq) {
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); exit(2); }
    uint32_t n = (uint32_t)((double)rate * seconds);
    uint32_t data_bytes = n * 6;
    uint32_t riff = 36 + data_bytes;
    uint32_t fmt = 16;
    uint16_t pcm = 1, ch = 2, block = 6, bits = 24;
    uint32_t byte_rate = rate * 6;
    fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVE", 1, 4, f);
    fwrite("fmt ", 1, 4, f); fwrite(&fmt, 4, 1, f);
    fwrite(&pcm, 2, 1, f); fwrite(&ch, 2, 1, f);
    fwrite(&rate, 4, 1, f); fwrite(&byte_rate, 4, 1, f);
    fwrite(&block, 2, 1, f); fwrite(&bits, 2, 1, f);
    fwrite("data", 1, 4, f); fwrite(&data_bytes, 4, 1, f);
    for (uint32_t i = 0; i < n; i++) {
        int32_t v = (int32_t)(3000000.0 * sin(2.0 * M_PI * freq * (double)i / (double)rate));
        uint8_t b[3] = { (uint8_t)(v & 0xff), (uint8_t)((v >> 8) & 0xff),
                         (uint8_t)((v >> 16) & 0xff) };
        fwrite(b, 1, 3, f); fwrite(b, 1, 3, f);
    }
    fclose(f);
}

static int wait_change(char *path, int cap, int *auto_next) {
    for (int i = 0; i < 50; i++) {
        if (audio_take_track_change(path, cap)) return 1;
        if (audio_take_auto_next(path, cap)) {
            if (auto_next) *auto_next = 1;
            return 1;
        }
        msleep(100);
    }
    return 0;
}

int main(void) {
    /* A deadlock regression must fail the test, not hang CI forever. */
    alarm(90);
    char dir[] = "/tmp/musicos-audio-test-XXXXXX";
    if (!mkdtemp(dir)) { perror("mkdtemp"); return 2; }
    if (chdir(dir) != 0) { perror("chdir"); return 2; }
    setenv("SDL_AUDIODRIVER", "disk", 1);

    char a[512], b[512], c[512], d24[512];
    snprintf(a, sizeof(a), "%s/a44.wav", dir);
    snprintf(b, sizeof(b), "%s/b44.wav", dir);
    snprintf(c, sizeof(c), "%s/c48.wav", dir);
    snprintf(d24, sizeof(d24), "%s/d24.wav", dir);
    write_wav(a, 44100, 2.0, 440.0);
    write_wav(b, 44100, 2.0, 660.0);
    write_wav(c, 48000, 2.0, 880.0);
    write_wav24(d24, 44100, 1.0, 440.0);

    char p[512];

    printf("== same-spec gapless ==\n");
    check(audio_start(a) == 0, "start a44");
    audio_set_next(b);
    msleep(300);
    int got = wait_change(p, sizeof(p), NULL);
    check(got && strstr(p, "b44.wav") != NULL, "gapless switches to b44");
    check(audio_active() != 0, "gapless stream stays active");
    for (int i = 0; i < 60 && audio_active(); i++) msleep(100);
    check(audio_take_eos() != 0, "eos after last track");
    audio_stop();

    printf("== pause/resume ==\n");
    check(audio_start(a) == 0, "start a44");
    msleep(500);
    audio_pause();
    msleep(200);
    double p1 = audio_position_seconds();
    msleep(600);
    double p2 = audio_position_seconds();
    check(audio_paused() != 0, "paused state");
    check(fabs(p2 - p1) < 0.02, "position frozen while paused");
    audio_resume();
    msleep(500);
    double p3 = audio_position_seconds();
    check(audio_playing() != 0, "playing after resume");
    check(p3 > p2 + 0.20, "position advances after resume");
    audio_stop();

    printf("== seek ==\n");
    check(audio_start(a) == 0, "start a44");
    msleep(300);
    audio_seek(1.0);
    msleep(700);
    double sp = audio_position_seconds();
    check(sp >= 1.0 && sp < 2.0, "seek lands near 1.0 s and advances");
    audio_stop();

    printf("== paused seek ==\n");
    check(audio_start(a) == 0, "start a44");
    msleep(300);
    audio_pause();
    msleep(100);
    audio_seek(1.0);
    msleep(100);
    check(fabs(audio_position_seconds() - 1.0) < 0.05, "paused seek shows target");
    audio_resume();
    msleep(500);
    check(audio_position_seconds() > 1.20, "paused seek resumes at target");
    audio_stop();

    printf("== stop safety ==\n");
    check(audio_start(a) == 0, "start a44");
    msleep(200);
    audio_pause();
    msleep(50);
    audio_stop();
    check(audio_active() == 0, "stop while paused");
    check(audio_start(a) == 0, "start a44");
    msleep(200);
    audio_seek(1.0);
    msleep(20);
    audio_stop();
    check(audio_active() == 0, "stop during seek");

    printf("== seek after decoder EOF ==\n");
    check(audio_start(d24) == 0, "start 1 s file");
    /* The decoder drains the whole 1 s file into the FIFO immediately and
     * exits; the writer is still playing it.  A seek in this window used to
     * post dec_seek_req to a dead decoder and wait forever. */
    msleep(300);
    check(audio_active() != 0, "writer still draining at EOF");
    check(audio_seek(0.5) == 0, "seek after EOF is accepted");
    msleep(250);
    double ep = audio_position_seconds();
    /* The SDL disk driver consumes as fast as it can, so don't assert
     * audio_active() here; the regression is the old writer waiting forever
     * for seek_done from an exited decoder.  Position proves a new decode
     * session actually started near 0.5 s. */
    check(ep >= 0.4 && ep < 1.1, "seek after EOF lands near 0.5 s");
    audio_stop();

    printf("== visualizer tap ==\n");
    check(audio_start(a) == 0, "start a44");
    /* 780 ms crosses the 32768-frame tap wrap at 44.1 kHz; the old code used
     * the wrapped write index as the fill count and returned stale frames. */
    msleep(780);
    int16_t tap[4096 * 2];
    int tap_rate = 0, tap_ch = 0;
    int tap_n = audio_read_pcm_stereo(tap, 4096, &tap_rate, &tap_ch);
    check(tap_n >= 4000, "tap keeps a full window across the ring wrap");
    check(tap_rate == 44100, "tap reports the stream rate");
    check(tap_ch == 2, "tap is stereo");
    int tap_nonzero = 0;
    for (int i = 0; i < tap_n * 2; i++)
        if (tap[i] != 0) { tap_nonzero = 1; break; }
    check(tap_nonzero, "tap carries non-silent PCM");
    msleep(200);
    int16_t tap2[4096 * 2];
    int tap2_n = audio_read_pcm_stereo(tap2, 4096, &tap_rate, &tap_ch);
    int moved = 0;
    int cmp_n = tap_n < tap2_n ? tap_n : tap2_n;
    for (int i = 0; i < cmp_n * 2; i++)
        if (tap[i] != tap2[i]) { moved = 1; break; }
    check(tap2_n > 0 && moved, "tap window advances with playback");
    audio_stop();
    check(audio_read_pcm_stereo(tap, 4096, &tap_rate, &tap_ch) == 0,
          "tap clears on stop");

    printf("== cross-spec auto-next ==\n");
    check(audio_start(a) == 0, "start a44");
    audio_set_next(c);
    int auto_next = 0;
    got = wait_change(p, sizeof(p), &auto_next);
    check(got && auto_next && strstr(p, "c48.wav") != NULL,
          "cross-spec asks for a new PCM");
    check(audio_active() == 0, "cross-spec stream stopped before restart");
    if (got) {
        check(audio_start(p) == 0, "start c48");
        msleep(400);
        check(audio_active() != 0, "c48 stream active");
    }
    audio_stop();

    printf("== bit depth ==\n");
    check(audio_start(d24) == 0, "start 24-bit wav");
    check(audio_source_bit_depth() == 24, "24-bit source detected");
    msleep(300);
    check(audio_playing() != 0, "24-bit stream playing");
    check(audio_output_bit_depth() == 32, "host S32 output container");
    audio_stop();
    check(audio_start(a) == 0, "start 16-bit wav");
    check(audio_source_bit_depth() == 16, "16-bit source detected");
    audio_stop();
    check(audio_s32_to_s16(0x12340000) == 0x1234, "pack s32->s16 exact");
    check(audio_s32_to_s24(0x12345600) == 0x123456, "pack s32->s24 exact");
    check(audio_s32_to_s16(0x7fffffff) == 32767, "clip s16 high");
    check(audio_s32_to_s16((int32_t)0x80000000u) == -32768, "clip s16 low");
    check(audio_s32_to_s24(0x7fffffff) == 8388607, "clip s24 high");
    check(audio_s32_to_s24((int32_t)0x80000000u) == -8388608, "clip s24 low");

    /* 24-bit samples must arrive left-justified in int32, not truncated to a
     * 16-bit-looking value: the test WAV peaks at 3,000,000 of 8,388,607. */
    MediaDecoder *dec = media_decode_open(d24, 0);
    check(dec != NULL, "open 24-bit decoder");
    if (dec) {
        int32_t pcm[2048];
        int n = dec->read(dec, pcm, 1024);
        int64_t peak = 0;
        for (int i = 0; i < n * 2; i++) {
            int64_t v = pcm[i] < 0 ? -(int64_t)pcm[i] : pcm[i];
            if (v > peak) peak = v;
        }
        check(dec->bits == 24, "decoder reports 24-bit");
        check(n > 0 && peak > 700000000 && peak < 850000000,
              "24-bit samples left-justified to 32-bit scale");
        dec->close(dec);
    }

    /* High-gain safety step: both jacks have two gain tables (4.4 mm
     * btl_50/btl_100, 3.5 mm se_lg/se_hg) and an unplugged player follows the
     * 3.5 mm answer, so the switch always changes the level and the volume is
     * always halved. */
    printf("== high gain level change ==\n");
    {
        char ports[512];
        snprintf(ports, sizeof(ports), "%s/ports.txt", dir);
        FILE *f = fopen(ports, "w");
        if (f) {
            fputs("1 0\n", f); /* 3.5 mm seated, no 4.4 mm */
            fclose(f);
            setenv("MUSICOS_JACK_PORTS_FILE", ports, 1);
            check(audio_high_gain_changes_level() == 1,
                  "high gain on 3.5mm changes the gain");
            f = fopen(ports, "w");
            if (f) {
                fputs("0 1\n", f); /* 4.4 mm seated */
                fclose(f);
            }
            check(audio_high_gain_changes_level() == 1,
                  "high gain on 4.4mm changes the gain");
            f = fopen(ports, "w");
            if (f) {
                fputs("0 0\n", f); /* nothing plugged */
                fclose(f);
            }
            check(audio_high_gain_changes_level() == 1,
                  "high gain with no jack still halves");
            unsetenv("MUSICOS_JACK_PORTS_FILE");
            unlink(ports);
        } else {
            check(0, "write virtual jack ports file");
        }
    }

    printf("%s\n", g_fail ? "AUDIO TEST FAILED" : "AUDIO TEST PASSED");
    unlink("sdlaudio.raw");
    unlink(a);
    unlink(b);
    unlink(c);
    unlink(d24);
    chdir("/");
    rmdir(dir);
    return g_fail ? 1 : 0;
}
