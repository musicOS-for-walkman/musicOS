/* daemon/dsp/dsp_addon.c - drop-in DSP add-on detection & confirmed execution (RFC-0004).
 *
 * Pre-confirmation scanning strictly uses lstat() and never opens, reads, or
 * parses archive contents.  Mirrors daemon/bt/addon.c (RFC-0003).
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "daemon/dsp/dsp_addon.h"
#include "shared/fsutil.h"
#include "shared/log.h"
#include "shared/wire/dsp_proto.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifndef MUSICOS_WASM
#include <sys/wait.h>
#endif

typedef struct {
    int scanned;
    DspAddonAction pending;
    char provider_id[33];
    char file[64];
    int64_t size;
    int busy;
    DspAddonAction busy_action;
    char busy_provider_id[33];
    char busy_file[64];
    pid_t child_pid;
    char result[16];
    int result_seq;
    char error[128];
} DspAddonState;

static DspAddonState g_addon = {
    .result = "none",
    .child_pid = -1,
};

const char *dsp_addon_action_name(DspAddonAction a) {
    switch (a) {
    case DSP_ADDON_INSTALL: return "install";
    case DSP_ADDON_REMOVE:  return "remove";
    default:                return "none";
    }
}

int dsp_addon_action_parse(const char *name, DspAddonAction *out) {
    if (!name || !out) return -1;
    if (!strcmp(name, "install")) { *out = DSP_ADDON_INSTALL; return 0; }
    if (!strcmp(name, "remove"))  { *out = DSP_ADDON_REMOVE;  return 0; }
    return -1;
}

static const char *dropin_dir(void) {
    const char *env = getenv("MUSICOS_DSP_DROPIN_DIR");
    if (env) return env[0] ? env : NULL;
#ifdef MUSICOS_DEVICE
    return "/contents/musicOS/addons";
#else
    return NULL;
#endif
}

static const char *helper_script_path(void) {
    const char *env = getenv("MUSICOS_DSP_ADDON_SCRIPT");
    if (env && env[0]) return env;
    return "/usr/bin/musicos-dsp-addon";
}

static int build_dropin_path(const char *name, char *out, size_t cap) {
    const char *dir = dropin_dir();
    if (!dir || !dir[0] || !name || !name[0]) return -1;
    int n = snprintf(out, cap, "%s/%s", dir, name);
    return (n > 0 && (size_t)n < cap) ? 0 : -1;
}

/* Parse "dsp-<id>.remove" or "dsp-<id>.tar.gz" into action + validated id. */
static int parse_dropin_name(const char *name, DspAddonAction *act_out,
                             char *id_out, size_t id_cap) {
    if (!name || strncmp(name, "dsp-", 4) != 0) return -1;
    const char *rest = name + 4;
    size_t rlen = strlen(rest);
    DspAddonAction act = DSP_ADDON_NONE;
    size_t id_len = 0;

    if (rlen > 7 && strcmp(rest + rlen - 7, ".remove") == 0) {
        act = DSP_ADDON_REMOVE;
        id_len = rlen - 7;
    } else if (rlen > 7 && strcmp(rest + rlen - 7, ".tar.gz") == 0) {
        act = DSP_ADDON_INSTALL;
        id_len = rlen - 7;
    } else {
        return -1;
    }
    if (id_len == 0 || id_len >= id_cap) return -1;

    char id[33];
    if (id_len >= sizeof(id)) return -1;
    memcpy(id, rest, id_len);
    id[id_len] = '\0';
    if (!dsp_id_valid(id)) return -1;

    snprintf(id_out, id_cap, "%s", id);
    *act_out = act;
    return 0;
}

static void read_reject_log(const char *fname, char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = 0;
    if (!fname || !fname[0]) return;
    char logname[80];
    snprintf(logname, sizeof(logname), "%s.log", fname);
    char path[384];
    if (build_dropin_path(logname, path, sizeof(path)) != 0) return;
    char buf[192];
    if (fsutil_read_text(path, buf, sizeof(buf)) <= 0) return;
    char *nl = strchr(buf, '\n');
    if (nl) *nl = 0;
    const char *s = buf;
    if (!strncmp(s, "rejected:", 9)) {
        s += 9;
        while (*s == ' ' || *s == '\t') s++;
    }
    snprintf(out, cap, "%s", s);
}

