/* daemon/web/backend.c - supervises standalone Rust musicos-webd (ADR-0103).
 *
 * Keeps all process spawning, privilege dropping (UID 3020 + GID 3003/3010/3011),
 * Avahi service XML publication, root-owned web.conf persistence, pairing/confirm
 * state, power_inhibit_mem lease, and synchronous storage quiesce under musicosd.
 */
#define _GNU_SOURCE
#include "daemon/web/backend.h"
#include "daemon/web/revoke.h"
#include "daemon/web/sync_hosts.h"
#include "daemon/rpc/rpc_internal.h"
#include "shared/fsutil.h"
#include "shared/log.h"
#include "shared/pathcfg.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define WEBD_UID 3020u
#define WEBD_GID 3020u
#define WEBD_DEFAULT_PORT 8080
#define WEBD_PAIR_TTL_MS (300u * 1000u)
#define WEBD_CONFIRM_DEFAULT_TTL_S 60
#define WEBD_LEASE_MAX_S 600
#define WEBD_AVAHI_SERVICE "/run/avahi/services/walkman-web.service"

static struct {
    int initialized;
    int available;
    char bin_path[256];
    char core_sock[128];
    char data_dir[256];
    char conf_path[256];

    WebMode mode;
    int high_security;
    int port;

    pid_t child_pid;
    char bound_ip[46];
    char wifi_ip[46];
    int wifi_connected;
    char hostname[64];
    char error[128];

    int pair_active;
    char pair_code[16];
    uint32_t pair_deadline_ms;

    int confirm_pending;
    char confirm_id[48];
    char confirm_kind[16];
    char confirm_name[64];
    char confirm_scopes[64];
    char confirm_code[16];
    char confirm_source[64];
    uint32_t confirm_deadline_ms;

    int lease_active;
    uint32_t lease_deadline_ms;

    int quiescing;
    unsigned quiesce_seq;
    unsigned quiesce_acked_id;
    int restart_after_quiesce;
} g_web = {
    .mode = WEB_MODE_OFF,
    .high_security = 1,
    .port = WEBD_DEFAULT_PORT,
    .child_pid = -1,
};

static uint32_t mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u);
}

const char *web_mode_name(WebMode mode) {
    switch (mode) {
    case WEB_MODE_LAN:    return "lan";
    case WEB_MODE_TUNNEL: return "tunnel";
    default:              return "off";
    }
}

int web_mode_parse(const char *s, WebMode *out) {
    if (!s || !out) return -1;
    if (!strcmp(s, "off"))    { *out = WEB_MODE_OFF; return 0; }
    if (!strcmp(s, "lan"))    { *out = WEB_MODE_LAN; return 0; }
    if (!strcmp(s, "tunnel")) { *out = WEB_MODE_TUNNEL; return 0; }
    return -1;
}

static int find_webd_binary(char *out, size_t cap) {
    const char *env = getenv("MUSICOS_WEBD");
    if (env && env[0] && access(env, X_OK) == 0) {
        snprintf(out, cap, "%s", env);
        return 0;
    }
    static const char *const cands[] = {
        "/usr/bin/musicos-webd",
        "../webd/target/debug/musicos-webd",
        "../webd/target/release/musicos-webd",
        "webd/target/debug/musicos-webd",
        "webd/target/release/musicos-webd",
    };
    for (size_t i = 0; i < sizeof(cands) / sizeof(cands[0]); i++) {
        if (access(cands[i], X_OK) == 0) {
            snprintf(out, cap, "%s", cands[i]);
            return 0;
        }
    }
    return -1;
}

static void refresh_hostname(void) {
    if (gethostname(g_web.hostname, sizeof(g_web.hostname) - 1) != 0 ||
        !g_web.hostname[0] || !strcmp(g_web.hostname, "(none)")) {
        snprintf(g_web.hostname, sizeof(g_web.hostname), "musicos");
    }
    g_web.hostname[sizeof(g_web.hostname) - 1] = 0;
}

