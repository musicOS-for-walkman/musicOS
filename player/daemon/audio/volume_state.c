/* volume_state.c - see volume_state.h. */
#define _GNU_SOURCE
#include "volume_state.h"
#include "shared/fsutil.h"
#include "shared/log.h"

#include "shared/pathcfg.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define VOLUME_DEBOUNCE_MS 1000

/* Last value written to disk and the newest value the UI reported.  -1 means
 * "not written yet"; a successful write always updates last_saved. */
static int g_last_saved = -1;
static int g_pending = -1;
static int g_step = VOLUME_STEP_DEFAULT;
static int64_t g_changed_ms;

static int64_t mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void volume_path(char *out, size_t cap) {
    snprintf(out, cap, "%s/volume.conf", music_config_dir());
}

static int clamp_volume(int v) {
    if (v < 0) return 0;
    if (v > VOLUME_STATE_MAX) return VOLUME_STATE_MAX;
    return v;
}

static int clamp_step(int v) {
    if (v < VOLUME_STEP_MIN) return VOLUME_STEP_MIN;
    if (v > VOLUME_STEP_MAX) return VOLUME_STEP_MAX;
    return v;
}

static int write_value(int volume) {
    char path[512];
    volume_path(path, sizeof(path));
    (void)mkdir(music_config_dir(), 0755);
    if (fsutil_write_atomic_fmt(path, "volume=%d\nstep=%d\nscale=120\n",
                                volume, g_step) != 0) {
        LOG_I("volume", "cannot persist %d (step=%d)\n", volume, g_step);
        return -1;
    }
    return 0;
}

int volume_state_load(void) {
    char path[512];
    volume_path(path, sizeof(path));
    FILE *f = fopen(path, "re");
    if (!f) return -1;

    int found = -1;
    int found_scale = -1;
    int found_step = -1;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        char *key = NULL, *value = NULL;
        if (fsutil_split_kv(line, &key, &value) != 0) continue;
        if (!strcmp(key, "volume")) {
            char *end = NULL;
            long v = strtol(value, &end, 10);
            if (end != value && v >= 0 && v <= 120) found = (int)v;
        } else if (!strcmp(key, "scale")) {
            char *end = NULL;
            long v = strtol(value, &end, 10);
            if (end != value && v == 120) found_scale = (int)v;
        } else if (!strcmp(key, "step")) {
            char *end = NULL;
            long v = strtol(value, &end, 10);
            if (end != value && v >= VOLUME_STEP_MIN && v <= VOLUME_STEP_MAX)
                found_step = (int)v;
        }
    }
    fclose(f);
    if (found_step >= 0) g_step = found_step;
    if (found >= 0) {
        if (found_scale != 120) {
            /* Legacy 0..100 value: map once to raw 0..120, then rewrite the
             * file with scale=120 on the next tick/flush so a second boot
             * does not scale it again. */
            if (found > 100) found = 100;
            found = (found * 120 + 50) / 100;
            g_last_saved = -1;
        } else {
            g_last_saved = found;
        }
        g_pending = found;
        g_changed_ms = 0;
    }
    return found;
}

int volume_state_step(void) {
    return g_step;
}

int volume_state_set_step(int step) {
    int old = g_step;
    g_step = clamp_step(step);
    /* Persist immediately: this is a user preference changed from Settings,
     * not a high-frequency slider update.  Use the current volume so the file
     * stays self-contained. */
    int volume = g_pending >= 0 ? g_pending
               : (g_last_saved >= 0 ? g_last_saved : VOLUME_STATE_DEFAULT);
    if (write_value(volume) != 0) {
        g_step = old;
        return -1;
    }
    g_last_saved = volume;
    return 0;
}

void volume_state_note(int volume) {
    volume = clamp_volume(volume);
    if (volume == g_pending) return;
    g_pending = volume;
    g_changed_ms = mono_ms();
}

void volume_state_tick(void) {
    if (g_pending < 0 || g_pending == g_last_saved) return;
    if (g_changed_ms && mono_ms() - g_changed_ms < VOLUME_DEBOUNCE_MS) return;
    if (write_value(g_pending) == 0) g_last_saved = g_pending;
    else g_changed_ms = mono_ms(); /* retry after the next debounce window */
}

void volume_state_flush(void) {
    if (g_pending < 0 || g_pending == g_last_saved) return;
    if (write_value(g_pending) == 0) g_last_saved = g_pending;
}
