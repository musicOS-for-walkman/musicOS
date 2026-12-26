/* daemon/airplay/ipc.c - AF_UNIX NDJSON client & parser for musicos-airplayd. */
#define _GNU_SOURCE
#include "daemon/airplay/private.h"

#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

int airplay_ipc_connect(const char *path) {
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", path);
    if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

int airplay_ipc_rpc(int fd, const char *req_line, char *resp, size_t resp_cap,
                    int timeout_ms) {
    if (fd < 0) return -1;
    size_t len = strlen(req_line);
    size_t off = 0;
    while (off < len) {
        ssize_t n = send(fd, req_line + off, len - off, MSG_NOSIGNAL);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            return -1;
        }
        off += (size_t)n;
    }
    size_t rlen = 0;
    struct timespec ts0;
    clock_gettime(CLOCK_MONOTONIC, &ts0);
    uint64_t deadline = (uint64_t)ts0.tv_sec * 1000ULL +
                        (uint64_t)ts0.tv_nsec / 1000000ULL +
                        (uint64_t)timeout_ms;

    while (rlen + 1 < resp_cap) {
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        uint64_t now_ms = (uint64_t)now.tv_sec * 1000ULL +
                          (uint64_t)now.tv_nsec / 1000000ULL;
        if (now_ms >= deadline) return -1;
        struct pollfd pfd = { .fd = fd, .events = POLLIN };
        int pr = poll(&pfd, 1, (int)(deadline - now_ms));
        if (pr <= 0) return -1;
        ssize_t n = recv(fd, resp + rlen, resp_cap - 1 - rlen, 0);
        if (n <= 0) return -1;
        rlen += (size_t)n;
        resp[rlen] = 0;
        char *nl = strchr(resp, '\n');
        if (nl) {
            *nl = 0;
            return 0;
        }
    }
    return -1;
}

void airplay_ipc_json_esc(const char *in, char *out, size_t cap) {
    size_t o = 0;
    for (const char *p = in ? in : ""; *p && o + 2 < cap; p++) {
        if (*p == '"' || *p == '\\') { out[o++] = '\\'; out[o++] = *p; }
        else if ((unsigned char)*p >= 0x20) out[o++] = *p;
    }
    out[o] = 0;
}

int airplay_ipc_jget_str(const char *obj, const char *key, char *out, size_t cap) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\":\"", key);
    const char *p = strstr(obj, pat);
    if (!p) return -1;
    p += strlen(pat);
    size_t o = 0;
    while (*p && *p != '"' && o + 1 < cap) {
        if (*p == '\\' && p[1]) p++;
        out[o++] = *p++;
    }
    out[o] = 0;
    return 0;
}

int airplay_ipc_jget_int(const char *obj, const char *key, int defv) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\":", key);
    const char *p = strstr(obj, pat);
    if (!p) return defv;
    p += strlen(pat);
    while (*p == ' ') p++;
    if (!strncmp(p, "true", 4)) return 1;
    if (!strncmp(p, "false", 5)) return 0;
    return atoi(p);
}

void airplay_ipc_parse_devices(const char *resp, AirplayPeer *out, int *count,
                               const char *connected_id) {
    *count = 0;
    const char *arr = strstr(resp, "\"devices\":[");
    if (!arr) return;
    const char *p = arr + 11;
    while (*p && *count < AIRPLAY_MAX_PEERS) {
        const char *ob = strchr(p, '{');
        if (!ob) break;
        const char *cb = strchr(ob, '}');
        if (!cb) break;
        char item[512];
        size_t len = (size_t)(cb - ob + 1);
        if (len >= sizeof(item)) len = sizeof(item) - 1;
        memcpy(item, ob, len);
        item[len] = 0;

        AirplayPeer *d = &out[*count];
        memset(d, 0, sizeof(*d));
        airplay_ipc_jget_str(item, "id", d->id, sizeof(d->id));
        airplay_ipc_jget_str(item, "name", d->name, sizeof(d->name));
        airplay_ipc_jget_str(item, "ip", d->ip, sizeof(d->ip));
        airplay_ipc_jget_str(item, "model", d->model, sizeof(d->model));
        d->port = (uint16_t)airplay_ipc_jget_int(item, "port", 7000);
        d->acl = airplay_ipc_jget_int(item, "acl", -1);
        d->requires_pw = airplay_ipc_jget_int(item, "pw", 0);
        d->is_airplay2 = airplay_ipc_jget_int(item, "ap2", 1);
        d->connected = (connected_id && connected_id[0] &&
                        strcmp(d->id, connected_id) == 0) ? 1 : 0;
        if (d->id[0] && d->ip[0] && d->port > 0) (*count)++;
        p = cb + 1;
    }
}
