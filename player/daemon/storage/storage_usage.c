/* storage_usage.c - filesystem usage for the settings pages (moved out of
 * storage.c for the line ratchet). */
#define _GNU_SOURCE
#include <stdlib.h>
#include <sys/statvfs.h>

#include "shared/pathcfg.h"
#include "storage.h"

#ifdef MUSICOS_HOST
/* Deterministic numbers for the frame regression harness: the desktop's real
 * disk usage changes whenever a rootfs image is written, and the settings
 * pages print those bytes, so a baseline would "regress" after every build. */
static int g_usage_override;
static unsigned long long g_usage_used, g_usage_total;

void storage_set_usage_override(int on, unsigned long long used,
                                unsigned long long total) {
    g_usage_override = on ? 1 : 0;
    g_usage_used = used;
    g_usage_total = total;
}

/* The split shell cannot call storage_set_usage_override(): the numbers are
 * computed in the daemon process and cross the control plane.  dump-regress
 * therefore pins them through this environment variable ("used:total" bytes)
 * on both sides. */
static int env_usage_override(unsigned long long *used,
                              unsigned long long *total) {
    const char *spec = getenv("MUSICOS_USAGE_OVERRIDE");
    if (!spec || !spec[0]) return 0;
    char *end = NULL;
    unsigned long long u = strtoull(spec, &end, 10);
    if (!end || *end != ':') return 0;
    char *end2 = NULL;
    unsigned long long t = strtoull(end + 1, &end2, 10);
    if (!end2 || *end2 != '\0' || t == 0) return 0;
    *used = u;
    *total = t;
    return 1;
}
#endif

void storage_usage(int sd, unsigned long long *used, unsigned long long *total) {
    if (used) *used = 0;
    if (total) *total = 0;
    if (!used || !total) return;
#ifdef MUSICOS_HOST
    if (g_usage_override) {
        *used = g_usage_used;
        *total = g_usage_total;
        return;
    }
    if (env_usage_override(used, total)) return;
    const char *path = sd ? music_sd_root() : music_root();
#else
    const char *path = sd ? "/contents_ext" : "/contents";
#endif
    struct statvfs v;
    if (statvfs(path, &v) != 0) return;
    unsigned long long t = (unsigned long long)v.f_blocks * v.f_frsize;
    unsigned long long f = (unsigned long long)v.f_bavail * v.f_frsize;
    *total = t;
    *used = t > f ? t - f : 0;
}

