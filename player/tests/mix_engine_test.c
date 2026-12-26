/* mix_engine_test.c - engine + mix session integration (ADR-0091 stage 3).
 *
 *   make mix-engine-test && ./mix_engine_test
 *
 * The first acceptance gate: with the mix session owning the output, local
 * pause / seek / stop / restart must not interrupt the external source - the
 * shared output keeps flowing through every local lifecycle event.
 */
#define _GNU_SOURCE
#include "daemon/audio/audio.h"
#include "daemon/audio/mix.h"

#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int failures;
#define check(c, msg) do { \
    if (!(c)) { printf("FAIL %s\n", msg); failures++; } \
    else printf("PASS %s\n", msg); \
} while (0)

static void msleep(int ms) { usleep((useconds_t)ms * 1000); }

static void write_wav(const char *path, unsigned rate, double seconds,
                      double freq) {
    const int ch = 2;
    int frames = (int)(seconds * (double)rate);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    uint32_t data = (uint32_t)frames * ch * 2;
    uint32_t riff = 36 + data;
    uint16_t u16; uint32_t u32;
    fwrite("RIFF", 1, 4, f); u32 = riff; fwrite(&u32, 4, 1, f);
    fwrite("WAVEfmt ", 1, 8, f); u32 = 16; fwrite(&u32, 4, 1, f);
    u16 = 1; fwrite(&u16, 2, 1, f); u16 = ch; fwrite(&u16, 2, 1, f);
    u32 = rate; fwrite(&u32, 4, 1, f);
    u32 = rate * ch * 2; fwrite(&u32, 4, 1, f);
    u16 = ch * 2; fwrite(&u16, 2, 1, f); u16 = 16; fwrite(&u16, 2, 1, f);
    fwrite("data", 1, 4, f); u32 = data; fwrite(&u32, 4, 1, f);
    double amp = 32767.0 * 0.1;
    for (int i = 0; i < frames; i++) {
        int16_t v = (int16_t)lrint(amp * sin(2.0 * M_PI * freq * i / rate));
        int16_t pair[2] = { v, v };
        fwrite(pair, 2, 2, f);
    }
    fclose(f);
}

typedef struct {
    volatile int run;
    volatile long fed;
    volatile int errors;
} FeedState;

static void *feed_thread(void *arg) {
    FeedState *st = arg;
    int32_t buf[480 * 2];
    for (int i = 0; i < 480; i++) buf[i * 2] = buf[i * 2 + 1] = (int32_t)(i * 37);
    while (st->run) {
        int rc = mix_feed(MIX_SRC_EXTERNAL, buf, 480);
        if (rc < 0) {
            if (rc != -2) st->errors++;
            continue;
        }
        st->fed += rc;
        usleep(10000);   /* ~realtime pacing: 10 ms chunks */
    }
    return NULL;
}

int main(void) {
    char dir[] = "/tmp/musicos-mix-engine-XXXXXX";
    if (!mkdtemp(dir)) { perror("mkdtemp"); return 2; }
    if (chdir(dir) != 0) { perror("chdir"); return 2; }
    setenv("SDL_AUDIODRIVER", "disk", 1);
    char wav[512];
    snprintf(wav, sizeof(wav), "%s/tone.wav", dir);
    write_wav(wav, 48000, 20.0, 440.0);

    /* Local playback starts first; the mix session then takes over the
     * device mid-playback (the handover transaction) and the writer becomes
     * a source instead of stopping. */
    check(audio_start(wav) == 0, "local playback starts");
    msleep(150);
    OutputSpec spec = { .rate = 48000, .channels = 2, .bits = 32 };
    check(audio_mix_enter(&spec) == 0, "handover to mix session");
    check(audio_mix_active() != 0, "mix session owns the output");
    check(audio_active() != 0, "local playback survives the handover");

    FeedState st = { 1, 0, 0 };
    pthread_t th;
    if (pthread_create(&th, NULL, feed_thread, &st) != 0) {
        printf("FAIL feed thread\n");
        return 1;
    }

    /* 1. baseline: external feeds while local plays */
    msleep(400);
    long f0 = st.fed;
    check(f0 > 0, "external feeds alongside local playback");

    /* 2. local pause must not stop the external source */
    audio_pause();
    msleep(400);
    check(st.fed > f0, "external keeps flowing while local is paused");

    /* 3. a seek flushes only the local source */
    audio_resume();
    long f1 = st.fed;
    audio_seek(4.0);
    msleep(400);
    check(st.fed > f1, "external keeps flowing across a local seek");

    /* 4. THE gate: local stop/restart with the external source running */
    audio_stop();
    long f2 = st.fed;
    msleep(400);
    check(st.fed > f2, "external keeps flowing with local stopped");
    check(audio_mix_active() != 0,
          "local stop does not close the shared output");
    check(audio_start(wav) == 0, "local restarts into the mix session");
    long f3 = st.fed;
    msleep(400);
    check(st.fed > f3, "external keeps flowing across a local restart");
    check(st.errors == 0, "no feed errors throughout");

    st.run = 0;
    pthread_join(th, NULL);
    check(st.errors == 0, "feed thread clean");

    audio_stop();
    check(audio_mix_exit() == 0, "handover back");
    check(audio_mix_active() == 0, "session closed");
    check(mix_xruns() == 0, "no output xruns during the run");

    /* Regression: handover requested immediately after a local start, before
     * the writer thread has finished its one-time startup open, must wait for
     * that startup and block all writer output ops while mix owns the PCM. */
    int rapid_ok = 1;
    for (int i = 0; i < 20 && rapid_ok; i++) {
        if (audio_start(wav) != 0) { rapid_ok = 0; break; }
        OutputSpec rs = { .rate = 48000, .channels = 2, .bits = 32 };
        if (audio_mix_enter(&rs) != 0) { rapid_ok = 0; break; }
        if (audio_mix_exit() != 0) { rapid_ok = 0; break; }
        audio_stop();
    }
    audio_stop();
    check(rapid_ok, "immediate start->mix handover startup race is serialized");

    unlink(wav);
    rmdir(dir);
    if (failures) return 1;
    printf("mix_engine_test: PASS\n");
    return 0;
}
