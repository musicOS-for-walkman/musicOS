/* session_test.c - session restore must survive daemon start-up.
 *
 * Regression for a real bug: daemon_start() used to select the first track
 * before session_restore(), and core_select_index() saves the session, so the
 * user's saved track was overwritten by track 0 on every boot.
 *
 * The test plays row 3, lets the daemon shut down cleanly (which saves the
 * session) and starts a fresh daemon on the same config dir: the snapshot must
 * come back on row 3, not row 0.
 *
 *   make session-test
 */
#define _GNU_SOURCE
#include "tests/raw_client.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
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

static pid_t start_daemon(const char *dir, const char *sock, const char *db,
                          const char *music) {
    pid_t pid = fork();
    if (pid == 0) {
        setenv("HOME", dir, 1);
        setenv("XDG_CONFIG_HOME", dir, 1);
        setenv("XDG_DATA_HOME", dir, 1);
        setenv("MUSICOS_DB_PATH", db, 1);
        setenv("MUSICOS_MUSIC_ROOT", music, 1);
        execl("./musicosd-host", "musicosd-host", "--socket", sock,
              "--tap", "/musicos-session-tap", (char *)NULL);
        _exit(127);
    }
    struct stat st;
    for (int i = 0; i < 200; i++) {
        if (stat(sock, &st) == 0) break;
        sleep_ms(20);
    }
    return pid;
}

static int snapshot_song(const char *sock, int *song, int *mode) {
    char err[192], res[4096];
    MusicosClient *c = musicos_client_connect(sock, "session-test", "observer",
                                              NULL, 0, err, sizeof(err));
    if (!c) return -1;
    int rc = musicos_client_call(c, "state.snapshot", NULL, res, sizeof(res),
                                 err, sizeof(err));
    musicos_client_close(c);
    if (rc != 1) return -1;
    const char *p = strstr(res, "\"playback\":");
    if (!p) return -1;
    const char *s = strstr(p, "\"song\":");
    if (s && song) *song = atoi(s + 7);
    const char *m = strstr(p, "\"mode\":\"");
    if (m && mode) *mode = (int)(m[8]);
    return 0;
}


