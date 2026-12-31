/* opt_state.c - /opt3 storage analysis and selective reset (see opt_state.h). */
#define _GNU_SOURCE
#include "daemon/storage/opt_state.h"

#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include "shared/log.h"
#include "shared/pathcfg.h"

#define OPT_MAX_DEPTH 16

static volatile int g_opt_resetting;

void opt_state_mark_resetting(void) {
    __atomic_store_n(&g_opt_resetting, 1, __ATOMIC_RELEASE);
}

int opt_state_is_resetting(void) {
    return __atomic_load_n(&g_opt_resetting, __ATOMIC_ACQUIRE) != 0;
}

static unsigned long long stat_disk_bytes(const struct stat *st) {
    if (!st) return 0;
    if (st->st_blocks > 0) return (unsigned long long)st->st_blocks * 512ULL;
    return st->st_size > 0 ? (unsigned long long)st->st_size : 0ULL;
}

static int join_path(char *out, size_t cap, const char *dir, const char *name) {
    if (!dir || !name || !name[0]) return -1;
    size_t dl = strlen(dir);
    int n = (dl > 0 && dir[dl - 1] == '/')
                ? snprintf(out, cap, "%s%s", dir, name)
                : snprintf(out, cap, "%s/%s", dir, name);
    return (n < 0 || (size_t)n >= cap) ? -1 : 0;
}

static void resolve_default_roots(char *opt_root, size_t opt_cap,
                                  char *data_dir, size_t data_cap,
                                  char *addons_dir, size_t addons_cap) {
    const char *env_opt = getenv("MUSICOS_OPT_ROOT");
    if (env_opt && env_opt[0]) {
        snprintf(opt_root, opt_cap, "%s", env_opt);
        snprintf(data_dir, data_cap, "%s/musicOS/data", env_opt);
        snprintf(addons_dir, addons_cap, "%s/musicOS/addons", env_opt);
        return;
    }
#ifdef MUSICOS_DEVICE
    snprintf(opt_root, opt_cap, "/opt3");
    snprintf(data_dir, data_cap, "%s", music_config_dir());
    snprintf(addons_dir, addons_cap, "/opt3/musicOS/addons");
#else
    snprintf(data_dir, data_cap, "%s", music_config_dir());
    snprintf(opt_root, opt_cap, "%s", data_dir);
    snprintf(addons_dir, addons_cap, "%s/addons", data_dir);
#endif
}

/* Recursive size walk without following symlinks. */
static unsigned long long walk_bytes(const char *path, int depth) {
    if (!path || !path[0] || depth > OPT_MAX_DEPTH) return 0;
    struct stat st;
    if (lstat(path, &st) != 0) return 0;
    if (!S_ISDIR(st.st_mode)) return stat_disk_bytes(&st);

    unsigned long long total = 0;
    DIR *d = opendir(path);
    if (!d) return 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char child[PATH_MAX];
        if (join_path(child, sizeof(child), path, de->d_name) != 0) continue;
        total += walk_bytes(child, depth + 1);
    }
    closedir(d);
    return total;
}

/* Recursive deletion without following symlinks.  When `remove_self` is 0,
 * `path` itself is preserved as an empty directory (used for anchor dirs like
 * bluetooth/, wifi/, eq/, addons/). */
static void remove_tree(const char *path, int remove_self, int depth,
                        OptResetResult *res) {
    if (!path || !path[0] || !strcmp(path, "/") || depth > OPT_MAX_DEPTH)
        return;
    struct stat st;
    if (lstat(path, &st) != 0) {
        if (errno != ENOENT && res) res->errors++;
        return;
    }
    if (!S_ISDIR(st.st_mode)) {
        unsigned long long sz = stat_disk_bytes(&st);
        if (unlink(path) == 0) {
            if (res) {
                res->freed_bytes += sz;
                res->deleted_files++;
            }
        } else if (errno != ENOENT && res) {
            res->errors++;
        }
        return;
    }

    DIR *d = opendir(path);
    if (!d) {
        if (errno != ENOENT && res) res->errors++;
        return;
    }
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char child[PATH_MAX];
        if (join_path(child, sizeof(child), path, de->d_name) != 0) continue;
        remove_tree(child, 1, depth + 1, res);
    }
    closedir(d);

    if (remove_self) {
        if (rmdir(path) != 0 && errno != ENOENT && res) res->errors++;
    }
}

/* ---- data-dir classification (single source of truth for scan & reset) --- */

static int is_log_file(const char *name) {
    size_t len = strlen(name);
    if (len >= 4 && !strcmp(name + len - 4, ".log")) return 1;
    if (strstr(name, ".log.") != NULL) return 1;
    return 0;
}

static int is_cache_file(const char *name) {
    return is_log_file(name) || !strcmp(name, "power.state");
}

static int is_library_file(const char *name) {
    return !strcmp(name, "library.db") ||
           !strcmp(name, "library.db-wal") ||
           !strcmp(name, "library.db-shm") ||
           !strcmp(name, "library.db-journal") ||
           !strcmp(name, "loudness.db") ||
           !strcmp(name, "loudness.db-wal") ||
           !strcmp(name, "loudness.db-shm") ||
           !strcmp(name, "loudness.db-journal") ||
           !strcmp(name, "ignored.dirs") ||
           !strcmp(name, "session.state") ||
           !strcmp(name, "session.state.bak") ||
           !strcmp(name, "session.queue");
}

