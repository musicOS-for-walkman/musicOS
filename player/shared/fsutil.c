/* app/fsutil.c - see app/fsutil.h. */
#define _GNU_SOURCE
#include "fsutil.h"

#include "log.h"

#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <limits.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#ifndef MUSICOS_WASM
#include <dirent.h>
#include <signal.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#endif

#ifndef O_DIRECTORY
#define O_DIRECTORY 0
#endif

static int write_all(int fd, const void *data, size_t len) {
    const char *p = (const char *)data;
    size_t done = 0;
    while (done < len) {
        ssize_t w = write(fd, p + done, len - done);
        if (w < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (w == 0) return -1;
        done += (size_t)w;
    }
    return 0;
}

/* The rename is only durable once the directory entry is on disk.  Filesystems
 * that do not support fsync on a directory (or bind mounts) just skip it. */
static void fsync_parent(const char *path) {
    char dir[PATH_MAX];
    const char *slash = strrchr(path, '/');
    if (!slash) {
        snprintf(dir, sizeof(dir), ".");
    } else if (slash == path) {
        snprintf(dir, sizeof(dir), "/");
    } else {
        size_t n = (size_t)(slash - path);
        if (n >= sizeof(dir)) return;
        memcpy(dir, path, n);
        dir[n] = 0;
    }
    int fd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) return;
    if (fsync(fd) != 0 && errno != EINVAL && errno != EROFS)
        LOG_D("fs", "fsync %s: %s\n", dir, strerror(errno));
    close(fd);
}

int fsutil_write_atomic(const char *path, const void *data, size_t len) {
    if (!path || !path[0] || (!data && len > 0)) return -1;
    char tmp[PATH_MAX];
    if (snprintf(tmp, sizeof(tmp), "%s.tmp", path) >= (int)sizeof(tmp))
        return -1;

    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) {
        LOG_D("fs", "open %s: %s\n", tmp, strerror(errno));
        return -1;
    }
    int ok = write_all(fd, data, len) == 0 && fsync(fd) == 0;
    if (close(fd) != 0) ok = 0;
    if (!ok) {
        unlink(tmp);
        return -1;
    }
    if (rename(tmp, path) != 0) {
        LOG_D("fs", "rename %s: %s\n", path, strerror(errno));
        unlink(tmp);
        return -1;
    }
    fsync_parent(path);
    return 0;
}

int fsutil_write_atomic_fmt(const char *path, const char *fmt, ...) {
    char buf[1280];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n < 0 || n >= (int)sizeof(buf)) return -1;
    return fsutil_write_atomic(path, buf, (size_t)n);
}

int fsutil_write_text(const char *path, const char *text) {
    if (!path || !text) return -1;
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    int ok = write_all(fd, text, strlen(text));
    if (close(fd) != 0) ok = -1;
    return ok;
}

int fsutil_read_text(const char *path, char *out, size_t cap) {
    if (!path || !out || cap == 0) return -1;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    size_t done = 0;
    while (done + 1 < cap) {
        ssize_t n = read(fd, out + done, cap - 1 - done);
        if (n < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return -1;
        }
        if (n == 0) break;
        done += (size_t)n;
    }
    close(fd);
    out[done] = 0;
    while (done > 0) {
        char c = out[done - 1];
        if (c != '\n' && c != '\r' && c != ' ' && c != '\t') break;
        out[--done] = 0;
    }
    return (int)done;
}

int fsutil_mkdir_p(const char *path) {
    if (!path || !path[0]) return -1;
    char buf[PATH_MAX];
    size_t n = strlen(path);
    if (n >= sizeof(buf)) return -1;
    memcpy(buf, path, n + 1);
    for (char *p = buf + 1; *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        if (mkdir(buf, 0755) != 0 && errno != EEXIST) return -1;
        *p = '/';
    }
    if (mkdir(buf, 0755) != 0 && errno != EEXIST) return -1;
    return 0;
}

