/* loudness_target_test.c - host unit test for the per-route loudness target
 * (ADR-0087): audio.conf round-trip, value validation and the fixed trim the
 * external routes derive from their target.
 *
 *   make loudness-target-test && ./loudness_target_test
 */
#define _GNU_SOURCE
#include "daemon/audio/audio.h"
#include "daemon/audio/audio_settings.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

/* audio_settings.c refreshes the mixer after a gain change; the test links no
 * engine, so this is the only symbol it needs. */
void audio_refresh_output(void) {}

static int failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);           \
            failures++;                                                      \
        }                                                                    \
    } while (0)

static char *read_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0) {
        fclose(f);
        return NULL;
    }
    char *buf = malloc((size_t)n + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    size_t got = fread(buf, 1, (size_t)n, f);
    fclose(f);
    buf[got] = 0;
    return buf;
}

static int write_text(const char *path, const char *body) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    int rc = fputs(body, f) < 0 ? -1 : 0;
    if (fclose(f) != 0) rc = -1;
    return rc;
}

/* Child process: audio_settings caches on first use, so a file written by the
 * parent can only be re-parsed in a fresh process. */
static int parse_child(const char *self) {
    pid_t pid = fork();
    if (pid == 0) {
        execl(self, self, "parse", (char *)NULL);
        _exit(127);
    }
    if (pid < 0) return -1;
    int status = 0;
    if (waitpid(pid, &status, 0) != pid) return -1;
    if (!WIFEXITED(status)) return -1;
    return WEXITSTATUS(status);
}

/* AUD-05: one thread hammers the setters while the main thread reads the
 * published trims.  Every observation must be one legal precomputed value. */
typedef struct {
    volatile int done;
    volatile int failed;
} HammerState;