static int is_settings_file(const char *name) {
    static const char *const exact[] = {
        "audio.conf", "bt.conf", "display.conf", "font.conf",
        "power.conf", "region.conf", "session.conf", "storage.conf",
        "theme.conf", "touch60.conf", "usbdac.conf", "volume.conf",
        "web.conf", NULL
    };
    for (int i = 0; exact[i]; i++)
        if (!strcmp(name, exact[i])) return 1;
    size_t len = strlen(name);
    if (!strncmp(name, "volume_cal_", 11) && len > 16 &&
        !strcmp(name + len - 5, ".conf"))
        return 1;
    return 0;
}

static void scan_mixed_subdir(const char *dir, const char *protect_name,
                              unsigned long long *settings_out,
                              unsigned long long *system_out) {
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char child[PATH_MAX];
        if (join_path(child, sizeof(child), dir, de->d_name) != 0) continue;
        unsigned long long sz = walk_bytes(child, 1);
        if (protect_name && !strcmp(de->d_name, protect_name))
            *system_out += sz;
        else
            *settings_out += sz;
    }
    closedir(d);
}

static void reset_mixed_subdir(const char *dir, const char *protect_name,
                               OptResetResult *res) {
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        if (protect_name && !strcmp(de->d_name, protect_name)) continue;
        char child[PATH_MAX];
        if (join_path(child, sizeof(child), dir, de->d_name) != 0) continue;
        remove_tree(child, 1, 1, res);
    }
    closedir(d);
}

static void scan_data_dir(const char *data_dir, int count_inline_addons,
                          OptUsage *u) {
    DIR *d = opendir(data_dir);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char child[PATH_MAX];
        if (join_path(child, sizeof(child), data_dir, de->d_name) != 0)
            continue;
        struct stat st;
        if (lstat(child, &st) != 0) continue;

        if (S_ISDIR(st.st_mode)) {
            if (!strcmp(de->d_name, "cache") ||
                !strcmp(de->d_name, "cover-cache")) {
                u->cache_bytes += walk_bytes(child, 1);
            } else if (count_inline_addons && !strcmp(de->d_name, "addons")) {
                u->addons_bytes += walk_bytes(child, 1);
            } else if (!strcmp(de->d_name, "frontends") ||
                       !strcmp(de->d_name, "bluetooth") ||
                       !strcmp(de->d_name, "web")) {
                u->settings_bytes += walk_bytes(child, 1);
            } else if (!strcmp(de->d_name, "wifi")) {
                scan_mixed_subdir(child, "modules", &u->settings_bytes,
                                  &u->system_bytes);
            } else if (!strcmp(de->d_name, "eq")) {
                scan_mixed_subdir(child, "stock_sg.bin", &u->settings_bytes,
                                  &u->system_bytes);
            } else {
                /* bt/, dac/, ssh/, and any unknown dirs stay protected. */
                u->system_bytes += walk_bytes(child, 1);
            }
        } else {
            unsigned long long sz = stat_disk_bytes(&st);
            if (is_cache_file(de->d_name)) u->cache_bytes += sz;
            else if (is_library_file(de->d_name)) u->library_bytes += sz;
            else if (is_settings_file(de->d_name)) u->settings_bytes += sz;
            else u->system_bytes += sz;
        }
    }
    closedir(d);
}