static int kv_space(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

int fsutil_split_kv(char *line, char **key, char **value) {
    if (!line || !key || !value) return -1;
    char *s = line;
    while (kv_space(*s)) s++;
    if (!*s || *s == '#') return -1;
    char *eq = strchr(s, '=');
    if (!eq) return -1;
    char *kend = eq;
    while (kend > s && kv_space(kend[-1])) kend--;
    *kend = 0;
    char *v = eq + 1;
    while (kv_space(*v)) v++;
    size_t n = strlen(v);
    while (n > 0 && kv_space(v[n - 1])) v[--n] = 0;
    if (!*s) return -1;
    *key = s;
    *value = v;
    return 0;
}

int fsutil_path_within(const char *path, const char *root, char *out,
                       size_t cap) {
    if (!path || !path[0] || !root || !root[0]) return 0;
    char real_path[PATH_MAX];
    char real_root[PATH_MAX];
    if (!realpath(path, real_path) || !realpath(root, real_root)) return 0;
    size_t n = strlen(real_root);
    /* Strict descendant: the root itself is never a valid target, and a
     * sibling sharing the prefix ("/music2") must not match. */
    if (strncmp(real_path, real_root, n) != 0) return 0;
    if (real_path[n] != '/' || real_path[n + 1] == '\0') return 0;
    if (out && cap > 0) {
        size_t len = strlen(real_path);
        if (len >= cap) return 0;
        memcpy(out, real_path, len + 1);
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* child processes                                                     */
/* ------------------------------------------------------------------ */
#ifndef MUSICOS_WASM

/* Close every descriptor >= 3 except `keep_a`/`keep_b`.
 *
 * Enumerate /proc/self/fd instead of looping to a fixed limit: the highest
 * descriptor here is set by ALSA, SQLite and Mali, and close_range(2) does not
 * exist on the 3.10 device kernel.  This runs in a forked child of a
 * *multi-threaded* process, where only async-signal-safe calls are allowed:
 * opendir()/readdir() malloc, and a malloc lock held by another thread at fork
 * time deadlocks the child forever.  getdents64 into a stack buffer is safe,
 * and it also removes the old 512-descriptor cap (2026-11-26 review P1-04). */
static void close_inherited(int keep_a, int keep_b) {
    int dfd = open("/proc/self/fd", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dfd < 0) {
        for (int fd = 3; fd < 1024; fd++)
            if (fd != keep_a && fd != keep_b) close(fd);
        return;
    }
    char buf[2048] __attribute__((aligned(8)));
    for (;;) {
        long nread = syscall(SYS_getdents64, dfd, buf, sizeof(buf));
        if (nread <= 0) break;
        for (long off = 0; off < nread;) {
            struct linux_dirent64 {
                uint64_t d_ino;
                int64_t d_off;
                unsigned short d_reclen;
                unsigned char d_type;
                char d_name[];
            } *de = (struct linux_dirent64 *)(buf + off);
            off += de->d_reclen;
            if (de->d_reclen == 0) break;
            long v = 0;
            const char *p = de->d_name;
            if (!*p) continue;
            int ok = 1;
            for (; *p; p++) {
                if (*p < '0' || *p > '9') { ok = 0; break; }
                v = v * 10 + (*p - '0');
                if (v > INT_MAX) { ok = 0; break; }
            }
            if (!ok || v < 3) continue;
            if ((int)v == dfd || (int)v == keep_a || (int)v == keep_b) continue;
            close((int)v);
        }
    }
    close(dfd);
}

/* 1 when a process with this comm/name is alive AND runnable: a zombie still
 * has /proc/<pid>/comm, so testing comm alone made a dead daemon look alive and
 * suppressed the restart (2026-11-26 review P1-04). */
int fsutil_process_alive(const char *name) {
    if (!name || !name[0]) return 0;
    DIR *d = opendir("/proc");
    if (!d) return 0;
    struct dirent *de;
    int found = 0;
    while (!found && (de = readdir(d)) != NULL) {
        if (de->d_name[0] < '0' || de->d_name[0] > '9') continue;
        char path[300];
        snprintf(path, sizeof(path), "/proc/%s/stat", de->d_name);
        char stat[512];
        if (fsutil_read_text(path, stat, sizeof(stat)) != 0) continue;
        /* "pid (comm) state ..." - comm may contain spaces/parens, so split on
         * the last ')'. */
        char *rp = strrchr(stat, ')');
        if (!rp || rp[1] != ' ') continue;
        char state = rp[2];
        if (state == 'Z' || state == 'X') continue;
        /* comm in stat is truncated to 15 chars; compare via comm file too. */
        snprintf(path, sizeof(path), "/proc/%s/comm", de->d_name);
        char comm[64] = "";
        if (fsutil_read_text(path, comm, sizeof(comm)) != 0) continue;
        size_t n = strlen(comm);
        while (n && (comm[n - 1] == '\n' || comm[n - 1] == '\r')) comm[--n] = 0;
        if (strcmp(comm, name) == 0) found = 1;
    }
    closedir(d);
    return found;
}

pid_t proc_spawn(const char *path, char *const argv[], unsigned flags) {
    return proc_spawn_as(path, argv, flags, (uid_t)-1, (gid_t)-1, NULL, 0);
}

pid_t proc_spawn_as(const char *path, char *const argv[], unsigned flags,
                    uid_t uid, gid_t gid, const gid_t *supp_gids,
                    size_t n_supp) {
    ProcSpawnOpts opts;
    memset(&opts, 0, sizeof(opts));
    opts.uid = uid;
    opts.gid = gid;
    opts.supp_gids = supp_gids;
    opts.n_supp = n_supp;
    return proc_spawn_opts(path, argv, flags, &opts);
}

pid_t proc_spawn_opts(const char *path, char *const argv[], unsigned flags,
                      const ProcSpawnOpts *opts) {
    if (!path || !path[0] || !argv || !argv[0]) {
        errno = EINVAL;
        return -1;
    }
    uid_t uid = opts ? opts->uid : (uid_t)-1;
    gid_t gid = opts ? opts->gid : (gid_t)-1;
    const gid_t *supp_gids = opts ? opts->supp_gids : NULL;
    size_t n_supp = opts ? opts->n_supp : 0;
    int has_nice = opts ? opts->has_nice : 0;
    int nice_val = opts ? opts->nice_val : 0;
    unsigned rlimit_nofile = opts ? opts->rlimit_nofile : 0;
    char *const *envp = opts ? opts->envp : NULL;

    /* The write end is close-on-exec, so a successful execv leaves the parent
     * reading EOF while an execv failure still delivers errno. */
    int errp[2] = { -1, -1 };
    if (pipe2(errp, O_CLOEXEC) != 0) errp[0] = errp[1] = -1;

    int drop_priv = (uid != (uid_t)-1 && geteuid() == 0);
    pid_t p = fork();
    if (p < 0) {
        int saved = errno;
        if (errp[0] >= 0) close(errp[0]);
        if (errp[1] >= 0) close(errp[1]);
        errno = saved;
        return -1;
    }
    if (p == 0) {
        if (flags & PROC_SPAWN_DETACH) {
            if (setsid() < 0) _exit(127);
            /* Second fork: the grandchild is adopted by init, so this process
             * never has to reap a daemon that outlives it and a SIGCHLD
             * handler cannot accidentally collect it (P1-04). */
            pid_t g = fork();
            if (g < 0) _exit(127);
            if (g > 0) _exit(0);
        }
        /* A dead parent must not kill the daemon that is about to replace this
         * process, and a write to a closed pipe must kill it. */
        signal(SIGPIPE, SIG_DFL);
        signal(SIGCHLD, SIG_DFL);
        if (flags & PROC_SPAWN_QUIET) {
            int dn = open("/dev/null", O_RDWR | O_CLOEXEC);
            if (dn >= 0) {
                if (dup2(dn, 0) < 0 || dup2(dn, 1) < 0 || dup2(dn, 2) < 0)
                    _exit(127);
                /* dup2() onto an fd that was already 0/1/2 is a no-op and the
                 * O_CLOEXEC from open() would close it on exec. */
                for (int fd = 0; fd < 3; fd++)
                    (void)fcntl(fd, F_SETFD, 0);
                if (dn > 2) close(dn);
            }
        }
        close_inherited(errp[1], -1);
        /* Raise priority before setuid() since unprivileged users lack CAP_SYS_NICE. */
        if (has_nice) (void)setpriority(PRIO_PROCESS, 0, nice_val);
        if (rlimit_nofile > 0) {
            struct rlimit rl = { (rlim_t)rlimit_nofile, (rlim_t)rlimit_nofile };
            (void)setrlimit(RLIMIT_NOFILE, &rl);
        }
        if (drop_priv) {
            if (setgroups(n_supp, n_supp > 0 ? supp_gids : NULL) != 0 ||
                setgid(gid != (gid_t)-1 ? gid : (gid_t)uid) != 0 ||
                setuid(uid) != 0) {
                int e = errno;
                if (errp[1] >= 0) {
                    ssize_t ignored = write(errp[1], &e, sizeof(e));
                    (void)ignored;
                }
                _exit(127);
            }
        }
        if (envp) execve(path, argv, envp);
        else execv(path, argv);
        int e = errno;
        if (errp[1] >= 0) {
            ssize_t ignored = write(errp[1], &e, sizeof(e));
            (void)ignored;
        }
        _exit(127);
    }

    if (errp[1] >= 0) close(errp[1]);
    int e = 0;
    ssize_t r = 0;
    if (errp[0] >= 0) {
        do {
            r = read(errp[0], &e, sizeof(e));
        } while (r < 0 && errno == EINTR);
        close(errp[0]);
    }
    if (r == (ssize_t)sizeof(e)) {
        /* execv failed: the child is exiting on its own, reap it here so it
         * cannot linger as a zombie if the caller ignores the failure. */
        while (waitpid(p, NULL, 0) < 0 && errno == EINTR) { }
        errno = e;
        return -1;
    }
    if (flags & PROC_SPAWN_DETACH) {
        /* The intermediate child exits as soon as it has forked the daemon
         * that init adopts.  Nobody else can reap it, and it is not the
         * daemon's pid, so the parent must collect it here - every successful
         * detached spawn used to leave one <defunct> under the player
         * (2026-11-26 follow-up review F-02). */
        while (waitpid(p, NULL, 0) < 0 && errno == EINTR) { }
        return 0;
    }
    return p;
}

int proc_run(const char *path, char *const argv[], unsigned flags) {
    pid_t p = proc_spawn(path, argv, flags);
    if (p < 0) return -1;
    int st = 0;
    while (waitpid(p, &st, 0) < 0) {
        if (errno == EINTR) continue;
        return -1;
    }
    if (!WIFEXITED(st)) return -1;
    return WEXITSTATUS(st);
}

int fsutil_mount_present(const char *target) {
    if (!target || !target[0]) return 0;
    FILE *f = fopen("/proc/self/mountinfo", "re");
    if (!f) return 0;
    char line[512];
    char mnt[256];
    int found = 0;
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, "%*d %*d %*s %*s %255s", mnt) != 1) continue;
        if (!strcmp(mnt, target)) { found = 1; break; }
    }
    fclose(f);
    return found;
}