static const char *device_model_str(void) {
#if defined(MUSICOS_DEVICE_WM1A)
    return "NW-WM1A";
#else
    return "NW-ZX300A";
#endif
}

static void avahi_unpublish(void) {
    if (access(WEBD_AVAHI_SERVICE, F_OK) == 0)
        (void)unlink(WEBD_AVAHI_SERVICE);
}

static void avahi_publish(void) {
    if (g_web.mode != WEB_MODE_LAN || g_web.child_pid <= 0) {
        avahi_unpublish();
        return;
    }
    if (access("/run/avahi/services", W_OK) != 0) return;
    const char *serial = g_web.hostname;
    if (!strncmp(serial, "walkman-", 8) && serial[8]) serial += 8;
    (void)fsutil_write_atomic_fmt(
        WEBD_AVAHI_SERVICE,
        "<?xml version=\"1.0\" standalone=\"no\"?>\n"
        "<!DOCTYPE service-group SYSTEM \"avahi-service.dtd\">\n"
        "<service-group>\n"
        "  <name>musicOS (%s)</name>\n"
        "  <service>\n"
        "    <type>_walkman._tcp</type>\n"
        "    <port>%d</port>\n"
        "    <txt-record>api=1</txt-record>\n"
        "    <txt-record>auth=pair</txt-record>\n"
        "    <txt-record>high_security=%d</txt-record>\n"
        "    <txt-record>model=%s</txt-record>\n"
        "    <txt-record>serial=%s</txt-record>\n"
        "    <txt-record>path=/</txt-record>\n"
        "  </service>\n"
        "</service-group>\n",
        g_web.hostname, g_web.port, g_web.high_security ? 1 : 0,
        device_model_str(), serial);
}

static void config_save(void) {
    if (!g_web.conf_path[0]) return;
    (void)fsutil_write_atomic_fmt(
        g_web.conf_path,
        "mode=%s\nhigh_security=%d\nport=%d\n",
        web_mode_name(g_web.mode),
        g_web.high_security ? 1 : 0,
        g_web.port);
}

static void config_load(void) {
    g_web.mode = WEB_MODE_OFF;
    g_web.high_security = 1;
    g_web.port = WEBD_DEFAULT_PORT;
    if (!g_web.conf_path[0]) return;
    FILE *f = fopen(g_web.conf_path, "re");
    if (!f) return;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        char *k = NULL, *v = NULL;
        if (fsutil_split_kv(line, &k, &v) != 0) continue;
        if (!strcmp(k, "mode")) {
            WebMode m;
            if (web_mode_parse(v, &m) == 0) g_web.mode = m;
        } else if (!strcmp(k, "high_security")) {
            g_web.high_security = atoi(v) ? 1 : 0;
        } else if (!strcmp(k, "port")) {
            int p = atoi(v);
            if (p >= 1024 && p <= 65535) g_web.port = p;
        }
    }
    fclose(f);
}

static int child_is_alive(void) {
    if (g_web.child_pid <= 0) return 0;
    int st = 0;
    pid_t r = waitpid(g_web.child_pid, &st, WNOHANG);
    if (r == 0) return 1;
    g_web.child_pid = -1;
    g_web.bound_ip[0] = 0;
    g_web.lease_active = 0;
    web_sync_hosts_reset();
    avahi_unpublish();
    return 0;
}

static void stop_child(int force_fast) {
    avahi_unpublish();
    if (g_web.child_pid > 0) {
        pid_t pid = g_web.child_pid;
        kill(pid, SIGTERM);
        int tries = force_fast ? 6 : 20;
        int st = 0;
        for (int i = 0; i < tries; i++) {
            pid_t r = waitpid(pid, &st, WNOHANG);
            if (r == pid || r < 0) {
                g_web.child_pid = -1;
                break;
            }
            usleep(50000);
        }
        if (g_web.child_pid > 0) {
            kill(pid, SIGKILL);
            (void)waitpid(pid, &st, 0);
            g_web.child_pid = -1;
        }
        web_sync_hosts_reset();
    }
    g_web.bound_ip[0] = 0;
    g_web.lease_active = 0;
}