int opt_state_scan_at(const char *opt_root, const char *data_dir,
                      const char *addons_dir, OptUsage *out) {
    if (!out || !opt_root || !opt_root[0] || !data_dir || !data_dir[0])
        return -1;
    memset(out, 0, sizeof(*out));
    snprintf(out->root_path, sizeof(out->root_path), "%s", opt_root);

    struct statvfs v;
    if (statvfs(opt_root, &v) == 0) {
        unsigned long long total = (unsigned long long)v.f_blocks * v.f_frsize;
        unsigned long long avail = (unsigned long long)v.f_bavail * v.f_frsize;
        out->total_bytes = total;
        out->free_bytes = avail;
        out->used_bytes = total > avail ? total - avail : 0ULL;
        out->available = 1;
    }

    int split_layout = strcmp(opt_root, data_dir) != 0;
    if (!split_layout) {
        scan_data_dir(data_dir, 1, out);
        return out->available ? 0 : -1;
    }

    /* Full /opt3 partition layout:
     *   <opt_root>/musicOS/data     -> categorized user/runtime data
     *   <opt_root>/musicOS/addons   -> installed codec/system add-ons
     *   <opt_root>/musicOS/<other>  -> firmware slots (rootfs-a/b.ext4, p8.img)
     *   <opt_root>/<other>          -> stock factory data (prein_data, etc.) */
    DIR *d = opendir(opt_root);
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
            char child[PATH_MAX];
            if (join_path(child, sizeof(child), opt_root, de->d_name) != 0)
                continue;
            if (!strcmp(de->d_name, "musicOS")) {
                DIR *md = opendir(child);
                if (!md) continue;
                struct dirent *mde;
                while ((mde = readdir(md)) != NULL) {
                    if (!strcmp(mde->d_name, ".") ||
                        !strcmp(mde->d_name, ".."))
                        continue;
                    char mchild[PATH_MAX];
                    if (join_path(mchild, sizeof(mchild), child,
                                  mde->d_name) != 0)
                        continue;
                    if (!strcmp(mde->d_name, "data"))
                        scan_data_dir(mchild, 0, out);
                    else if (!strcmp(mde->d_name, "addons"))
                        out->addons_bytes += walk_bytes(mchild, 1);
                    else
                        out->firmware_bytes += walk_bytes(mchild, 1);
                }
                closedir(md);
            } else {
                out->system_bytes += walk_bytes(child, 1);
            }
        }
        closedir(d);
    }

    /* If a caller placed data_dir or addons_dir outside <opt_root>/musicOS,
     * still account for them cleanly. */
    char expected_data[PATH_MAX], expected_addons[PATH_MAX];
    snprintf(expected_data, sizeof(expected_data), "%s/musicOS/data", opt_root);
    snprintf(expected_addons, sizeof(expected_addons), "%s/musicOS/addons",
             opt_root);
    if (strcmp(data_dir, expected_data) != 0) scan_data_dir(data_dir, 0, out);
    if (addons_dir && addons_dir[0] && strcmp(addons_dir, expected_addons) != 0)
        out->addons_bytes += walk_bytes(addons_dir, 1);

    return out->available ? 0 : -1;
}

int opt_state_scan(OptUsage *out) {
    char opt_root[256], data_dir[256], addons_dir[256];
    resolve_default_roots(opt_root, sizeof(opt_root), data_dir,
                          sizeof(data_dir), addons_dir, sizeof(addons_dir));
    return opt_state_scan_at(opt_root, data_dir, addons_dir, out);
}

int opt_state_reset_at(const char *opt_root, const char *data_dir,
                       const char *addons_dir, unsigned mask,
                       OptResetResult *out) {
    (void)opt_root;
    if (!data_dir || !data_dir[0]) return -1;
    mask &= OPT_RESET_ALL_MASK;
    if (mask == 0) return -1;

    OptResetResult res;
    memset(&res, 0, sizeof(res));
    res.mask = mask;

    DIR *d = opendir(data_dir);
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
            char child[PATH_MAX];
            if (join_path(child, sizeof(child), data_dir, de->d_name) != 0)
                continue;
            struct stat st;
            if (lstat(child, &st) != 0) continue;

            if (S_ISDIR(st.st_mode)) {
                if ((mask & OPT_RESET_CACHE) &&
                    (!strcmp(de->d_name, "cache") ||
                     !strcmp(de->d_name, "cover-cache"))) {
                    remove_tree(child, 0, 1, &res);
                } else if (mask & OPT_RESET_SETTINGS) {
                    if (!strcmp(de->d_name, "frontends") ||
                        !strcmp(de->d_name, "bluetooth") ||
                        !strcmp(de->d_name, "web")) {
                        remove_tree(child, 0, 1, &res);
                    } else if (!strcmp(de->d_name, "wifi")) {
                        reset_mixed_subdir(child, "modules", &res);
                    } else if (!strcmp(de->d_name, "eq")) {
                        reset_mixed_subdir(child, "stock_sg.bin", &res);
                    }
                }
            } else {
                int want_unlink = 0;
                if ((mask & OPT_RESET_CACHE) && is_cache_file(de->d_name))
                    want_unlink = 1;
                else if ((mask & OPT_RESET_LIBRARY) &&
                         is_library_file(de->d_name))
                    want_unlink = 1;
                else if ((mask & OPT_RESET_SETTINGS) &&
                         is_settings_file(de->d_name))
                    want_unlink = 1;
                if (want_unlink) {
                    unsigned long long sz = stat_disk_bytes(&st);
                    if (unlink(child) == 0) {
                        res.freed_bytes += sz;
                        res.deleted_files++;
                    } else if (errno != ENOENT) {
                        res.errors++;
                    }
                }
            }
        }
        closedir(d);
    }

    if ((mask & OPT_RESET_ADDONS) && addons_dir && addons_dir[0]) {
        struct stat ast;
        if (lstat(addons_dir, &ast) == 0 && S_ISDIR(ast.st_mode))
            remove_tree(addons_dir, 0, 1, &res);
    }

    sync();
    LOG_I("opt_state", "reset mask=0x%x freed=%llu files=%d errors=%d\n",
          mask, res.freed_bytes, res.deleted_files, res.errors);
    if (out) *out = res;
    return res.errors == 0 ? 0 : -1;
}

int opt_state_reset(unsigned mask, OptResetResult *out) {
    char opt_root[256], data_dir[256], addons_dir[256];
    resolve_default_roots(opt_root, sizeof(opt_root), data_dir,
                          sizeof(data_dir), addons_dir, sizeof(addons_dir));
    return opt_state_reset_at(opt_root, data_dir, addons_dir, mask, out);
}