static void *hammer_settings(void *arg) {
    HammerState *st = arg;
    static const int targets[4] = { -16, -14, -12,
                                    AUDIO_LOUDNESS_TARGET_OFF };
    for (int i = 0; i < 2000 && !st->done; i++) {
        if (audio_settings_loudness_write(i & 1) != 0) st->failed = 1;
        if (audio_settings_loudness_target_write(AUDIO_LOUDNESS_ROUTE_SINK,
                                                 targets[i % 4]) != 0)
            st->failed = 1;
    }
    return NULL;
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "parse")) {
        /* Re-parsing a hand-written file (the parent inherited XDG_DATA_HOME,
         * and audio_settings caches on first use, hence the fresh process).
         * Valid keys load; the bogus sink level falls back to off. */
        CHECK(audio_settings_loudness_target(AUDIO_LOUDNESS_ROUTE_PLAYBACK) == -12);
        CHECK(audio_settings_loudness_target(AUDIO_LOUDNESS_ROUTE_USBDAC) == -14);
        CHECK(audio_settings_loudness_target(AUDIO_LOUDNESS_ROUTE_SINK) ==
              AUDIO_LOUDNESS_TARGET_OFF);
        return failures ? 1 : 0;
    }

    char dir[] = "/tmp/musicos-loudness-XXXXXX";
    if (!mkdtemp(dir)) {
        printf("FAIL cannot create temp dir\n");
        return 1;
    }
    setenv("XDG_DATA_HOME", dir, 1);
    char path[600];
    snprintf(path, sizeof(path), "%s/musicos/audio.conf", dir);

    /* 1. No file yet: playback keeps the ADR-0085 target, the external
     * routes stay off so an upgrade does not change their level. */
    CHECK(audio_settings_loudness_target(AUDIO_LOUDNESS_ROUTE_PLAYBACK) == -16);
    CHECK(audio_settings_loudness_target(AUDIO_LOUDNESS_ROUTE_USBDAC) ==
          AUDIO_LOUDNESS_TARGET_OFF);
    CHECK(audio_settings_loudness_target(AUDIO_LOUDNESS_ROUTE_SINK) ==
          AUDIO_LOUDNESS_TARGET_OFF);
    CHECK(audio_settings_loudness() == 1);

    /* 2. Writing one target persists every key of the file. */
    CHECK(audio_settings_loudness_target_write(AUDIO_LOUDNESS_ROUTE_PLAYBACK,
                                               -12) == 0);
    CHECK(audio_settings_loudness_target(AUDIO_LOUDNESS_ROUTE_PLAYBACK) == -12);
    char *body = read_file(path);
    CHECK(body != NULL);
    if (body) {
        CHECK(strstr(body, "loudness_target_playback=-12") != NULL);
        CHECK(strstr(body, "loudness=1") != NULL);
        CHECK(strstr(body, "high_gain=0") != NULL);
        CHECK(strstr(body, "loudness_target_sink=0") != NULL);
        free(body);
    }

    /* 3. Anything outside {-16, -14, -12, 0} and out-of-range routes fail
     * without touching the stored value. */
    CHECK(audio_settings_loudness_target_write(AUDIO_LOUDNESS_ROUTE_USBDAC,
                                               -13) == -1);
    CHECK(audio_settings_loudness_target(AUDIO_LOUDNESS_ROUTE_USBDAC) ==
          AUDIO_LOUDNESS_TARGET_OFF);
    CHECK(audio_settings_loudness_target_write(AUDIO_LOUDNESS_ROUTE_PLAYBACK,
                                               -20) == -1);
    CHECK(audio_settings_loudness_target_write((AudioLoudnessRoute)9, -16) ==
          -1);

    /* 4. External trim: unity for the local route and for an off route,
     * then target - (-9 LUFS) for the external two. */
    CHECK(audio_external_trim_q20(AUDIO_LOUDNESS_ROUTE_PLAYBACK) ==
          AUDIO_GAIN_UNITY_Q20);
    CHECK(audio_external_trim_q20(AUDIO_LOUDNESS_ROUTE_USBDAC) ==
          AUDIO_GAIN_UNITY_Q20);
    CHECK(audio_settings_loudness_target_write(AUDIO_LOUDNESS_ROUTE_USBDAC,
                                               -16) == 0);
    int q = audio_external_trim_q20(AUDIO_LOUDNESS_ROUTE_USBDAC);
    double db = 20.0 * log10((double)q / (double)AUDIO_GAIN_UNITY_Q20);
    CHECK(fabs(db + 7.0) < 0.05);
    CHECK(audio_settings_loudness_target_write(AUDIO_LOUDNESS_ROUTE_SINK,
                                               -12) == 0);
    double db_sink = 20.0 * log10((double)audio_external_trim_q20(
                                     AUDIO_LOUDNESS_ROUTE_SINK) /
                                 (double)AUDIO_GAIN_UNITY_Q20);
    CHECK(fabs(db_sink + 3.0) < 0.05);

    /* 5. The global switch gates the external trim too. */
    CHECK(audio_settings_loudness_write(0) == 0);
    CHECK(audio_external_trim_q20(AUDIO_LOUDNESS_ROUTE_USBDAC) ==
          AUDIO_GAIN_UNITY_Q20);
    CHECK(audio_settings_loudness_write(1) == 0);
    CHECK(audio_external_trim_q20(AUDIO_LOUDNESS_ROUTE_USBDAC) == q);

    /* 6. Unrelated keys survive a target write. */
    CHECK(audio_high_gain_set(1) == 0);
    body = read_file(path);
    CHECK(body != NULL);
    if (body) {
        CHECK(strstr(body, "high_gain=1") != NULL);
        CHECK(strstr(body, "loudness_target_sink=-12") != NULL);
        free(body);
    }

    /* 7. A hand-edited file with an unsupported level is ignored. */
    CHECK(write_text(path, "loudness=1\nhigh_gain=0\n"
                           "loudness_target_playback=-12\n"
                           "loudness_target_usbdac=-14\n"
                           "loudness_target_sink=-99\n") == 0);
    int child = parse_child(argv[0]);
    CHECK(child == 0);

    /* 8. AUD-05: concurrent setter hammering must only ever publish one of
     * the precomputed trims - no torn or half-recomputed values. */
    {
        static const int targets[4] = { -16, -14, -12,
                                        AUDIO_LOUDNESS_TARGET_OFF };
        int valid[5];
        valid[0] = AUDIO_GAIN_UNITY_Q20;
        for (int i = 0; i < 4; i++) {
            double db = (double)targets[i] - AUDIO_EXTERNAL_REF_LUFS;
            int q = AUDIO_GAIN_UNITY_Q20;
            if (targets[i] < AUDIO_LOUDNESS_TARGET_OFF && db < 0.0) {
                q = (int)lround(pow(10.0, db / 20.0) *
                                (double)AUDIO_GAIN_UNITY_Q20);
                if (q < 1) q = 1;
            }
            valid[1 + i] = q;
        }
        HammerState st = { 0, 0 };
        pthread_t th;
        CHECK(pthread_create(&th, NULL, hammer_settings, &st) == 0);
        for (int i = 0; i < 50000; i++) {
            int sink = audio_external_trim_q20(AUDIO_LOUDNESS_ROUTE_SINK);
            int usbdac = audio_external_trim_q20(AUDIO_LOUDNESS_ROUTE_USBDAC);
            int ok_sink = 0, ok_usbdac = 0;
            for (int v = 0; v < 5; v++) {
                if (sink == valid[v]) ok_sink = 1;
                if (usbdac == valid[v]) ok_usbdac = 1;
            }
            CHECK(ok_sink);
            CHECK(ok_usbdac);
            if (!ok_sink || !ok_usbdac) break;
        }
        st.done = 1;
        pthread_join(th, NULL);
        CHECK(!st.failed);
    }

    char cleanup[600];
    snprintf(cleanup, sizeof(cleanup), "rm -rf %s", dir);
    if (system(cleanup) != 0) printf("note: cannot remove %s\n", dir);

    if (failures) {
        printf("%d check(s) failed\n", failures);
        return 1;
    }
    printf("loudness target: all checks passed\n");
    return 0;
}