static int spawn_child(void) {
    if (g_web.quiescing) return 0;
    if (g_web.mode == WEB_MODE_OFF) return 0;
    if (!g_web.available && find_webd_binary(g_web.bin_path, sizeof(g_web.bin_path)) == 0)
        g_web.available = 1;
    if (!g_web.available) {
        snprintf(g_web.error, sizeof(g_web.error), "musicos-webd binary not found");
        return -1;
    }
    if (g_web.mode == WEB_MODE_LAN && (!g_web.wifi_connected || !g_web.wifi_ip[0])) {
        snprintf(g_web.error, sizeof(g_web.error), "waiting for Wi-Fi connection");
        return 0;
    }

    stop_child(0);
    refresh_hostname();
    (void)fsutil_mkdir_p(g_web.data_dir);
    if (geteuid() == 0) {
        (void)chown(g_web.data_dir, (uid_t)WEBD_UID, (gid_t)WEBD_GID);
        (void)chmod(g_web.data_dir, 0700);
    }

    char port_s[16];
    snprintf(port_s, sizeof(port_s), "%d", g_web.port);
    const char *serial = g_web.hostname;
    if (!strncmp(serial, "walkman-", 8) && serial[8]) serial += 8;

    char *argv[24];
    int argc = 0;
    argv[argc++] = g_web.bin_path;
    argv[argc++] = "--mode";
    argv[argc++] = (char *)web_mode_name(g_web.mode);
    if (g_web.mode == WEB_MODE_LAN) {
        argv[argc++] = "--lan-ip";
        argv[argc++] = g_web.wifi_ip;
    }
    argv[argc++] = "--port";
    argv[argc++] = port_s;
    argv[argc++] = "--core-sock";
    argv[argc++] = g_web.core_sock;
    argv[argc++] = "--data-dir";
    argv[argc++] = g_web.data_dir;
    argv[argc++] = "--internal-root";
    argv[argc++] = (char *)music_root();
    argv[argc++] = "--sd-root";
    argv[argc++] = (char *)music_sd_root();
    argv[argc++] = "--model";
    argv[argc++] = (char *)device_model_str();
    argv[argc++] = "--serial";
    argv[argc++] = (char *)serial;
    argv[argc++] = "--hostname";
    argv[argc++] = g_web.hostname;
    argv[argc] = NULL;

    static const gid_t k_supp[] = { 3003, 3010, 3011 };
    uid_t drop_uid = (geteuid() == 0) ? (uid_t)WEBD_UID : (uid_t)-1;
    gid_t drop_gid = (geteuid() == 0) ? (gid_t)WEBD_GID : (gid_t)-1;
    pid_t pid = proc_spawn_as(g_web.bin_path, argv, PROC_SPAWN_QUIET,
                              drop_uid, drop_gid, k_supp,
                              sizeof(k_supp) / sizeof(k_supp[0]));
    if (pid < 0) {
        snprintf(g_web.error, sizeof(g_web.error), "spawn failed: %s",
                 strerror(errno));
        LOG_I("web", "spawn %s failed: %s\n", g_web.bin_path, strerror(errno));
        return -1;
    }
    g_web.child_pid = pid;
    g_web.error[0] = 0;
    if (g_web.mode == WEB_MODE_LAN)
        snprintf(g_web.bound_ip, sizeof(g_web.bound_ip), "%s", g_web.wifi_ip);
    else
        snprintf(g_web.bound_ip, sizeof(g_web.bound_ip), "127.0.0.1");
    avahi_publish();
    LOG_I("web", "started musicos-webd pid=%d mode=%s ip=%s port=%d\n",
          (int)pid, web_mode_name(g_web.mode), g_web.bound_ip, g_web.port);
    return 0;
}

