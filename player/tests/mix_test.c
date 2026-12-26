/* mix_test.c - stage-1 mix session tests (ADR-0091).
 *
 *   make mix-test && ./mix_test
 *
 * Covers the stage-1 acceptance points at module level:
 *   1. the mixer works standalone with only an external source (no local
 *      track at all);
 *   2. a local source stopping and restarting never closes/reopens the
 *      shared output;
 *   3. sum math: Q20 gains and saturation (white-box via sum_chunk);
 *   4. mix_source_flush() cancels a blocked feed (seek/switch semantics);
 *   5. an output-open failure leaves the previous owner untouched
 *      (handover rollback at the ops seam).
 */
#define _GNU_SOURCE
#include "daemon/audio/mix.c"   /* white-box: sum_chunk() is exercised directly */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int failures;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

/* ---------------- fake output ops ---------------- */
#define CAP_FRAMES 65536
static pthread_mutex_t f_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t f_cv = PTHREAD_COND_INITIALIZER;
static int32_t f_buf[CAP_FRAMES * 2];
static size_t f_n;
static int f_open, f_close, f_start;
static int f_open_fail;
static int f_hold;           /* block in fake_write (deterministic backpressure) */

static int fake_open(OutputSpec *spec) {
    (void)spec;
    pthread_mutex_lock(&f_mu);
    int fail = f_open_fail;
    if (!fail) f_open++;
    pthread_mutex_unlock(&f_mu);
    return fail ? -1 : 0;
}
static void fake_close(int drain) {
    (void)drain;
    pthread_mutex_lock(&f_mu);
    f_close++;
    pthread_mutex_unlock(&f_mu);
}
static int fake_prepare(void) { return 0; }
static int fake_start(void) {
    pthread_mutex_lock(&f_mu);
    f_start++;
    pthread_mutex_unlock(&f_mu);
    return 0;
}
static int fake_drop(void) {
    pthread_mutex_lock(&f_mu);
    f_n = 0;
    pthread_mutex_unlock(&f_mu);
    return 0;
}
static int fake_pause(int enable) { (void)enable; return 0; }
static ssize_t fake_write(const int32_t *buf, size_t frames) {
    pthread_mutex_lock(&f_mu);
    while (f_hold) pthread_cond_wait(&f_cv, &f_mu);
    size_t n = frames;
    if (f_n + n > CAP_FRAMES) n = CAP_FRAMES - f_n;
    memcpy(&f_buf[f_n * 2], buf, n * 2 * sizeof(int32_t));
    f_n += n;
    pthread_mutex_unlock(&f_mu);
    return (ssize_t)n;
}
static long fake_delay(void) { return 0; }
static int fake_zero(void) { return 0; }
static void fake_noop(void) {}
static void fake_noop_i(int v) { (void)v; }
static void fake_noop_ii(int a, int b) { (void)a; (void)b; }
static long fake_xruns(void) { return 0; }

const AudioOutputOps audio_out_ops = {
    .open = fake_open,
    .close = fake_close,
    .prepare = fake_prepare,
    .start = fake_start,
    .drop = fake_drop,
    .pause = fake_pause,
    .write = fake_write,
    .delay_frames = fake_delay,
    .device_settable = fake_zero,
    .volume_table_ready = fake_zero,
    .hw_volume_set = fake_noop_ii,
    .hw_volume_raw_set = fake_noop_i,
    .mixer_prepare = fake_noop_i,
    .refresh_mixer = fake_noop,
    .xruns = fake_xruns,
};

/* ---------------- helpers ---------------- */
static size_t captured(void) {
    pthread_mutex_lock(&f_mu);
    size_t n = f_n;
    pthread_mutex_unlock(&f_mu);
    return n;
}

static int wait_capture(size_t n, int timeout_ms) {
    for (int i = 0; i < timeout_ms / 5; i++) {
        if (captured() >= n) return 0;
        usleep(5000);
    }
    return -1;
}

static void capture_reset(void) {
    pthread_mutex_lock(&f_mu);
    f_n = 0;
    pthread_mutex_unlock(&f_mu);
}

static int32_t captured_at(size_t i) {
    pthread_mutex_lock(&f_mu);
    int32_t v = (i < f_n) ? f_buf[i * 2] : 0;
    pthread_mutex_unlock(&f_mu);
    return v;
}

typedef struct {
    MixSource src;
    size_t frames;
    int rc;
} FeedJob;

/* Repeating feeder for the concurrency case: tiny chunks, many calls, so a
 * flush lands in the middle of a resample. */
