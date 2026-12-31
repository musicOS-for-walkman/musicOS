/* app/fsutil.h - small file helpers shared by the config writers.
 *
 * Every module that persists a few keys had grown its own "write path.tmp,
 * fflush+fsync, fclose, rename" block (session, volume, power, storage, bt,
 * settings, eq, cover cache).  The copies drifted, and none of them synced the
 * parent directory after rename - so a power cut could still lose the new file
 * on a filesystem that had not committed the directory entry.
 *
 * Rules:
 *   - anything that must survive a power cut uses fsutil_write_atomic*();
 *   - sysfs/procfs nodes use fsutil_write_text() (no rename, no fsync);
 *   - key=value lines are parsed with fsutil_split_kv() so trimming and
 *     comment handling are identical everywhere;
 *   - every child process is started through proc_spawn()/proc_run()/
 *     proc_system(), never through a bare fork()+exec or system().
 */
#ifndef PLAYER_APP_FSUTIL_H
#define PLAYER_APP_FSUTIL_H

#include <stddef.h>
#include <sys/types.h>

/* Replace `path` atomically: write `path.tmp`, fsync it, rename over `path`
 * and fsync the containing directory.  Returns 0 on success. */
int fsutil_write_atomic(const char *path, const void *data, size_t len);

/* Same, with a printf-formatted body (bounded to ~1 KiB). */
int fsutil_write_atomic_fmt(const char *path, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));

/* Plain write for sysfs/procfs/control nodes: no temp file, no rename. */
int fsutil_write_text(const char *path, const char *text);

/* Read a whole small file, NUL-terminate it and trim trailing whitespace.
 * Returns the resulting length, or -1. */
int fsutil_read_text(const char *path, char *out, size_t cap);

/* mkdir -p.  Returns 0 when the directory exists afterwards. */
int fsutil_mkdir_p(const char *path);

/* 1 when `target` is a mount point in this namespace (parsed from
 * /proc/self/mountinfo).  umount(2) can report success while another
 * reference to the same filesystem stays mounted as a bind/nested mount, so
 * callers that must free a block device check the table instead of the
 * return code alone. */
int fsutil_mount_present(const char *target);

/* 1 when any mount in this namespace uses the same block device as `devpath`
 * (matched on the mountinfo `major:minor` field, not the path), i.e. the
 * device is still referenced under another mount point such as a bind mount.
 * Non-block or missing paths return 0: the caller only asks "is this same
 * device still mounted anywhere".  Host builds without /proc return 0. */
int fsutil_device_mounted(const char *devpath);

/* Split "  key = value  \r\n" in place.  Returns 0 and fills the key and
 * value pointers with the trimmed strings; -1 for blank/comment lines and
 * lines without '='. */
int fsutil_split_kv(char *line, char **key, char **value);

/* Canonical containment check for destructive operations: resolve `path` and
 * `root` with realpath() and require `path` to be a *strict* descendant of
 * `root`.  Both must exist.  Returns 1 and, when `out` is non-NULL, copies the
 * canonical path into it (truncation counts as failure); 0 otherwise.
 *
 * String prefix matching is not enough: the browser lists directories with
 * stat() (symlinks followed), so "/music/link/x" is a legal-looking string
 * under "/music" while it really is "/data/x" when "link" is a symlink.
 * nftw(FTW_PHYS) only refuses links met during the walk, not the ancestors of
 * the start path.  Callers should walk the canonical path this returns. */
int fsutil_path_within(const char *path, const char *root, char *out,
                       size_t cap);

/* ---- child processes ------------------------------------------------- */

/* `provider` is a static long-lived daemon that must outlive the player. */
#define PROC_SPAWN_DETACH 0x1u
/* Wire stdin/stdout/stderr to /dev/null before exec. */
#define PROC_SPAWN_QUIET  0x2u

/* fork + exec `path` with `argv`.  Before the exec every descriptor >= 3 is
 * closed, so a child can never inherit the touch-panel EVIOCGRAB, the
 * /dev/alarm handle, an ALSA fd or a libMali handle.  An orphaned `adbd` or
 * guard holding a grabbed evdev makes the next player instance fail with
 * -EBUSY and leaves the panel dead until reboot (2026-11-24 review SYS-01);
 * closing only our own fds is not enough because third-party libraries open
 * descriptors we do not track.
 *
 * Returns the child pid (>0) or -1 with errno set.  The caller still owns the
 * child: reap it (hang-dump does) or let init adopt it (`DETACH`). */
/* 1 when a live (non-zombie) process with this comm name exists. */
int fsutil_process_alive(const char *name);

/* Spawn `path` without going through a shell.
 *
 * Without PROC_SPAWN_DETACH this returns the child's pid (> 0): the caller owns
 * it and must waitpid() it.
 *
 * With PROC_SPAWN_DETACH the daemon is a *grandchild* that init adopts, so the
 * returned value is only a success indicator: 0 on success, -1 on failure
 * (errno set).  The intermediate child is reaped here.  Never pass the result
 * to waitpid()/kill() - there is no handle on the daemon. */
pid_t proc_spawn(const char *path, char *const argv[], unsigned flags);

/* Like proc_spawn(), but drops privileges in the child before exec when
 * `uid != (uid_t)-1` and the parent runs as root (euid == 0).  Sets
 * supplementary groups (`supp_gids`), primary `gid`, and `uid` in order so
 * non-root services like musicos-webd inherit AID_INET (3003) and media/RPC
 * groups without going through a shell. */
pid_t proc_spawn_as(const char *path, char *const argv[], unsigned flags,
                    uid_t uid, gid_t gid, const gid_t *supp_gids,
                    size_t n_supp);

/* Extended spawn options (RFC-0004): sets nice_val and rlimit_nofile in the
 * child BEFORE dropping privileges, and optionally passes an explicit envp. */
typedef struct {
    uid_t uid;              /* (uid_t)-1 = keep current */
    gid_t gid;              /* (gid_t)-1 = keep current */
    const gid_t *supp_gids;
    size_t n_supp;
    int has_nice;
    int nice_val;           /* e.g. -10 set before setuid() */
    unsigned rlimit_nofile; /* 0 = unchanged */
    char *const *envp;      /* NULL = inherit parent environ */
} ProcSpawnOpts;

pid_t proc_spawn_opts(const char *path, char *const argv[], unsigned flags,
                      const ProcSpawnOpts *opts);

/* proc_spawn() + waitpid().  Returns the exit status (0..255), or -1 when the
 * child could not be started.  A signal-terminated child also reads as -1. */
int proc_run(const char *path, char *const argv[], unsigned flags);

/* system() replacement: `/bin/sh -c cmd`, descriptors >= 3 closed, waits.
 * Returns the raw wait status like system(), so WIFEXITED()/WEXITSTATUS()
 * keep working, or -1.  Daemons must use proc_spawn(): a shell wrapper makes
 * the pid the caller sees the sh, not the daemon. */
int proc_system(const char *cmd);

#endif /* PLAYER_APP_FSUTIL_H */