int web_backend_start(const char *core_sock_path) {
    if (g_web.initialized) return 0;
    g_web.initialized = 1;
    snprintf(g_web.core_sock, sizeof(g_web.core_sock), "%s",
             core_sock_path && core_sock_path[0] ? core_sock_path
                                                 : "/run/musicos/core.sock");
    snprintf(g_web.conf_path, sizeof(g_web.conf_path), "%s/web.conf",
             music_config_dir());
    snprintf(g_web.data_dir, sizeof(g_web.data_dir), "%s/web",
             music_config_dir());
    g_web.available = (find_webd_binary(g_web.bin_path, sizeof(g_web.bin_path)) == 0);
    refresh_hostname();
    config_load();
    if (g_web.mode == WEB_MODE_TUNNEL && g_web.available)
        (void)spawn_child();
    return 0;
}

void web_backend_shutdown(void) {
    stop_child(0);
    g_web.pair_active = 0;
    g_web.pair_code[0] = 0;
    g_web.confirm_pending = 0;
    g_web.quiescing = 0;
    g_web.initialized = 0;
}

int web_backend_set_mode(WebMode mode) {
    g_web.mode = mode;
    g_web.error[0] = 0;
    config_save();
    if (mode == WEB_MODE_OFF) {
        g_web.pair_active = 0;
        g_web.pair_code[0] = 0;
        g_web.confirm_pending = 0;
        stop_child(0);
        return 0;
    }
    return spawn_child();
}

int web_backend_set_high_security(int on) {
    g_web.high_security = on ? 1 : 0;
    config_save();
    avahi_publish();
    return 0;
}

static int random_8_digits(char out[16]) {
    unsigned char raw[8];
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    ssize_t n = read(fd, raw, sizeof(raw));
    close(fd);
    if (n != (ssize_t)sizeof(raw)) return -1;
    for (int i = 0; i < 8; i++)
        out[i] = (char)('0' + (raw[i] % 10));
    out[8] = 0;
    return 0;
}

int web_backend_pair_start(void) {
    if (g_web.mode == WEB_MODE_OFF) return -1;
    if (random_8_digits(g_web.pair_code) != 0) return -1;
    g_web.pair_active = 1;
    g_web.pair_deadline_ms = mono_ms() + WEBD_PAIR_TTL_MS;
    return 0;
}

void web_backend_pair_stop(void) {
    g_web.pair_active = 0;
    memset(g_web.pair_code, 0, sizeof(g_web.pair_code));
    g_web.pair_deadline_ms = 0;
}

int web_backend_confirm_request(const char *id, const char *kind,
                                const char *name, const char *scopes,
                                const char *code, const char *source,
                                int ttl_s) {
    if (!id || !id[0] || !name || !name[0]) return -EINVAL;
    if (g_web.confirm_pending) return -EBUSY;
    if (ttl_s <= 0 || ttl_s > 120) ttl_s = WEBD_CONFIRM_DEFAULT_TTL_S;
    g_web.confirm_pending = 1;
    snprintf(g_web.confirm_id, sizeof(g_web.confirm_id), "%s", id);
    snprintf(g_web.confirm_kind, sizeof(g_web.confirm_kind), "%s",
             kind && kind[0] ? kind : "agent");
    snprintf(g_web.confirm_name, sizeof(g_web.confirm_name), "%s", name);
    snprintf(g_web.confirm_scopes, sizeof(g_web.confirm_scopes), "%s",
             scopes ? scopes : "");
    snprintf(g_web.confirm_code, sizeof(g_web.confirm_code), "%s",
             code ? code : "");
    snprintf(g_web.confirm_source, sizeof(g_web.confirm_source), "%s",
             source ? source : "");
    g_web.confirm_deadline_ms = mono_ms() + (uint32_t)ttl_s * 1000u;
    return 0;
}

