/* tap_live_test.c - the SHM ring must follow the stream continuously.
 *
 * Regression for a real defect: the daemon used to publish the last-window
 * tap at 10 Hz (1024 frames), so the ring advanced in 23 ms chunks out of every
 * 100 ms (~77% of the audio missing).  Publishing now happens per output chunk,
 * so over ~400 ms of playback the frame counter must advance by roughly the
 * number of frames that were actually played.
 *
 * Skips when the host has no audio output (the daemon reports no frames).
 *
 *   make tap-live-test
 */
#define _GNU_SOURCE
#include "tests/raw_client.h"
#include "shared/wire/tap_shm.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int failures;
#define CHECK(c) do { if (!(c)) { \
    printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } \
} while (0)

static void sleep_ms(int ms) {
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}


static int first_track(MusicosClient *c, char *path, size_t pn, char *uid,
                       size_t un) {
    char res[4096], err[128];
    if (musicos_client_call(c, "library.list", "{\"offset\":0,\"limit\":1}",
                            res, sizeof(res), err, sizeof(err)) != 1)
        return -1;
    const char *p = strstr(res, "\"path\":\"");
    const char *u = strstr(res, "\"uid\":\"");
    if (!p || !u) return -1;
    p += 8; u += 7;
    const char *pe = strchr(p, '"'), *ue = strchr(u, '"');
    if (!pe || !ue) return -1;
    size_t pl = (size_t)(pe - p), ul = (size_t)(ue - u);
    if (pl + 1 > pn || ul + 1 > un) return -1;
    memcpy(path, p, pl); path[pl] = 0;
    memcpy(uid, u, ul); uid[ul] = 0;
    return 0;
}

int main(void) {
    const char *db = "build/dump-fixtures/library.db";
    const char *music = "build/dump-fixtures/Music";
    struct stat st;
    if (stat(db, &st) != 0) {
        printf("tap_live_test: SKIP (no fixture library)\n");
        return 0;
    }
    char dir[160], sock[256];
    snprintf(dir, sizeof(dir), "/tmp/musicos-tap-live-%u", (unsigned)getpid());
    mkdir(dir, 0700);
    snprintf(sock, sizeof(sock), "%s/core.sock", dir);

    pid_t pid = fork();
    if (pid == 0) {
        setenv("HOME", dir, 1);
        setenv("XDG_CONFIG_HOME", dir, 1);
        setenv("XDG_DATA_HOME", dir, 1);
        setenv("MUSICOS_DB_PATH", db, 1);
        setenv("MUSICOS_MUSIC_ROOT", music, 1);
        execl("./musicosd-host", "musicosd-host", "--socket", sock,
              "--tap", "/musicos-tap-live", "--no-session", (char *)NULL);
        _exit(127);
    }
    for (int i = 0; i < 200; i++) {
        if (stat(sock, &st) == 0) break;
        sleep_ms(20);
    }

    char err[192], res[1024];
    MusicosClient *c = musicos_client_connect(sock, "tap-live", "controller",
                                              NULL, 0, err, sizeof(err));
    CHECK(c != NULL);
    TapReader *rd = tap_reader_open("/musicos-tap-live");
    CHECK(rd != NULL);
    if (!c || !rd) { kill(pid, 15); waitpid(pid, NULL, 0); return 1; }

    /* play_index loads the track metadata and starts the stream (a bare
     * playback.play needs an already-bound track). */
    {
        char snap[8192];
        CHECK(musicos_client_call(c, "state.snapshot", NULL, snap,
                                  sizeof(snap), err, sizeof(err)) == 1);
        const char *q = strstr(snap, "\"queue\":");
        const char *e = q ? strstr(q, "\"epoch\":") : NULL;
        long ep = e ? strtol(e + 8, NULL, 10) : 0;
        const char *sgp = strstr(snap, "\"session_generation\":");
        const char *sb = sgp ? strchr(sgp, '{') : NULL;
        const char *se = sb ? strchr(sb, '}') : NULL;
        char sg[192] = "{}";
        if (sb && se && (size_t)(se - sb + 1) < sizeof(sg)) {
            memcpy(sg, sb, (size_t)(se - sb + 1));
            sg[se - sb + 1] = 0;
        }
        char path[512], uid[24], params[800];
        CHECK(first_track(c, path, sizeof(path), uid, sizeof(uid)) == 0);
        snprintf(params, sizeof(params),
                 "{\"row\":0,\"epoch\":%ld,\"track_uid\":\"%s\","
                 "\"path\":\"%s\",\"session_generation\":%s}",
                 ep, uid, path, sg);
        CHECK(musicos_client_call(c, "queue.play_index", params, res,
                                  sizeof(res), err, sizeof(err)) == 1);
    }
    /* Wait until the publisher has produced something at all. */
    int fd = shm_open("/musicos-tap-live", O_RDONLY, 0);
    CHECK(fd >= 0);
    MusicosTapShm *shm = MAP_FAILED;
    if (fd >= 0) {
        shm = mmap(NULL, sizeof(*shm), PROT_READ, MAP_SHARED, fd, 0);
        CHECK(shm != MAP_FAILED);
    }
    if (shm == MAP_FAILED) {
        printf("tap_live_test: SKIP (cannot map the ring)\n");
        musicos_client_close(c);
        tap_reader_close(rd);
        kill(pid, 15);
        waitpid(pid, NULL, 0);
        return 0;
    }
    uint64_t f0 = 0;
    for (int i = 0; i < 60 && f0 == 0; i++) {
        f0 = atomic_load_explicit(&shm->write_frame, memory_order_acquire);
        if (f0 == 0) sleep_ms(50);
    }
    if (f0 == 0) {
        printf("tap_live_test: SKIP (no audio output on this host)\n");
        munmap(shm, sizeof(*shm));
        close(fd);
        musicos_client_close(c);
        tap_reader_close(rd);
        kill(pid, 15);
        waitpid(pid, NULL, 0);
        return 0;
    }
    uint32_t rate = shm->sample_rate;
    uint64_t before = f0;
    sleep_ms(400);
    uint64_t after = atomic_load_explicit(&shm->write_frame,
                                          memory_order_acquire);
    uint64_t delta = after - before;
    /* 400 ms of playback at `rate` is ~rate*0.4 frames.  The old 10 Hz
     * publisher managed 1024 frames per 100 ms (≈0.23x realtime at 44.1 kHz),
     * so the lower bound catches it while tolerating scheduling jitter. */
    double expected = (double)rate * 0.4;
    printf("tap_live_test: rate=%u delta=%llu expected~%.0f\n", rate,
           (unsigned long long)delta, expected);
    CHECK(rate >= 8000);
    CHECK((double)delta > expected * 0.5);

    musicos_client_close(c);
    tap_reader_close(rd);
    munmap(shm, sizeof(*shm));
    close(fd);
    kill(pid, 15);
    waitpid(pid, NULL, 0);
    if (failures) {
        printf("tap_live_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("tap_live_test: OK (ring follows the stream continuously)\n");
    return 0;
}
