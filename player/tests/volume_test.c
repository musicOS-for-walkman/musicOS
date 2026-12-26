/* volume_test.c - host unit test for volume_state (no UI, no audio).
 *
 *   make volume-test
 */
#include "daemon/audio/volume_state.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int read_saved_step(const char *dir, int *out) {
    char path[512];
    snprintf(path, sizeof(path), "%s/volume.conf", dir);
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    char line[128];
    int found = -1;
    while (fgets(line, sizeof(line), f)) {
        if (sscanf(line, "step=%d", &found) == 1) break;
    }
    fclose(f);
    if (found >= 1 && found <= 10) {
        *out = found;
        return 0;
    }
    return -1;
}

static int read_saved(const char *dir, int *out) {
    char path[512];
    snprintf(path, sizeof(path), "%s/volume.conf", dir);
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    char line[128];
    int found = -1;
    while (fgets(line, sizeof(line), f)) {
        if (sscanf(line, "volume=%d", &found) == 1) break;
    }
    fclose(f);
    if (found >= 0) {
        *out = found;
        return 0;
    }
    return -1;
}

int main(void) {
    char tmpl[] = "/tmp/musicos-volume-test-XXXXXX";
    char *dir = mkdtemp(tmpl);
    assert(dir != NULL);

    char db[600];
    snprintf(db, sizeof(db), "%s/library.db", dir);
    setenv("MUSICOS_DB_PATH", db, 1);

    assert(volume_state_load() == -1);
    assert(volume_state_step() == VOLUME_STEP_DEFAULT);

    volume_state_note(42);
    volume_state_flush();
    int saved = -1;
    assert(read_saved(dir, &saved) == 0 && saved == 42);
    assert(volume_state_load() == 42);

    assert(volume_state_set_step(7) == 0);
    assert(volume_state_step() == 7);
    int step = -1;
    assert(read_saved_step(dir, &step) == 0 && step == 7);
    assert(volume_state_load() == 42);
    assert(volume_state_step() == 7);

    assert(volume_state_set_step(0) == 0);
    assert(volume_state_step() == VOLUME_STEP_MIN);
    assert(volume_state_set_step(11) == 0);
    assert(volume_state_step() == VOLUME_STEP_MAX);
    assert(volume_state_set_step(VOLUME_STEP_DEFAULT) == 0);

    volume_state_note(88);
    volume_state_note(77);
    volume_state_flush();
    assert(read_saved(dir, &saved) == 0 && saved == 77);

    /* A change is debounced: tick() before the window must not write. */
    volume_state_note(50);
    volume_state_tick();
    assert(read_saved(dir, &saved) == 0 && saved == 77);
    usleep(1100000);
    volume_state_tick();
    assert(read_saved(dir, &saved) == 0 && saved == 50);

    volume_state_note(120); /* max */
    volume_state_flush();
    assert(read_saved(dir, &saved) == 0 && saved == 120);

    volume_state_note(-5); /* clamped */
    volume_state_flush();
    assert(read_saved(dir, &saved) == 0 && saved == 0);

    /* Legacy volume.conf without scale=: 0..100 -> 0..120, once. */
    char path[600];
    snprintf(path, sizeof(path), "%s/volume.conf", dir);
    FILE *legacy = fopen(path, "w");
    assert(legacy);
    fputs("volume=62\nstep=5\n", legacy);
    fclose(legacy);
    assert(volume_state_load() == 74); /* (62*120+50)/100 */
    volume_state_flush();
    assert(read_saved(dir, &saved) == 0 && saved == 74);
    FILE *migrated = fopen(path, "r");
    assert(migrated);
    char text[256] = {0};
    fread(text, 1, sizeof(text) - 1, migrated);
    fclose(migrated);
    assert(strstr(text, "scale=120"));

    unlink(path);
    unlink(db);
    rmdir(dir);
    printf("volume_test: PASS\n");
    return 0;
}