int fsutil_device_mounted(const char *devpath) {
#ifdef MUSICOS_WASM
    (void)devpath;   /* the wasm build has no block devices and no /proc */
    return 0;
#else
    if (!devpath || !devpath[0]) return 0;
    struct stat st;
    if (stat(devpath, &st) != 0 || !S_ISBLK(st.st_mode)) return 0;
    unsigned maj = (unsigned)major(st.st_rdev);
    unsigned min = (unsigned)minor(st.st_rdev);
    FILE *f = fopen("/proc/self/mountinfo", "re");
    if (!f) return 0;
    char line[512];
    int found = 0;
    while (fgets(line, sizeof line, f)) {
        unsigned m = 0, n = 0;
        /* mountinfo field 3 is "major:minor"; parse it without relying on
         * the optional fields that follow the mount point. */
        if (sscanf(line, "%*d %*d %u:%u", &m, &n) != 2) continue;
        if (m == maj && n == min) { found = 1; break; }
    }
    fclose(f);
    return found;
#endif
}

int proc_system(const char *cmd) {
    if (!cmd) {
        errno = EINVAL;
        return -1;
    }
    char *const argv[] = { (char *)"sh", (char *)"-c", (char *)cmd, NULL };
    pid_t p = proc_spawn("/bin/sh", argv, 0);
    if (p < 0) return -1;
    int st = 0;
    while (waitpid(p, &st, 0) < 0) {
        if (errno == EINTR) continue;
        return -1;
    }
    return st;
}

