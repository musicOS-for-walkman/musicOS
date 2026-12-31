/* daemon/web/revoke.c - see revoke.h. */
#define _GNU_SOURCE
#include "daemon/web/revoke.h"
#include "daemon/web/sync_hosts.h"
#include "shared/log.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* The directory belongs to the unprivileged service user: unlink() never
 * follows a link found there. */
static int remove_file(const char *dir, const char *name) {
    char path[320];
    int n = snprintf(path, sizeof(path), "%s/%s", dir, name);
    if (n < 0 || (size_t)n >= sizeof(path)) return -ENAMETOOLONG;
    if (unlink(path) == 0 || errno == ENOENT) return 0;
    return -errno;
}

int web_revoke_stored(const char *data_dir) {
    web_sync_hosts_clear();
    (void)remove_file(data_dir, "sync_hosts.json");
    int rc = remove_file(data_dir, "sessions.json");
    if (rc == 0) {
        /* A power cut must not bring the file back. */
        int fd = open(data_dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (fd >= 0) {
            if (fsync(fd) != 0) rc = -errno;
            close(fd);
        } else if (errno != ENOENT) {
            rc = -errno;
        }
    }
    if (rc == 0) LOG_I("web", "revoked all stored approvals\n");
    else LOG_I("web", "cannot revoke stored approvals: %s\n", strerror(-rc));
    return rc;
}
