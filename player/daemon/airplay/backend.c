/* daemon/airplay/backend.c - supervises standalone musicos-airplayd (ADR-0102).
 *
 * One dedicated worker thread owns the child PID (spawned via proc_spawn()),
 * control socket, and NDJSON exchanges so the daemon main loop never blocks on
 * mDNS browsing or RTSP handshakes.
 */
#define _GNU_SOURCE
#include "daemon/airplay/private.h"

#include "shared/airplay_proto.h"
#include "shared/fsutil.h"
#include "shared/log.h"

#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

typedef enum {
    ACMD_NONE = 0,
    ACMD_ENABLE,
    ACMD_DISABLE,
    ACMD_SCAN,
    ACMD_CONNECT,
    ACMD_DISCONNECT,
    ACMD_VOLUME,
    ACMD_FLUSH,
    ACMD_SUSPEND,
} ApCmdKind;

typedef struct {
    ApCmdKind kind;
    char id[AIRPLAY_ID_LEN];
    char pin[32];
    int value;
} ApCmd;

#define ACMD_Q_CAP 16

static struct {
    pthread_mutex_t mu;
    pthread_cond_t  cv;
    pthread_t       thr;
    int started;
    int quit;

    ApCmd q[ACMD_Q_CAP];
    int q_head, q_tail, q_count;
    int suspend_done;

    pid_t child_pid;
    int ctrl_fd;
    char bin_path[256];
    char ctrl_sock[128];
    char pcm_sock[128];

    uint32_t generation;
    AirplaySnapshot snap;
} g_ap = {
    .mu = PTHREAD_MUTEX_INITIALIZER,
    .cv = PTHREAD_COND_INITIALIZER,
    .child_pid = -1,
    .ctrl_fd = -1,
    .generation = 1,
};

const char *airplay_state_name(AirplayState st) {
    switch (st) {
    case AIRPLAY_STATE_OFF:        return "off";
    case AIRPLAY_STATE_STARTING:   return "starting";
    case AIRPLAY_STATE_READY:      return "ready";
    case AIRPLAY_STATE_SCANNING:   return "scanning";
    case AIRPLAY_STATE_CONNECTING: return "connecting";
    case AIRPLAY_STATE_CONNECTED:  return "connected";
    case AIRPLAY_STATE_ERROR:      return "error";
    default:                       return "off";
    }
}

static int find_airplayd_binary(char *out, size_t cap) {
    const char *env = getenv("MUSICOS_AIRPLAYD");
    if (env && env[0] && access(env, X_OK) == 0) {
        snprintf(out, cap, "%s", env);
        return 0;
    }
    static const char *cands[] = {
        "/usr/bin/musicos-airplayd",
        "./musicos-airplayd-host",
        "./musicos-airplayd",
        "player/musicos-airplayd-host",
    };
    for (size_t i = 0; i < sizeof(cands) / sizeof(cands[0]); i++) {
        if (access(cands[i], X_OK) == 0) {
            snprintf(out, cap, "%s", cands[i]);
            return 0;
        }
    }
    return -1;
}

static void init_socket_paths(void) {
    if (access("/run/musicos", W_OK) == 0 || mkdir("/run/musicos", 0755) == 0) {
        snprintf(g_ap.ctrl_sock, sizeof(g_ap.ctrl_sock), "%s", AIRPLAY_CTRL_SOCK_DEFAULT);
        snprintf(g_ap.pcm_sock, sizeof(g_ap.pcm_sock), "%s", AIRPLAY_PCM_SOCK_DEFAULT);
    } else {
        pid_t pid = getpid();
        snprintf(g_ap.ctrl_sock, sizeof(g_ap.ctrl_sock), "/tmp/musicos-airplayd-%d.ctrl.sock", (int)pid);
        snprintf(g_ap.pcm_sock, sizeof(g_ap.pcm_sock), "/tmp/musicos-airplayd-%d.pcm.sock", (int)pid);
    }
}