#else /* MUSICOS_WASM: no processes or /proc mount table in the browser build. */

int fsutil_process_alive(const char *name) {
    (void)name;
    return 0;
}

int fsutil_mount_present(const char *target) {
    (void)target;
    return 0;
}

int fsutil_device_mounted(const char *devpath) {
    (void)devpath;
    return 0;
}

pid_t proc_spawn(const char *path, char *const argv[], unsigned flags) {
    (void)path;
    (void)argv;
    (void)flags;
    errno = ENOSYS;
    return -1;
}

pid_t proc_spawn_as(const char *path, char *const argv[], unsigned flags,
                    uid_t uid, gid_t gid, const gid_t *supp_gids,
                    size_t n_supp) {
    (void)path;
    (void)argv;
    (void)flags;
    (void)uid;
    (void)gid;
    (void)supp_gids;
    (void)n_supp;
    errno = ENOSYS;
    return -1;
}

pid_t proc_spawn_opts(const char *path, char *const argv[], unsigned flags,
                      const ProcSpawnOpts *opts) {
    (void)path;
    (void)argv;
    (void)flags;
    (void)opts;
    errno = ENOSYS;
    return -1;
}

int proc_run(const char *path, char *const argv[], unsigned flags) {
    (void)path;
    (void)argv;
    (void)flags;
    errno = ENOSYS;
    return -1;
}

int proc_system(const char *cmd) {
    (void)cmd;
    errno = ENOSYS;
    return -1;
}

#endif /* MUSICOS_WASM */