int web_backend_confirm_decide(const char *id, int approved,
                               char *resolved_id, size_t cap) {
    (void)approved;
    if (!g_web.confirm_pending) return -ENOENT;
    if (id && id[0] && strcmp(id, g_web.confirm_id) != 0) return -ENOENT;
    if (resolved_id && cap > 0)
        snprintf(resolved_id, cap, "%s", g_web.confirm_id);
    g_web.confirm_pending = 0;
    g_web.confirm_id[0] = 0;
    g_web.confirm_code[0] = 0;
    return 0;
}

int web_backend_set_lease(int ttl_s) {
    if (ttl_s <= 0) {
        g_web.lease_active = 0;
        g_web.lease_deadline_ms = 0;
        return 0;
    }
    if (ttl_s > WEBD_LEASE_MAX_S) ttl_s = WEBD_LEASE_MAX_S;
    g_web.lease_active = 1;
    g_web.lease_deadline_ms = mono_ms() + (uint32_t)ttl_s * 1000u;
    return 0;
}

int web_backend_lease_active(void) {
    if (!g_web.lease_active) return 0;
    if ((int32_t)(g_web.lease_deadline_ms - mono_ms()) <= 0) {
        g_web.lease_active = 0;
        return 0;
    }
    return 1;
}

void web_backend_quiesce_ack(unsigned quiesce_id) {
    if (quiesce_id > 0 && quiesce_id == g_web.quiesce_seq)
        g_web.quiesce_acked_id = quiesce_id;
}

void web_backend_quiesce_sync(RpcServer *srv, int timeout_ms) {
    g_web.quiescing = 1;
    if (!child_is_alive()) return;
    unsigned qid = ++g_web.quiesce_seq;
    g_web.quiesce_acked_id = 0;
    if (srv) {
        char doc[64];
        snprintf(doc, sizeof(doc), "{\"quiesce_id\":%u,\"storage_busy\":1}", qid);
        rpc_server_emit(srv, "web.quiesce", doc);
    }
    uint32_t deadline = mono_ms() + (uint32_t)(timeout_ms > 0 ? timeout_ms : 2000);
    while ((int32_t)(deadline - mono_ms()) > 0) {
        if (g_web.quiesce_acked_id == qid || !child_is_alive()) break;
#ifndef MUSICOS_WASM
        if (srv) rpc_server_poll(srv, 50);
        else usleep(50000);
#else
        usleep(50000);
#endif
    }
    if (g_web.quiesce_acked_id != qid && child_is_alive()) {
        LOG_I("web", "quiesce timeout (%d ms); force-stopping musicos-webd\n",
              timeout_ms);
        g_web.restart_after_quiesce = 1;
        stop_child(1);
    }
}

void web_backend_resume_storage(void) {
    int need_restart = g_web.restart_after_quiesce;
    g_web.quiescing = 0;
    g_web.restart_after_quiesce = 0;
    if (need_restart && g_web.mode != WEB_MODE_OFF)
        (void)spawn_child();
}

void web_backend_suspend(void) {
    stop_child(1);
}

int web_backend_revoke_stored(void) {
    stop_child(1);              /* the next tick starts it again */
    return web_revoke_stored(g_web.data_dir);
}