static void stop_child(void) {
    if (g_ap.ctrl_fd >= 0) {
        const char *q = "{\"cmd\":\"quit\"}\n";
        (void)send(g_ap.ctrl_fd, q, strlen(q), MSG_NOSIGNAL);
        close(g_ap.ctrl_fd);
        g_ap.ctrl_fd = -1;
    }
    if (g_ap.child_pid > 0) {
        int st = 0;
        for (int i = 0; i < 20; i++) {
            pid_t r = waitpid(g_ap.child_pid, &st, WNOHANG);
            if (r == g_ap.child_pid || r < 0) { g_ap.child_pid = -1; break; }
            usleep(25000);
        }
        if (g_ap.child_pid > 0) {
            kill(g_ap.child_pid, SIGTERM);
            usleep(100000);
            if (waitpid(g_ap.child_pid, &st, WNOHANG) == 0) {
                kill(g_ap.child_pid, SIGKILL);
                waitpid(g_ap.child_pid, &st, 0);
            }
            g_ap.child_pid = -1;
        }
    }
    unlink(g_ap.ctrl_sock);
    unlink(g_ap.pcm_sock);
}

static int ensure_child_running(void) {
    if (g_ap.child_pid > 0) {
        int st = 0;
        if (waitpid(g_ap.child_pid, &st, WNOHANG) == g_ap.child_pid) {
            LOG_I("airplay", "musicos-airplayd exited unexpectedly (status=%d)\n", st);
            g_ap.child_pid = -1;
            if (g_ap.ctrl_fd >= 0) { close(g_ap.ctrl_fd); g_ap.ctrl_fd = -1; }
        }
    }
    if (g_ap.child_pid > 0 && g_ap.ctrl_fd >= 0) return 0;

    if (!g_ap.bin_path[0] && find_airplayd_binary(g_ap.bin_path, sizeof(g_ap.bin_path)) != 0)
        return -1;

    stop_child();

    char *argv[] = {
        g_ap.bin_path,
        "--ctrl-sock", g_ap.ctrl_sock,
        "--pcm-sock",  g_ap.pcm_sock,
        NULL
    };
    pid_t pid = proc_spawn(g_ap.bin_path, argv, 0);
    if (pid <= 0) return -1;
    g_ap.child_pid = pid;
    LOG_I("airplay", "spawned %s pid=%d\n", g_ap.bin_path, (int)pid);

    for (int i = 0; i < 40; i++) {
        int fd = airplay_ipc_connect(g_ap.ctrl_sock);
        if (fd >= 0) { g_ap.ctrl_fd = fd; return 0; }
        int st = 0;
        if (waitpid(g_ap.child_pid, &st, WNOHANG) == g_ap.child_pid) {
            g_ap.child_pid = -1;
            return -1;
        }
        usleep(50000);
    }
    stop_child();
    return -1;
}

static int airplay_ctrl_rpc(const char *req, char *resp, size_t cap, int timeout_ms) {
    if (g_ap.ctrl_fd < 0 && g_ap.child_pid > 0)
        g_ap.ctrl_fd = airplay_ipc_connect(g_ap.ctrl_sock);
    if (g_ap.ctrl_fd < 0) return -1;
    int rc = airplay_ipc_rpc(g_ap.ctrl_fd, req, resp, cap, timeout_ms);
    if (rc != 0) {
        /* Drop the stream on timeout/error so a late reply cannot desync
         * subsequent RPC responses (e.g. volume reply read as status). */
        close(g_ap.ctrl_fd);
        g_ap.ctrl_fd = -1;
    }
    return rc;
}

static void handle_scan(void) {
    if (ensure_child_running() != 0) {
        pthread_mutex_lock(&g_ap.mu);
        g_ap.snap.scanning = 0;
        g_ap.snap.state = AIRPLAY_STATE_ERROR;
        snprintf(g_ap.snap.error, sizeof(g_ap.snap.error), "@i18n:AP_SPAWN_ERR");
        pthread_mutex_unlock(&g_ap.mu);
        return;
    }

    char resp[8192];
    int rc = airplay_ctrl_rpc("{\"cmd\":\"scan\",\"duration_ms\":2500}\n",
                              resp, sizeof(resp), 6000);

    pthread_mutex_lock(&g_ap.mu);
    g_ap.snap.scanning = 0;
    if (rc == 0) {
        AirplayPeer found[AIRPLAY_MAX_PEERS];
        int nfound = 0;
        airplay_ipc_parse_devices(resp, found, &nfound,
                                  g_ap.snap.connected ? g_ap.snap.current_id : "");
        memcpy(g_ap.snap.devices, found, (size_t)nfound * sizeof(AirplayPeer));
        g_ap.snap.device_count = nfound;
        if (!g_ap.snap.connected && g_ap.snap.enabled)
            g_ap.snap.state = AIRPLAY_STATE_READY;
        g_ap.snap.error[0] = 0;
        LOG_I("airplay", "scan found %d receiver(s)\n", nfound);
    } else {
        if (!g_ap.snap.connected) g_ap.snap.state = AIRPLAY_STATE_ERROR;
        snprintf(g_ap.snap.error, sizeof(g_ap.snap.error), "@i18n:AP_SCAN_TIMEOUT");
    }
    pthread_mutex_unlock(&g_ap.mu);
}

