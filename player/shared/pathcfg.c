/* pathcfg.c - see pathcfg.h. */
#define _GNU_SOURCE
#include "pathcfg.h"
#include "fsutil.h"
#include "log.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#if defined(MUSICOS_HOST) && !defined(MUSICOS_WASM)

static char g_root[512];
static char g_sd_root[512];
static char g_db[640];
static char g_config_dir[640];
static char g_run_dir[640];
static int g_inited;


static void join(char *out, size_t cap, const char *a, const char *b) {
    if (!a || !a[0]) a = ".";
    if (!b || !b[0]) b = "";
    snprintf(out, cap, "%s%s%s", a,
             a[strlen(a) - 1] == '/' ? "" : "/", b);
}

static void init_paths(void) {
    if (g_inited) return;
    g_inited = 1;

    const char *home = getenv("HOME");
    if (!home || !home[0]) home = ".";

    const char *root = getenv("MUSICOS_MUSIC_ROOT");
    if (root && root[0]) {
        snprintf(g_root, sizeof(g_root), "%s", root);
    } else {
        join(g_root, sizeof(g_root), home, "Music");
    }

    const char *sd = getenv("MUSICOS_MUSIC_SD_ROOT");
    if (sd && sd[0]) {
        snprintf(g_sd_root, sizeof(g_sd_root), "%s", sd);
    } else {
        join(g_sd_root, sizeof(g_sd_root), g_root, "SD");
    }

    const char *db = getenv("MUSICOS_DB_PATH");
    if (db && db[0]) {
        snprintf(g_db, sizeof(g_db), "%s", db);
    } else {
        const char *xdg = getenv("XDG_DATA_HOME");
#ifdef __APPLE__
        char base[512];
        join(base, sizeof(base), home, "Library/Application Support");
        join(g_db, sizeof(g_db), base, "musicos/library.db");
#else
        if (xdg && xdg[0]) {
            join(g_db, sizeof(g_db), xdg, "musicos/library.db");
        } else {
            char base[512];
            join(base, sizeof(base), home, ".local/share");
            join(g_db, sizeof(g_db), base, "musicos/library.db");
        }
#endif
    }

    /* SQLite cannot create the parent directory itself. */
    snprintf(g_config_dir, sizeof(g_config_dir), "%s", g_db);
    char *slash = strrchr(g_config_dir, '/');
    if (slash && slash != g_config_dir) {
        *slash = 0;
        if (fsutil_mkdir_p(g_config_dir) != 0)
            LOG_I("paths", "cannot create %s: %s\n", g_config_dir,
                    strerror(errno));
    } else {
        snprintf(g_config_dir, sizeof(g_config_dir), ".");
    }
    snprintf(g_run_dir, sizeof(g_run_dir), "%s", g_config_dir);
}

const char *music_root(void) { init_paths(); return g_root; }
const char *music_sd_root(void) { init_paths(); return g_sd_root; }
const char *music_db_path(void) { init_paths(); return g_db; }
const char *music_config_dir(void) { init_paths(); return g_config_dir; }
const char *music_run_dir(void) { init_paths(); return g_run_dir; }

static int is_under(const char *root, const char *path) {
    size_t n = strlen(root);
    if (!path || strncmp(path, root, n) != 0) return 0;
    return path[n] == '/' || path[n] == 0;
}

int music_path_is_sd(const char *path) {
    init_paths();
    return is_under(g_sd_root, path);
}

#else /* device, and wasm (virtual device) */

const char *music_root(void) { return "/contents/Music"; }
const char *music_sd_root(void) { return "/contents_ext/MUSIC"; }
const char *music_db_path(void) { return "/opt3/musicOS/data/library.db"; }
const char *music_config_dir(void) { return "/opt3/musicOS/data"; }
const char *music_run_dir(void) { return "/run/musicos"; }

int music_path_is_sd(const char *path) {
    /* The device treats anything under the SD mount as external, including
     * files outside /contents_ext/MUSIC. */
    return path && strncmp(path, "/contents_ext/", 14) == 0;
}

#endif