static int track_at(MusicosClient *c, int index, char *path, size_t pn,
                    char *uid, size_t un) {
    char res[4096], err[128], req[64];
    snprintf(req, sizeof(req), "{\"offset\":%d,\"limit\":1}", index);
    if (musicos_client_call(c, "library.list", req,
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

/* The queue epoch and session generation that a queue command has to carry. */
static long commit_point(const char *snap, char *sg, size_t n) {
    const char *q = strstr(snap, "\"queue\":");
    const char *e = q ? strstr(q, "\"epoch\":") : NULL;
    const char *sgp = strstr(snap, "\"session_generation\":");
    const char *sb = sgp ? strchr(sgp, '{') : NULL;
    const char *se = sb ? strchr(sb, '}') : NULL;
    snprintf(sg, n, "{}");
    if (sb && se && (size_t)(se - sb + 1) < n) {
        memcpy(sg, sb, (size_t)(se - sb + 1));
        sg[se - sb + 1] = 0;
    }
    return e ? strtol(e + 8, NULL, 10) : 0;
}

/* A key may hold several names, separated by tabs. */
#define ORIGIN "\"origin\":{\"kind\":3," \
    "\"arg\":\"Artist 1\\tAlbum 1\\tArtist 2\"," \
    "\"arg2\":\"album\",\"scroll_y\":120,\"parent_scroll_y\":340," \
    "\"trail\":\"0,340\"}"

/* Play one track as a queue that was started from an album page. */
static void queue_with_origin(const char *sock) {
    char err[192], res[2048], snap[8192], sg[192];
    char path[512], uid[24], params[1200];
    MusicosClient *c = musicos_client_connect(sock, "session-test", "primary",
                                              NULL, 0, err, sizeof(err));
    CHECK(c != NULL);
    if (!c) return;
    CHECK(musicos_client_call(c, "state.snapshot", NULL, snap, sizeof(snap),
                              err, sizeof(err)) == 1);
    long ep = commit_point(snap, sg, sizeof(sg));
    CHECK(track_at(c, 3, path, sizeof(path), uid, sizeof(uid)) == 0);
    snprintf(params, sizeof(params),
             "{\"indices\":[3],\"uids\":[\"%s\"],\"paths\":[\"%s\"],"
             "\"start\":0,\"label\":\"Album 1\",\"epoch\":%ld,"
             "\"session_generation\":%s," ORIGIN "}", uid, path, ep, sg);
    CHECK(musicos_client_call(c, "queue.set", params, res, sizeof(res),
                              err, sizeof(err)) == 1);
    sleep_ms(300);
    musicos_client_close(c);
}

static int snapshot_has(const char *sock, const char *text) {
    char err[192], snap[8192];
    MusicosClient *c = musicos_client_connect(sock, "session-test", "observer",
                                              NULL, 0, err, sizeof(err));
    if (!c) return 0;
    int rc = musicos_client_call(c, "state.snapshot", NULL, snap, sizeof(snap),
                                 err, sizeof(err));
    musicos_client_close(c);
    return rc == 1 && strstr(snap, text) != NULL;
}

int main(void) {
    const char *db = "build/dump-fixtures/library.db";
    const char *music = "build/dump-fixtures/Music";
    struct stat st;
    if (stat(db, &st) != 0) {
        printf("session_test: SKIP (no fixture library)\n");
        return 0;
    }
    char dir[160], db_copy[320], sock1[256], sock2[256];
    snprintf(dir, sizeof(dir), "/tmp/musicos-session-%u", (unsigned)getpid());
    mkdir(dir, 0700);
    /* music_config_dir() follows the *database* directory, so the daemon must
     * never be pointed at the shared fixture DB: it would read the fixture's
     * own session.state (random order included) and write the test's session
     * back into the fixture tree.  Copy the DB into the private dir instead. */
    snprintf(db_copy, sizeof(db_copy), "%s/library.db", dir);
    {
        FILE *in = fopen(db, "rb");
        FILE *out = in ? fopen(db_copy, "wb") : NULL;
        if (!out) {
            if (in) fclose(in);
            printf("session_test: SKIP (cannot copy fixture database)\n");
            return 0;
        }
        char buf[65536];
        size_t n;
        while ((n = fread(buf, 1, sizeof(buf), in)) > 0)
            if (fwrite(buf, 1, n, out) != n) break;
        fclose(in);
        fclose(out);
    }
    snprintf(sock1, sizeof(sock1), "%s/core.sock", dir);
    snprintf(sock2, sizeof(sock2), "%s/core2.sock", dir);

    /* Boot 1: pick row 3, then shut down cleanly (session saved). */
    pid_t pid = start_daemon(dir, sock1, db_copy, music);
    char err[192], res[2048];
    MusicosClient *c = musicos_client_connect(sock1, "session-test", "primary",
                                              NULL, 0, err, sizeof(err));
    CHECK(c != NULL);
    if (!c) { kill(pid, 15); waitpid(pid, NULL, 0); return 1; }
    /* Persistence is off by default; enable it the way the settings page
     * would, so the shutdown really saves a session to restore. */
    CHECK(musicos_client_call(c, "settings.set",
                              "{\"key\":\"playback.persist\",\"value\":1}",
                              res, sizeof(res), err, sizeof(err)) == 1);
    {
        char snap[8192];
        CHECK(musicos_client_call(c, "state.snapshot", NULL, snap,
                                  sizeof(snap), err, sizeof(err)) == 1);
        char sg[192];
        long ep = commit_point(snap, sg, sizeof(sg));
        char path[512], uid[24], params[800];
        int oidx = 3;
        {
            const char *o = strstr(snap, "\"order\":[");
            if (o) {
                o += 9;
                for (int k = 0; k < 3 && *o; k++) o = strchr(o, ',') + 1;
                if (o) oidx = atoi(o);
            }
        }
        CHECK(track_at(c, oidx, path, sizeof(path), uid, sizeof(uid)) == 0);
        snprintf(params, sizeof(params),
                 "{\"row\":3,\"epoch\":%ld,\"track_uid\":\"%s\","
                 "\"path\":\"%s\",\"session_generation\":%s}",
                 ep, uid, path, sg);
        CHECK(musicos_client_call(c, "queue.play_index", params, res,
                                  sizeof(res), err, sizeof(err)) == 1);
    }
    sleep_ms(300);   /* let the selection settle / save */
    musicos_client_close(c);
    kill(pid, SIGTERM);
    waitpid(pid, NULL, 0);
    sleep_ms(200);

    /* Boot 2 on the same config dir: the session must come back as row 3. */
    pid = start_daemon(dir, sock2, db_copy, music);
    int song = -1;
    CHECK(snapshot_song(sock2, &song, NULL) == 0);
    printf("session_test: restored song=%d (expected 3)\n", song);
    CHECK(song == 3);
    queue_with_origin(sock2);
    CHECK(snapshot_has(sock2, ORIGIN));
    kill(pid, SIGTERM);
    waitpid(pid, NULL, 0);
    sleep_ms(200);

    /* Boot 3: the page the queue was started from survives a restart. */
    pid = start_daemon(dir, sock1, db_copy, music);
    CHECK(snapshot_song(sock1, &song, NULL) == 0);
    CHECK(snapshot_has(sock1, ORIGIN));
    kill(pid, SIGTERM);
    waitpid(pid, NULL, 0);

    if (failures) {
        printf("session_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("session_test: OK (restore happens before first-track selection)\n");
    return 0;
}