static void handle_connect(const char *id, const char *pin) {
    AirplayPeer target;
    int found = 0, vol = 60;
    uint32_t gen = 1;

    pthread_mutex_lock(&g_ap.mu);
    for (int i = 0; i < g_ap.snap.device_count; i++) {
        if (strcmp(g_ap.snap.devices[i].id, id) == 0) {
            target = g_ap.snap.devices[i];
            found = 1;
            break;
        }
    }
    vol = g_ap.snap.volume > 0 ? g_ap.snap.volume : 60;
    gen = ++g_ap.generation;
    if (found) {
        g_ap.snap.connecting = 1;
        g_ap.snap.state = AIRPLAY_STATE_CONNECTING;
        g_ap.snap.error[0] = 0;
    }
    pthread_mutex_unlock(&g_ap.mu);

    if (!found) {
        pthread_mutex_lock(&g_ap.mu);
        g_ap.snap.connecting = 0;
        g_ap.snap.state = AIRPLAY_STATE_ERROR;
        snprintf(g_ap.snap.error, sizeof(g_ap.snap.error), "@i18n:AP_NOT_FOUND_RESCAN");
        pthread_mutex_unlock(&g_ap.mu);
        return;
    }

    if (ensure_child_running() != 0) {
        pthread_mutex_lock(&g_ap.mu);
        g_ap.snap.connecting = 0;
        g_ap.snap.state = AIRPLAY_STATE_ERROR;
        snprintf(g_ap.snap.error, sizeof(g_ap.snap.error), "@i18n:AP_UNAVAILABLE");
        pthread_mutex_unlock(&g_ap.mu);
        return;
    }

    char en[160], eid[64], epin[64], req[512], resp[1024];
    airplay_ipc_json_esc(target.name, en, sizeof(en));
    airplay_ipc_json_esc(target.id, eid, sizeof(eid));
    airplay_ipc_json_esc(pin ? pin : "", epin, sizeof(epin));
    snprintf(req, sizeof(req),
             "{\"cmd\":\"connect\",\"ip\":\"%s\",\"port\":%u,\"name\":\"%s\","
             "\"id\":\"%s\",\"pin\":\"%s\",\"volume\":%d,\"generation\":%u}\n",
             target.ip, target.port, en, eid, epin, vol, gen);
    LOG_I("airplay", "connecting to %s (%s:%u)\n", target.name, target.ip, target.port);

    int rc = airplay_ctrl_rpc(req, resp, sizeof(resp), 12000);
    memset(epin, 0, sizeof(epin));
    memset(req, 0, sizeof(req));

    pthread_mutex_lock(&g_ap.mu);
    g_ap.snap.connecting = 0;
    if (rc == 0 && strstr(resp, "\"connected\":true") != NULL) {
        g_ap.snap.connected = 1;
        g_ap.snap.state = AIRPLAY_STATE_CONNECTED;
        snprintf(g_ap.snap.current_id, sizeof(g_ap.snap.current_id), "%s", target.id);
        snprintf(g_ap.snap.current_name, sizeof(g_ap.snap.current_name), "%s", target.name);
        snprintf(g_ap.snap.current_ip, sizeof(g_ap.snap.current_ip), "%s", target.ip);
        g_ap.snap.current_port = target.port;
        airplay_ipc_jget_str(resp, "codec", g_ap.snap.codec, sizeof(g_ap.snap.codec));
        if (!g_ap.snap.codec[0]) snprintf(g_ap.snap.codec, sizeof(g_ap.snap.codec), "ALAC");
        g_ap.snap.sample_rate = airplay_ipc_jget_int(resp, "sample_rate", 44100);
        g_ap.snap.error[0] = 0;
        for (int i = 0; i < g_ap.snap.device_count; i++)
            g_ap.snap.devices[i].connected = (strcmp(g_ap.snap.devices[i].id, target.id) == 0);
        LOG_I("airplay", "connected to %s (%s %d Hz)\n",
              target.name, g_ap.snap.codec, g_ap.snap.sample_rate);
    } else {
        g_ap.snap.connected = 0;
        g_ap.snap.streaming = 0;
        g_ap.snap.current_id[0] = g_ap.snap.current_name[0] = g_ap.snap.current_ip[0] = 0;
        g_ap.snap.current_port = 0;
        g_ap.snap.state = AIRPLAY_STATE_ERROR;
        if (rc == 0) airplay_ipc_jget_str(resp, "error", g_ap.snap.error, sizeof(g_ap.snap.error));
        if (!g_ap.snap.error[0])
            snprintf(g_ap.snap.error, sizeof(g_ap.snap.error), "@i18n:AP_CONN_ERR");
        LOG_I("airplay", "connect failed: %s\n", g_ap.snap.error);
    }
    pthread_mutex_unlock(&g_ap.mu);
}