static int scan_dropin_locked(int *woke_prompt) {
    if (woke_prompt) *woke_prompt = 0;
    g_addon.scanned = 1;

    DspAddonAction next_act = DSP_ADDON_NONE;
    char next_id[33] = "";
    char next_file[64] = "";
    int64_t next_size = 0;

    const char *dir = dropin_dir();
    if (dir && dir[0]) {
        DIR *d = opendir(dir);
        if (d) {
            struct dirent *de;
            while ((de = readdir(d)) != NULL) {
                DspAddonAction act = DSP_ADDON_NONE;
                char id[33];
                if (parse_dropin_name(de->d_name, &act, id, sizeof(id)) != 0)
                    continue;
                char path[384];
                if (build_dropin_path(de->d_name, path, sizeof(path)) != 0)
                    continue;
                struct stat st;
                if (lstat(path, &st) != 0) continue;

                /* Prefer remove over install; break ties deterministically by id. */
                int better = 0;
                if (next_act == DSP_ADDON_NONE) {
                    better = 1;
                } else if (act == DSP_ADDON_REMOVE && next_act != DSP_ADDON_REMOVE) {
                    better = 1;
                } else if (act == next_act && strcmp(id, next_id) < 0) {
                    better = 1;
                }
                if (better) {
                    next_act = act;
                    snprintf(next_id, sizeof(next_id), "%s", id);
                    snprintf(next_file, sizeof(next_file), "%s", de->d_name);
                    next_size = (act == DSP_ADDON_INSTALL && S_ISREG(st.st_mode))
                                    ? (int64_t)st.st_size
                                    : 0;
                }
            }
            closedir(d);
        }
    }

    int changed = (next_act != g_addon.pending) ||
                  (strcmp(next_id, g_addon.provider_id) != 0) ||
                  (strcmp(next_file, g_addon.file) != 0) ||
                  (next_size != g_addon.size);
    if (changed) {
        int was_same = (next_act == g_addon.pending &&
                        strcmp(next_id, g_addon.provider_id) == 0);
        g_addon.pending = next_act;
        snprintf(g_addon.provider_id, sizeof(g_addon.provider_id), "%s", next_id);
        snprintf(g_addon.file, sizeof(g_addon.file), "%s", next_file);
        g_addon.size = next_size;
        if (next_act != DSP_ADDON_NONE && !was_same) {
            if (woke_prompt) *woke_prompt = 1;
            LOG_I("dsp-addon", "detected pending %s drop-in: %s (id=%s, %lld bytes)\n",
                  dsp_addon_action_name(next_act), g_addon.file,
                  g_addon.provider_id, (long long)g_addon.size);
        }
    }
    return changed;
}

