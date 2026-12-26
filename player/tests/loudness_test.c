/* loudness_test.c - lazy worker + DB end-to-end on synthetic wavs.
 *
 * Covers the AUD-04 regressions:
 *   A. a same-second replacement must miss the cache and re-measure
 *      (version key = mtime sec+nsec + size, not second mtime alone);
 *   B. requests while a task is measuring must not schedule a duplicate
 *      decode (in-flight dedup);
 *   C. replacing the file mid-measurement discards the stale result and
 *      requeues - the callback reports the new file's LUFS and the old
 *      result is never bound to the new version.
 */
#define _GNU_SOURCE
#include "daemon/audio/loudness.h"
#include "daemon/audio/loudness_calc.h"
#include "daemon/media/media.h"

#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

static int failures;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

static volatile int ready_count;
static char ready_path[512];
static double ready_lufs;

static void ready_cb(const char *path, double lufs) {
    snprintf(ready_path, sizeof(ready_path), "%s", path);
    ready_lufs = lufs;
    ready_count++;
}

static int wait_ready(int from, int timeout_ms) {
    for (int i = 0; i < timeout_ms / 10; i++) {
        if (ready_count > from) return 0;
        usleep(10000);
    }
    return -1;
}

static int write_wav(const char *path, double seconds, double db) {
    const int rate = 48000, ch = 2;
    int frames = (int)(seconds * rate);
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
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
    double amp = 32767.0 * pow(10.0, db / 20.0);
    for (int i = 0; i < frames; i++) {
        int16_t v = (int16_t)lrint(amp * sin(2.0 * M_PI * 1000.0 * i / rate));
        int16_t pair[2] = { v, v };
        fwrite(pair, 2, 2, f);
    }
    fclose(f);
    return 0;
}

/* Atomic replacement: build next to the target and rename(), so the file
 * version flips exactly once and readers never see a half-written file. */
static int replace_wav(const char *path, double seconds, double db) {
    char tmp[600];
    snprintf(tmp, sizeof(tmp), "%s.new", path);
    if (write_wav(tmp, seconds, db) != 0) return -1;
    return rename(tmp, path);
}

int main(void) {
    char tmpl[] = "/tmp/musicos-loudness-test-XXXXXX";
    char *dir = mkdtemp(tmpl);
    CHECK(dir != NULL);
    if (!dir) return 1;
    setenv("MUSICOS_DB_PATH", dir, 1);
    char wav[600], wav2[600], wav3[600];
    snprintf(wav, sizeof(wav), "%s/tone.wav", dir);
    snprintf(wav2, sizeof(wav2), "%s/long.wav", dir);
    snprintf(wav3, sizeof(wav3), "%s/hot.wav", dir);
    CHECK(write_wav(wav, 3.0, -20.0) == 0);

    loudness_set_ready_cb(ready_cb);
    loudness_init();

    /* --- 0. basic end-to-end: measure, callback, cache hit ------------- */
    CHECK(loudness_request(wav) == 0);
    CHECK(wait_ready(0, 10000) == 0);
    printf("worker: %.2f LUFS path=%s\n", ready_lufs, ready_path);
    CHECK(strcmp(ready_path, wav) == 0);
    CHECK(fabs(ready_lufs - (-20.0)) < 0.3);
    double lufs = 0.0;
    CHECK(loudness_lookup(wav, &lufs) == 0);
    CHECK(fabs(lufs - (-20.0)) < 0.3);

    /* --- A. same-second replacement must miss the cache ---------------- */
    long m0 = loudness_measure_count();
    struct stat st;
    CHECK(stat(wav, &st) == 0);
    long long old_sec = (long long)st.st_mtim.tv_sec;
    /* Different size AND level; mtime forced back into the same second as
     * the cached entry.  The old second-granularity key would hit here. */
    CHECK(replace_wav(wav, 3.5, -10.0) == 0);
    struct timeval tv[2];
    tv[0].tv_sec = (time_t)old_sec; tv[0].tv_usec = 123456;
    tv[1] = tv[0];
    CHECK(utimes(wav, tv) == 0);
    lufs = 0.0;
    CHECK(loudness_lookup(wav, &lufs) != 0);   /* must miss: size/nsec differ */
    int r0 = ready_count;
    CHECK(loudness_request(wav) == 0);
    CHECK(wait_ready(r0, 10000) == 0);
    CHECK(fabs(ready_lufs - (-10.0)) < 0.3);
    CHECK(loudness_measure_count() == m0 + 1); /* exactly one re-measure */
    CHECK(loudness_lookup(wav, &lufs) == 0);
    CHECK(fabs(lufs - (-10.0)) < 0.3);

    /* --- B. in-flight requests must not schedule a duplicate decode ---- */
    CHECK(write_wav(wav2, 20.0, -20.0) == 0);
    long m1 = loudness_measure_count();
    int r1 = ready_count;
    CHECK(loudness_request(wav2) == 0);
    for (int i = 0; i < 300; i++) {     /* hammer for ~600 ms */
        CHECK(loudness_request(wav2) == 0);
        usleep(2000);
    }
    CHECK(wait_ready(r1, 10000) == 0);
    CHECK(strcmp(ready_path, wav2) == 0);
    CHECK(loudness_measure_count() == m1 + 1); /* one decode, not many */

    /* --- C. replace mid-measure: discard + requeue, never bind old ----- */
    char wav3new[600];
    snprintf(wav3new, sizeof(wav3new), "%s/hot-new.wav", dir);
    CHECK(write_wav(wav3, 300.0, -20.0) == 0);
    CHECK(write_wav(wav3new, 360.0, -10.0) == 0); /* pre-built swap partner */
    long m2 = loudness_measure_count();
    int r2 = ready_count;
    CHECK(loudness_request(wav3) == 0);
    /* The counter ticks at measure_file() entry: once it moves, the worker
     * holds the old inode and a rename() swaps the version in microseconds,
     * deterministically inside the measurement window. */
    while (loudness_measure_count() == m2) usleep(500);
    CHECK(rename(wav3new, wav3) == 0);
    CHECK(wait_ready(r2, 30000) == 0);
    CHECK(ready_count == r2 + 1);        /* the stale result never fired */
    CHECK(fabs(ready_lufs - (-10.0)) < 0.3);   /* value = the NEW file */
    CHECK(loudness_measure_count() == m2 + 2); /* discarded + re-measured */
    lufs = 0.0;
    CHECK(loudness_lookup(wav3, &lufs) == 0);
    CHECK(fabs(lufs - (-10.0)) < 0.3);

    loudness_shutdown();

    char db[600];
    snprintf(db, sizeof(db), "%s/loudness.db", dir);
    unlink(wav); unlink(wav2); unlink(wav3); unlink(wav3new); unlink(db);
    rmdir(dir);
    if (failures) return 1;
    printf("loudness_test: PASS\n");
    return 0;
}