static void handle_disconnect(int disable_after) {
    pthread_mutex_lock(&g_ap.mu);
    g_ap.generation++;
    g_ap.snap.connected = g_ap.snap.streaming = g_ap.snap.connecting = g_ap.snap.scanning = 0;
    g_ap.snap.current_id[0] = g_ap.snap.current_name[0] = g_ap.snap.current_ip[0] = 0;
    g_ap.snap.current_port = 0;
    for (int i = 0; i < g_ap.snap.device_count; i++) g_ap.snap.devices[i].connected = 0;
    if (disable_after) {
        g_ap.snap.enabled = 0;
        g_ap.snap.device_count = 0;
        g_ap.snap.state = AIRPLAY_STATE_OFF;
        g_ap.snap.error[0] = 0;
    } else if (g_ap.snap.enabled) {
        g_ap.snap.state = AIRPLAY_STATE_READY;
    }
    pthread_mutex_unlock(&g_ap.mu);

    char resp[256];
    (void)airplay_ctrl_rpc("{\"cmd\":\"disconnect\"}\n", resp, sizeof(resp), 3000);
    if (disable_after) stop_child();
}

static void poll_child_health(void) {
    if (g_ap.child_pid <= 0) return;
    char resp[512];
    if (airplay_ctrl_rpc("{\"cmd\":\"status\"}\n", resp, sizeof(resp), 2500) != 0) {
        LOG_I("airplay", "airplayd status poll failed; marking disconnected\n");
        handle_disconnect(0);
        return;
    }
    if (!strstr(resp, "\"connected\":")) return;
    int conn = airplay_ipc_jget_int(resp, "connected", 0);
    int strm = airplay_ipc_jget_int(resp, "streaming", 0);
    char err[160] = {0};
    airplay_ipc_jget_str(resp, "error", err, sizeof(err));
    pthread_mutex_lock(&g_ap.mu);
    if (g_ap.snap.connected && !conn) {
        LOG_I("airplay", "airplayd reported disconnected (err=%s)\n", err[0] ? err : "none");
        g_ap.snap.connected = g_ap.snap.streaming = 0;
        g_ap.snap.current_id[0] = g_ap.snap.current_name[0] = g_ap.snap.current_ip[0] = 0;
        g_ap.snap.current_port = 0;
        for (int i = 0; i < g_ap.snap.device_count; i++) g_ap.snap.devices[i].connected = 0;
        g_ap.snap.state = g_ap.snap.enabled ? AIRPLAY_STATE_READY : AIRPLAY_STATE_OFF;
        if (err[0]) snprintf(g_ap.snap.error, sizeof(g_ap.snap.error), "%s", err);
    } else if (conn) {
        g_ap.snap.streaming = strm;
    }
    pthread_mutex_unlock(&g_ap.mu);
}