typedef struct { volatile int *stop; int rc; int calls; } LoopJob;

static void *feed_loop_thread(void *arg) {
    LoopJob *j = arg;
    int32_t pcm[512 * 2];
    for (int i = 0; i < 512; i++) pcm[i * 2] = pcm[i * 2 + 1] = i;
    while (!*j->stop) {
        int rc = mix_feed(MIX_SRC_LOCAL, pcm, 512);
        j->calls++;
        if (rc < 0) { j->rc = rc; break; }   /* -2 = flushed, -1 = gone */
    }
    return NULL;
}

static void *feed_thread(void *arg) {
    FeedJob *j = arg;
    int32_t *pcm = (int32_t *)calloc(j->frames * 2, sizeof(int32_t));
    j->rc = mix_feed(j->src, pcm, j->frames);
    free(pcm);
    return NULL;
}

int main(void) {
    OutputSpec spec = { .rate = 48000, .channels = 2, .bits = 32 };

    /* --- 1. standalone: mixer runs with only an external source --------- */
    CHECK(mix_open(&spec) == 0);
    CHECK(mix_is_open() == 1);
    {
        int32_t pcm[200 * 2];
        for (int i = 0; i < 200; i++) { pcm[i * 2] = pcm[i * 2 + 1] = 1000 + i; }
        capture_reset();
        CHECK(mix_feed(MIX_SRC_EXTERNAL, pcm, 200) == 200);
        CHECK(wait_capture(200, 2000) == 0);
        CHECK(captured_at(0) == 1000);
        CHECK(captured_at(199) == 1199);
        pthread_mutex_lock(&f_mu);
        CHECK(f_open == 1 && f_close == 0 && f_start >= 1);
        pthread_mutex_unlock(&f_mu);
    }

    /* --- 2. local stop/restart keeps the shared output open ------------- */
    {
        int32_t pcm[200 * 2];
        memset(pcm, 0, sizeof(pcm));
        capture_reset();
        CHECK(mix_feed(MIX_SRC_LOCAL, pcm, 200) == 200);
        CHECK(wait_capture(200, 2000) == 0);
        usleep(50000);                       /* local "stopped" */
        capture_reset();
        CHECK(mix_feed(MIX_SRC_LOCAL, pcm, 200) == 200);   /* "restart" */
        CHECK(wait_capture(200, 2000) == 0);
        pthread_mutex_lock(&f_mu);
        CHECK(f_open == 1 && f_close == 0);  /* never reopened/closed */
        pthread_mutex_unlock(&f_mu);
        CHECK(mix_is_open() == 1);
    }

    /* --- 3. sum math: Q20 gains and saturation (white-box) ------------- */
    /* Stereo session: 4 samples = 2 frames per source. */
    mix_source_flush(MIX_SRC_LOCAL);
    mix_source_flush(MIX_SRC_EXTERNAL);
    {
        pthread_mutex_lock(&g_mu);
        MixSourceRing *l = &g_src[MIX_SRC_LOCAL];
        MixSourceRing *e = &g_src[MIX_SRC_EXTERNAL];
        l->gain_q20 = MIX_UNITY_Q20 / 2;     /* x0.5 */
        e->gain_q20 = MIX_UNITY_Q20;
        int32_t lin[4] = { 2000, 2000, INT32_MAX, INT32_MIN };
        int32_t ein[4] = { 1000, -1000, INT32_MAX, INT32_MIN };
        ring_push(l, lin, 2);
        ring_push(e, ein, 2);
        size_t take[MIX_SRC_COUNT] = { 2, 2 };
        int32_t out[4];
        sum_chunk(out, take, 2);
        CHECK(out[0] == 2000);               /* 2000*0.5 + 1000 */
        CHECK(out[1] == 0);                  /* 2000*0.5 - 1000 */
        CHECK(out[2] == INT32_MAX);          /* saturating add */
        CHECK(out[3] == INT32_MIN);
        /* Review r3 P2: metering must be symmetric at both full-scale edges.
         * |INT32_MIN| narrowed through int32 used to wrap negative and
         * report "silence". */
        CHECK(mix_level_out() >= 99);
        CHECK(mix_level_src(MIX_SRC_LOCAL) >= 89);      /* post x0.5 gain */
        CHECK(mix_level_src(MIX_SRC_EXTERNAL) >= 99);   /* full scale */
        CHECK(mix_clip_take() == 1);
        CHECK(mix_clip_take() == 0);         /* latch is one-shot */
        pthread_mutex_unlock(&g_mu);
    }
    mix_source_flush(MIX_SRC_LOCAL);
    mix_source_flush(MIX_SRC_EXTERNAL);

    /* --- 4. flush cancels a blocked feed ------------------------------- */
    {
        pthread_mutex_lock(&f_mu);
        f_hold = 1;                          /* mixer blocks in write */
        pthread_mutex_unlock(&f_mu);
        FeedJob job = { MIX_SRC_LOCAL, 20000, 0 };
        pthread_t th;
        CHECK(pthread_create(&th, NULL, feed_thread, &job) == 0);
        usleep(200000);                      /* ring fills; feed blocks */
        mix_source_flush(MIX_SRC_LOCAL);
        pthread_join(th, NULL);
        CHECK(job.rc == -2);                 /* cancelled, not an error */
        CHECK(mix_source_delay(MIX_SRC_LOCAL) == 0);
        pthread_mutex_lock(&f_mu);
        f_hold = 0;
        pthread_cond_broadcast(&f_cv);
        pthread_mutex_unlock(&f_mu);
    }

    mix_close();
    {
        pthread_mutex_lock(&f_mu);
        CHECK(f_close == f_open);            /* balanced */
        pthread_mutex_unlock(&f_mu);
        CHECK(mix_is_open() == 0);
    }

    /* --- 6. D3 resampling: 24 kHz feed into a 48 kHz session ----------- */
    {
        OutputSpec s48 = { .rate = 48000, .channels = 2, .bits = 32 };
        CHECK(mix_open(&s48) == 0);
        CHECK(mix_source_config(MIX_SRC_EXTERNAL, 24000, 2) == 0);
        CHECK(mix_session_rate() == 48000);
        capture_reset();
        int32_t pcm[2400 * 2];
        for (int i = 0; i < 2400 * 2; i++) pcm[i] = 1 << 20;
        CHECK(mix_feed(MIX_SRC_EXTERNAL, pcm, 2400) == 2400);
        /* ~2x out, minus the resampler's warm-up; never blocks. */
        CHECK(wait_capture(4400, 3000) == 0);
        CHECK(captured_at(2000) == (1 << 20));   /* DC preserved, gain unity */
        mix_source_flush(MIX_SRC_EXTERNAL);

        /* --- 7. realtime source bounds latency instead of blocking ----- */
        pthread_mutex_lock(&f_mu);
        f_hold = 1;                              /* stall the mixer */
        pthread_mutex_unlock(&f_mu);
        int32_t *big = (int32_t *)calloc(50000 * 2, sizeof(int32_t));
        CHECK(big != NULL);
        if (big) {
            capture_reset();
            CHECK(mix_feed(MIX_SRC_EXTERNAL, big, 50000) == 50000); /* no block */
            CHECK(mix_source_delay(MIX_SRC_EXTERNAL) <= 50000);
            free(big);
        }
        pthread_mutex_lock(&f_mu);
        f_hold = 0;
        pthread_cond_broadcast(&f_cv);
        pthread_mutex_unlock(&f_mu);
        mix_source_flush(MIX_SRC_EXTERNAL);

        /* --- 8. live reconfiguration (track/host rate change) ---------- */
        capture_reset();
        CHECK(mix_source_config(MIX_SRC_LOCAL, 96000, 2) == 0);
        int32_t hi[960 * 2];
        for (int i = 0; i < 960 * 2; i++) hi[i] = 3 << 10;
        CHECK(mix_feed(MIX_SRC_LOCAL, hi, 960) == 960);
        CHECK(wait_capture(400, 3000) == 0);     /* 960@96k -> ~480 at 48k */
        CHECK(captured_at(100) == (3 << 10));    /* DC preserved */
        mix_source_flush(MIX_SRC_LOCAL);

        /* --- 8b. drain flushes the resampler tail (review r2 P2) ------ */
        capture_reset();
        CHECK(mix_source_config(MIX_SRC_LOCAL, 24000, 2) == 0);
        int32_t lo[1200 * 2];
        for (int i = 0; i < 1200 * 2; i++) lo[i] = 5 << 8;
        CHECK(mix_feed(MIX_SRC_LOCAL, lo, 1200) == 1200);
        CHECK(mix_source_drain(MIX_SRC_LOCAL, 3000) == 0);
        CHECK(mix_source_delay(MIX_SRC_LOCAL) == 0);
        {
            pthread_mutex_lock(&g_mu);
            int32_t tail[64 * 2];
            uint8_t *tp = (uint8_t *)tail;
            CHECK(g_src[MIX_SRC_LOCAL].swr != NULL);
            CHECK(swr_convert(g_src[MIX_SRC_LOCAL].swr, &tp, 64, NULL, 0) == 0);
            pthread_mutex_unlock(&g_mu);
        }

        /* --- 9. drift: an equal-rate external source still gets a
         * variable-ratio resampler (review P1-8), local never does ---- */
        mix_source_drift_enable(MIX_SRC_EXTERNAL, 0);
        CHECK(mix_source_config(MIX_SRC_EXTERNAL, 48000, 2) == 0); /* == session */
        pthread_mutex_lock(&g_mu);
        CHECK(g_src[MIX_SRC_EXTERNAL].swr == NULL);   /* straight copy */
        pthread_mutex_unlock(&g_mu);
        mix_source_drift_enable(MIX_SRC_EXTERNAL, 100);
        pthread_mutex_lock(&g_mu);
        CHECK(g_src[MIX_SRC_EXTERNAL].swr != NULL);   /* steerable ratio */
        pthread_mutex_unlock(&g_mu);
        mix_source_drift_enable(MIX_SRC_EXTERNAL, 0);
        mix_close();
    }

    /* --- 5. open failure: nothing to roll back, previous owner intact --- */
    {
        pthread_mutex_lock(&f_mu);
        int opens_before = f_open;
        f_open_fail = 1;
        pthread_mutex_unlock(&f_mu);
        CHECK(mix_open(&spec) == -1);
        CHECK(mix_is_open() == 0);
        pthread_mutex_lock(&f_mu);
        CHECK(f_open == opens_before);       /* failed open not counted */
        f_open_fail = 0;
        pthread_mutex_unlock(&f_mu);
        CHECK(mix_open(&spec) == 0);         /* retry succeeds */
        mix_close();
    }

    /* --- 10. concurrent feed + flush on a resampling source (F-01) -----
     * The resampler and its scratch belong to feed_mu.  Before the fix this
     * freed a SwrContext that another thread was inside swr_convert() with
     * (ASan SEGV in libswresample within ~50 ms), and a flush that took
     * feed_mu while a blocked feed held it deadlocked the session. */
    {
        OutputSpec s96 = { .rate = 96000, .channels = 2, .bits = 32 };
        CHECK(mix_open(&s96) == 0);
        CHECK(mix_source_config(MIX_SRC_LOCAL, 44100, 2) == 0);
        mix_source_drift_enable(MIX_SRC_LOCAL, 60);   /* swr + live ppm */

        /* 10a: hammer feed + flush with the mixer still draining (no block) */
        volatile int stop = 0;
        LoopJob job = { &stop, 0, 0 };
        pthread_t th;
        CHECK(pthread_create(&th, NULL, feed_loop_thread, &job) == 0);
        for (int i = 0; i < 400; i++) {
            mix_source_flush(MIX_SRC_LOCAL);
            if ((i % 32) == 0) usleep(200);
        }
        stop = 1;
        pthread_join(th, NULL);
        CHECK(job.calls > 0);

        /* 10b: same, but the mixer is stalled so the feed blocks on a full
         * ring while the flushes keep arriving - the deadlock trap. */
        pthread_mutex_lock(&f_mu);
        f_hold = 1;
        pthread_mutex_unlock(&f_mu);
        stop = 0;
        LoopJob job2 = { &stop, 0, 0 };
        CHECK(pthread_create(&th, NULL, feed_loop_thread, &job2) == 0);
        usleep(50000);                       /* let the ring fill + block */
        struct timespec t0, t1;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        for (int i = 0; i < 200; i++) {
            mix_source_flush(MIX_SRC_LOCAL);
            usleep(500);
        }
        clock_gettime(CLOCK_MONOTONIC, &t1);
        double ms = (double)(t1.tv_sec - t0.tv_sec) * 1000.0 +
                    (double)(t1.tv_nsec - t0.tv_nsec) / 1e6;
        CHECK(ms < 10000.0);                 /* no deadlock */
        stop = 1;
        pthread_mutex_lock(&f_mu);
        f_hold = 0;
        pthread_cond_broadcast(&f_cv);
        pthread_mutex_unlock(&f_mu);
        mix_source_flush(MIX_SRC_LOCAL);     /* wake the blocked feed */
        pthread_join(th, NULL);
        mix_source_drift_enable(MIX_SRC_LOCAL, 0);
        mix_close();
    }

    if (failures) return 1;
    printf("mix_test: PASS\n");
    return 0;
}