int web_backend_tick(uint32_t now_ms, const char *wifi_ip, int wifi_connected,
                     char *expired_confirm_id, size_t expired_cap) {
    if (expired_confirm_id && expired_cap > 0) expired_confirm_id[0] = 0;
    int expired = 0;

    g_web.wifi_connected = wifi_connected ? 1 : 0;
    snprintf(g_web.wifi_ip, sizeof(g_web.wifi_ip), "%s",
             wifi_ip ? wifi_ip : "");

    int alive = child_is_alive();
    if (!g_web.quiescing) {
        if (g_web.mode == WEB_MODE_LAN) {
            if (!g_web.wifi_connected || !g_web.wifi_ip[0]) {
                if (alive) stop_child(0);
            } else if (!alive || strcmp(g_web.bound_ip, g_web.wifi_ip) != 0) {
                (void)spawn_child();
            }
        } else if (g_web.mode == WEB_MODE_TUNNEL) {
            if (!alive && g_web.available) (void)spawn_child();
        } else if (alive) {
            stop_child(0);
        }
    }

    if (g_web.pair_active && (int32_t)(g_web.pair_deadline_ms - now_ms) <= 0)
        web_backend_pair_stop();

    if (g_web.confirm_pending && (int32_t)(g_web.confirm_deadline_ms - now_ms) <= 0) {
        if (expired_confirm_id && expired_cap > 0)
            snprintf(expired_confirm_id, expired_cap, "%s", g_web.confirm_id);
        g_web.confirm_pending = 0;
        g_web.confirm_id[0] = 0;
        g_web.confirm_code[0] = 0;
        expired = 1;
    }

    if (g_web.lease_active && (int32_t)(g_web.lease_deadline_ms - now_ms) <= 0)
        g_web.lease_active = 0;

    return expired;
}

void web_backend_snapshot(WebSnapshot *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    uint32_t now = mono_ms();
    out->available = g_web.available;
    out->mode = g_web.mode;
    out->running = child_is_alive();
    out->high_security = g_web.high_security;
    out->port = g_web.port;
    snprintf(out->lan_ip, sizeof(out->lan_ip), "%s", g_web.bound_ip);
    snprintf(out->hostname, sizeof(out->hostname), "%s", g_web.hostname);
    if (g_web.mode == WEB_MODE_LAN && g_web.bound_ip[0]) {
        snprintf(out->url, sizeof(out->url), "http://%s:%d",
                 g_web.bound_ip, g_web.port);
        snprintf(out->mdns_url, sizeof(out->mdns_url), "http://%s.local:%d",
                 g_web.hostname, g_web.port);
    } else if (g_web.mode == WEB_MODE_TUNNEL) {
        snprintf(out->url, sizeof(out->url), "http://127.0.0.1:%d", g_web.port);
    }
    if (g_web.pair_active) {
        int32_t rem = (int32_t)(g_web.pair_deadline_ms - now);
        if (rem > 0) {
            out->pair_active = 1;
            snprintf(out->pair_code, sizeof(out->pair_code), "%s", g_web.pair_code);
            out->pair_remaining_s = (rem + 999) / 1000;
            if (out->url[0]) {
                snprintf(out->pair_url, sizeof(out->pair_url), "%s/pair?code=%s",
                         out->url, g_web.pair_code);
            }
        }
    }
    if (g_web.confirm_pending) {
        int32_t rem = (int32_t)(g_web.confirm_deadline_ms - now);
        if (rem > 0) {
            out->confirm_pending = 1;
            snprintf(out->confirm_id, sizeof(out->confirm_id), "%s", g_web.confirm_id);
            snprintf(out->confirm_kind, sizeof(out->confirm_kind), "%s", g_web.confirm_kind);
            snprintf(out->confirm_name, sizeof(out->confirm_name), "%s", g_web.confirm_name);
            snprintf(out->confirm_scopes, sizeof(out->confirm_scopes), "%s", g_web.confirm_scopes);
            snprintf(out->confirm_code, sizeof(out->confirm_code), "%s", g_web.confirm_code);
            snprintf(out->confirm_source, sizeof(out->confirm_source), "%s", g_web.confirm_source);
            out->confirm_remaining_s = (rem + 999) / 1000;
        }
    }
    if (web_backend_lease_active()) {
        int32_t rem = (int32_t)(g_web.lease_deadline_ms - now);
        out->lease_active = 1;
        out->lease_remaining_s = rem > 0 ? (rem + 999) / 1000 : 0;
    }
    out->quiescing = g_web.quiescing;
    snprintf(out->error, sizeof(out->error), "%s", g_web.error);
}