static void *worker_main(void *arg) {
    (void)arg;
    while (1) {
        ApCmd cmd;
        memset(&cmd, 0, sizeof(cmd));

        pthread_mutex_lock(&g_ap.mu);
        if (!g_ap.quit && g_ap.q_count == 0) {
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_sec += 2;
            pthread_cond_timedwait(&g_ap.cv, &g_ap.mu, &ts);
        }
        if (g_ap.quit) { pthread_mutex_unlock(&g_ap.mu); break; }
        if (g_ap.q_count > 0) {
            cmd = g_ap.q[g_ap.q_head];
            g_ap.q_head = (g_ap.q_head + 1) % ACMD_Q_CAP;
            g_ap.q_count--;
        }
        int enabled = g_ap.snap.enabled, connected = g_ap.snap.connected;
        pthread_mutex_unlock(&g_ap.mu);

        switch (cmd.kind) {
        case ACMD_NONE:
            if (enabled && connected) poll_child_health();
            break;
        case ACMD_ENABLE:
            if (ensure_child_running() == 0) {
                pthread_mutex_lock(&g_ap.mu);
                g_ap.snap.enabled = 1;
                g_ap.snap.state = AIRPLAY_STATE_SCANNING;
                g_ap.snap.scanning = 1;
                g_ap.snap.error[0] = 0;
                pthread_mutex_unlock(&g_ap.mu);
                handle_scan();
            } else {
                pthread_mutex_lock(&g_ap.mu);
                g_ap.snap.enabled = 0;
                g_ap.snap.state = AIRPLAY_STATE_ERROR;
                snprintf(g_ap.snap.error, sizeof(g_ap.snap.error), "@i18n:AP_BIN_MISSING");
                pthread_mutex_unlock(&g_ap.mu);
            }
            break;
        case ACMD_DISABLE:    handle_disconnect(1); break;
        case ACMD_SCAN:       handle_scan(); break;
        case ACMD_CONNECT:    handle_connect(cmd.id, cmd.pin); break;
        case ACMD_DISCONNECT: handle_disconnect(0); break;
        case ACMD_VOLUME: {
            char req[128], resp[128];
            snprintf(req, sizeof(req), "{\"cmd\":\"volume\",\"value\":%d}\n", cmd.value);
            (void)airplay_ctrl_rpc(req, resp, sizeof(resp), 3000);
            break;
        }
        case ACMD_FLUSH: {
            char req[128], resp[128];
            snprintf(req, sizeof(req), "{\"cmd\":\"flush\",\"generation\":%u}\n", (unsigned)cmd.value);
            (void)airplay_ctrl_rpc(req, resp, sizeof(resp), 3000);
            break;
        }
        case ACMD_SUSPEND:
            handle_disconnect(1);
            pthread_mutex_lock(&g_ap.mu);
            g_ap.suspend_done = 1;
            pthread_cond_broadcast(&g_ap.cv);
            pthread_mutex_unlock(&g_ap.mu);
            break;
        }
    }
    stop_child();
    return NULL;
}

static int enqueue_cmd(const ApCmd *cmd) {
    pthread_mutex_lock(&g_ap.mu);
    if (!g_ap.started || g_ap.quit || g_ap.q_count >= ACMD_Q_CAP) {
        pthread_mutex_unlock(&g_ap.mu);
        return -1;
    }
    g_ap.q[g_ap.q_tail] = *cmd;
    g_ap.q_tail = (g_ap.q_tail + 1) % ACMD_Q_CAP;
    g_ap.q_count++;
    pthread_cond_broadcast(&g_ap.cv);
    pthread_mutex_unlock(&g_ap.mu);
    return 0;
}

int airplay_backend_start(void) {
    pthread_mutex_lock(&g_ap.mu);
    if (g_ap.started) { pthread_mutex_unlock(&g_ap.mu); return 0; }
    init_socket_paths();
    memset(&g_ap.snap, 0, sizeof(g_ap.snap));
    g_ap.snap.available = (find_airplayd_binary(g_ap.bin_path, sizeof(g_ap.bin_path)) == 0);
    g_ap.snap.state = AIRPLAY_STATE_OFF;
    g_ap.snap.sample_rate = 44100;
    g_ap.snap.volume = 60;
    snprintf(g_ap.snap.codec, sizeof(g_ap.snap.codec), "ALAC");
    g_ap.quit = 0;
    if (pthread_create(&g_ap.thr, NULL, worker_main, NULL) != 0) {
        pthread_mutex_unlock(&g_ap.mu);
        return -1;
    }
    g_ap.started = 1;
    pthread_mutex_unlock(&g_ap.mu);
    LOG_I("airplay", "backend started (available=%d bin=%s)\n",
          g_ap.snap.available, g_ap.bin_path[0] ? g_ap.bin_path : "none");
    return 0;
}

void airplay_backend_shutdown(void) {
    pthread_mutex_lock(&g_ap.mu);
    if (!g_ap.started) { pthread_mutex_unlock(&g_ap.mu); return; }
    g_ap.quit = 1;
    pthread_cond_broadcast(&g_ap.cv);
    pthread_mutex_unlock(&g_ap.mu);
    pthread_join(g_ap.thr, NULL);
    pthread_mutex_lock(&g_ap.mu);
    g_ap.started = 0;
    pthread_mutex_unlock(&g_ap.mu);
}