static int reap_child(char *reloaded_id, size_t reloaded_cap) {
#ifdef MUSICOS_WASM
    (void)reloaded_id; (void)reloaded_cap;
    return 0;
#else
    if (!g_addon.busy || g_addon.child_pid <= 0) return 0;
    int status = 0;
    pid_t r = waitpid(g_addon.child_pid, &status, WNOHANG);
    if (r == 0) return 0;
    if (r < 0 && errno == EINTR) return 0;

    int ok = (r > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    DspAddonAction act = g_addon.busy_action;
    char pid_id[33];
    char fname[64];
    snprintf(pid_id, sizeof(pid_id), "%s", g_addon.busy_provider_id);
    snprintf(fname, sizeof(fname), "%s", g_addon.busy_file);

    g_addon.child_pid = -1;
    g_addon.busy = 0;
    g_addon.busy_action = DSP_ADDON_NONE;
    g_addon.busy_provider_id[0] = 0;
    g_addon.busy_file[0] = 0;
    g_addon.error[0] = 0;

    if (ok) {
        snprintf(g_addon.result, sizeof(g_addon.result), "%s",
                 act == DSP_ADDON_REMOVE ? "removed" : "installed");
        if (reloaded_id && reloaded_cap > 0)
            snprintf(reloaded_id, reloaded_cap, "%s", pid_id);
        LOG_I("dsp-addon", "%s '%s' completed successfully\n",
              dsp_addon_action_name(act), pid_id);
    } else {
        snprintf(g_addon.result, sizeof(g_addon.result), "failed");
        if (act == DSP_ADDON_INSTALL)
            read_reject_log(fname, g_addon.error, sizeof(g_addon.error));
        if (!g_addon.error[0])
            snprintf(g_addon.error, sizeof(g_addon.error),
                     act == DSP_ADDON_REMOVE ? "uninstall failed"
                                             : "install failed");
        LOG_I("dsp-addon", "%s '%s' failed: %s\n",
              dsp_addon_action_name(act), pid_id, g_addon.error);
    }
    g_addon.result_seq++;
    return 1;
#endif
}

int dsp_addon_tick(int ums_active, int scan_fs, int *woke_prompt,
                   char *reloaded_id, size_t reloaded_cap) {
    if (woke_prompt) *woke_prompt = 0;
    if (reloaded_id && reloaded_cap > 0) reloaded_id[0] = 0;
    int changed = reap_child(reloaded_id, reloaded_cap);
    if (!g_addon.busy && !ums_active && (scan_fs || changed || !g_addon.scanned)) {
        int woke = 0;
        if (scan_dropin_locked(&woke)) changed = 1;
        if (woke && woke_prompt) *woke_prompt = 1;
    }
    return changed;
}

void dsp_addon_snapshot(DspAddonSnapshot *out) {
    if (!out) return;
    if (!g_addon.scanned && !g_addon.busy)
        (void)scan_dropin_locked(NULL);
    memset(out, 0, sizeof(*out));
    out->pending = g_addon.pending;
    snprintf(out->provider_id, sizeof(out->provider_id), "%s", g_addon.provider_id);
    snprintf(out->file, sizeof(out->file), "%s", g_addon.file);
    out->size = g_addon.size;
    out->busy = g_addon.busy;
    snprintf(out->result, sizeof(out->result), "%s",
             g_addon.result[0] ? g_addon.result : "none");
    out->result_seq = g_addon.result_seq;
    snprintf(out->error, sizeof(out->error), "%s", g_addon.error);
}

static const char *addon_base_dir(void) {
    const char *env = getenv("MUSICOS_DSP_ADDON_DIR");
    if (env && env[0]) return env;
#ifdef MUSICOS_DEVICE
    return "/opt3/musicOS/addons/dsp";
#else
    return NULL;
#endif
}

static int launch_addon_helper(DspAddonAction action, const char *provider_id,
                               const char *fname, char *err_buf, size_t err_cap) {
    const char *script = helper_script_path();
    if (!script || access(script, X_OK) != 0) {
        if (err_buf && err_cap)
            snprintf(err_buf, err_cap, "DSP addon helper script not executable");
        snprintf(g_addon.result, sizeof(g_addon.result), "failed");
        snprintf(g_addon.error, sizeof(g_addon.error),
                 "DSP addon helper script not executable");
        g_addon.result_seq++;
        return -EIO;
    }

    const char *subcmd = (action == DSP_ADDON_REMOVE) ? "apply-remove"
                                                      : "apply-install";
    char *argv[] = { (char *)script, (char *)subcmd, (char *)provider_id, NULL };
    pid_t pid = proc_spawn(script, argv, PROC_SPAWN_QUIET);
    if (pid <= 0) {
        if (err_buf && err_cap)
            snprintf(err_buf, err_cap, "failed to launch %s", subcmd);
        snprintf(g_addon.result, sizeof(g_addon.result), "failed");
        snprintf(g_addon.error, sizeof(g_addon.error),
                 "failed to launch DSP addon helper");
        g_addon.result_seq++;
        return -EIO;
    }

    LOG_I("dsp-addon", "confirmed %s '%s' -> spawned %s %s (pid=%d)\n",
          dsp_addon_action_name(action), provider_id, script, subcmd, (int)pid);
    g_addon.child_pid = pid;
    g_addon.busy = 1;
    g_addon.busy_action = action;
    snprintf(g_addon.busy_provider_id, sizeof(g_addon.busy_provider_id),
             "%s", provider_id);
    snprintf(g_addon.busy_file, sizeof(g_addon.busy_file), "%s",
             fname ? fname : "");
    g_addon.pending = DSP_ADDON_NONE;
    g_addon.provider_id[0] = 0;
    g_addon.file[0] = 0;
    g_addon.size = 0;
    g_addon.error[0] = 0;
    return 0;
}

int dsp_addon_decide(const char *provider_id, DspAddonAction action,
                     int confirm, char *err_buf, size_t err_cap) {
    if (err_buf && err_cap) err_buf[0] = 0;
    if (!provider_id || !dsp_id_valid(provider_id)) {
        if (err_buf && err_cap)
            snprintf(err_buf, err_cap, "invalid provider_id");
        return -EINVAL;
    }
    if (action != DSP_ADDON_INSTALL && action != DSP_ADDON_REMOVE) {
        if (err_buf && err_cap)
            snprintf(err_buf, err_cap, "invalid addon action");
        return -EINVAL;
    }
    if (g_addon.busy) {
        if (err_buf && err_cap)
            snprintf(err_buf, err_cap, "DSP addon operation already in progress");
        return -EBUSY;
    }

    (void)scan_dropin_locked(NULL);
    if (g_addon.pending != action || strcmp(g_addon.provider_id, provider_id) != 0) {
        if (err_buf && err_cap)
            snprintf(err_buf, err_cap, "no matching pending DSP addon request");
        return -ENOENT;
    }

    char fname[64];
    snprintf(fname, sizeof(fname), "%s", g_addon.file);
    char path[384];
    if (build_dropin_path(fname, path, sizeof(path)) != 0) {
        if (err_buf && err_cap)
            snprintf(err_buf, err_cap, "drop-in directory unavailable");
        return -ENOENT;
    }

    if (!confirm) {
        if (unlink(path) != 0) {
            if ((errno == EISDIR || errno == EPERM) && rmdir(path) == 0) {
                /* Removed empty directory named like drop-in entry. */
            } else if (errno != ENOENT) {
                int saved = errno;
                if (err_buf && err_cap)
                    snprintf(err_buf, err_cap, "failed to delete %s: %s",
                             fname, strerror(saved));
                return -EIO;
            }
        }
        LOG_I("dsp-addon", "user cancelled %s for '%s' and deleted %s\n",
              dsp_addon_action_name(action), provider_id, path);
        g_addon.error[0] = 0;
        snprintf(g_addon.result, sizeof(g_addon.result), "discarded");
        g_addon.result_seq++;
        (void)scan_dropin_locked(NULL);
        return 0;
    }

    return launch_addon_helper(action, provider_id, fname, err_buf, err_cap);
}

int dsp_addon_remove_installed(const char *provider_id,
                               char *err_buf, size_t err_cap) {
    if (err_buf && err_cap) err_buf[0] = 0;
    if (!provider_id || !dsp_id_valid(provider_id)) {
        if (err_buf && err_cap)
            snprintf(err_buf, err_cap, "invalid provider_id");
        return -EINVAL;
    }
    if (g_addon.busy) {
        if (err_buf && err_cap)
            snprintf(err_buf, err_cap, "DSP addon operation already in progress");
        return -EBUSY;
    }
    const char *base = addon_base_dir();
    if (!base || !base[0]) {
        if (err_buf && err_cap)
            snprintf(err_buf, err_cap, "DSP addon directory unavailable");
        return -ENOENT;
    }
    char path[384];
    int n = snprintf(path, sizeof(path), "%s/%s", base, provider_id);
    struct stat st;
    if (n <= 0 || (size_t)n >= sizeof(path) || lstat(path, &st) != 0 ||
        !S_ISDIR(st.st_mode)) {
        if (err_buf && err_cap)
            snprintf(err_buf, err_cap, "installed DSP addon not found");
        return -ENOENT;
    }
    return launch_addon_helper(DSP_ADDON_REMOVE, provider_id, "", err_buf, err_cap);
}

void dsp_addon_reset(void) {
#ifndef MUSICOS_WASM
    if (g_addon.busy && g_addon.child_pid > 0)
        (void)waitpid(g_addon.child_pid, NULL, WNOHANG);
#endif
    memset(&g_addon, 0, sizeof(g_addon));
    snprintf(g_addon.result, sizeof(g_addon.result), "none");
    g_addon.child_pid = -1;
}
