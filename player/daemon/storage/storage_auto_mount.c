/* storage_auto_mount.c - persisted SD auto-mount preference (moved out of
 * storage.c for the line ratchet). */
#define _GNU_SOURCE
#include "storage.h"
#include "shared/fsutil.h"
#include "shared/pathcfg.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

static void storage_conf_path(char *out, size_t cap) {
    snprintf(out, cap, "%s/storage.conf", music_config_dir());
}

/* storage.conf is polled by storage_auto_mount_apply() (every few seconds,
 * from the headphone tick) but only written from the settings page or the
 * command line.  Keep one in-memory copy; it used to reopen and re-parse the
 * file on every poll (2026-11-24 review MNT-03). */
static int g_auto_mount_cached = -1;   /* -1 = not loaded yet */

int storage_auto_mount_get(void) {
    if (g_auto_mount_cached >= 0) return g_auto_mount_cached;
    char path[320];
    storage_conf_path(path, sizeof(path));
    FILE *f = fopen(path, "re");
    if (!f) {
        g_auto_mount_cached = 0;
        return 0;
    }
    char line[128];
    int enabled = 0;
    while (fgets(line, sizeof(line), f)) {
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (!strncmp(p, "auto_mount_sd=", 14)) {
            enabled = atoi(p + 14) != 0;
            break;
        }
    }
    fclose(f);
    g_auto_mount_cached = enabled;
    return enabled;
}

int storage_auto_mount_set(int enabled) {
    char path[320];
    storage_conf_path(path, sizeof(path));
    (void)mkdir(music_config_dir(), 0755);
    int rc = fsutil_write_atomic_fmt(path, "auto_mount_sd=%d\n", enabled ? 1 : 0);
    if (rc == 0) g_auto_mount_cached = enabled ? 1 : 0;
    return rc;
}

int storage_auto_mount_apply(void) {
#ifdef MUSICOS_HOST
    return 0;
#else
    if (storage_ums_active()) return 0;
    static time_t last_attempt;
    time_t now = time(NULL);
    if (last_attempt && now - last_attempt < 5) return 0;
    last_attempt = now;
    if (!storage_auto_mount_get() || storage_sd_mounted()) return 0;
    if (!storage_sd_present()) {
        /* The stock card-detect module is loaded by storage_sd_mount(), so
         * the first boot attempt must go through it even before sysfs shows a
         * partition.  After that, absence is cheap and polled for hot-plug. */
        static int module_attempted;
        if (module_attempted) return 0;
        module_attempted = 1;
    }
    return storage_sd_mount() == 1 ? 1 : 0;
#endif
}