void airplay_backend_snapshot(AirplaySnapshot *out) {
    if (!out) return;
    pthread_mutex_lock(&g_ap.mu);
    *out = g_ap.snap;
    pthread_mutex_unlock(&g_ap.mu);
}

int airplay_backend_set_enabled(int on) {
    pthread_mutex_lock(&g_ap.mu);
    if (!g_ap.started || !g_ap.snap.available) { pthread_mutex_unlock(&g_ap.mu); return -1; }
    if (on) {
        g_ap.snap.enabled = 1;
        if (!g_ap.snap.connected) g_ap.snap.state = AIRPLAY_STATE_STARTING;
        g_ap.snap.error[0] = 0;
    }
    pthread_mutex_unlock(&g_ap.mu);
    ApCmd cmd = { .kind = on ? ACMD_ENABLE : ACMD_DISABLE };
    return enqueue_cmd(&cmd);
}

int airplay_backend_request_scan(void) {
    pthread_mutex_lock(&g_ap.mu);
    if (!g_ap.started || !g_ap.snap.available) { pthread_mutex_unlock(&g_ap.mu); return -1; }
    g_ap.snap.enabled = 1;
    g_ap.snap.scanning = 1;
    if (!g_ap.snap.connected) g_ap.snap.state = AIRPLAY_STATE_SCANNING;
    g_ap.snap.error[0] = 0;
    pthread_mutex_unlock(&g_ap.mu);
    ApCmd cmd = { .kind = ACMD_SCAN };
    return enqueue_cmd(&cmd);
}

int airplay_backend_request_connect(const char *id, const char *pin) {
    if (!id || !id[0]) return -1;
    ApCmd cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.kind = ACMD_CONNECT;
    snprintf(cmd.id, sizeof(cmd.id), "%s", id);
    if (pin && pin[0]) snprintf(cmd.pin, sizeof(cmd.pin), "%s", pin);
    return enqueue_cmd(&cmd);
}

int airplay_backend_request_disconnect(void) {
    ApCmd cmd = { .kind = ACMD_DISCONNECT };
    return enqueue_cmd(&cmd);
}

int airplay_backend_set_volume(int volume_0_120) {
    if (volume_0_120 < 0) volume_0_120 = 0;
    if (volume_0_120 > 120) volume_0_120 = 120;
    pthread_mutex_lock(&g_ap.mu);
    g_ap.snap.volume = volume_0_120;
    int conn = g_ap.snap.connected;
    pthread_mutex_unlock(&g_ap.mu);
    if (!conn) return -1;
    ApCmd cmd = { .kind = ACMD_VOLUME, .value = volume_0_120 };
    return enqueue_cmd(&cmd);
}

int airplay_backend_flush(void) {
    pthread_mutex_lock(&g_ap.mu);
    int conn = g_ap.snap.connected;
    uint32_t gen = ++g_ap.generation;
    pthread_mutex_unlock(&g_ap.mu);
    if (!conn) return 0;
    ApCmd cmd = { .kind = ACMD_FLUSH, .value = (int)gen };
    return enqueue_cmd(&cmd);
}

void airplay_backend_suspend(void) {
    pthread_mutex_lock(&g_ap.mu);
    if (!g_ap.started || (!g_ap.snap.enabled && !g_ap.snap.connected)) {
        pthread_mutex_unlock(&g_ap.mu);
        return;
    }
    g_ap.suspend_done = 0;
    pthread_mutex_unlock(&g_ap.mu);
    ApCmd cmd = { .kind = ACMD_SUSPEND };
    if (enqueue_cmd(&cmd) != 0) return;
    pthread_mutex_lock(&g_ap.mu);
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += 4;
    while (!g_ap.suspend_done && !g_ap.quit) {
        if (pthread_cond_timedwait(&g_ap.cv, &g_ap.mu, &ts) == ETIMEDOUT) break;
    }
    pthread_mutex_unlock(&g_ap.mu);
}

uint32_t airplay_backend_generation(void) {
    pthread_mutex_lock(&g_ap.mu);
    uint32_t g = g_ap.generation;
    pthread_mutex_unlock(&g_ap.mu);
    return g;
}

const char *airplay_backend_pcm_sock(void) { return g_ap.pcm_sock; }

int airplay_backend_is_connected(void) {
    pthread_mutex_lock(&g_ap.mu);
    int c = g_ap.snap.connected;
    pthread_mutex_unlock(&g_ap.mu);
    return c;
}
