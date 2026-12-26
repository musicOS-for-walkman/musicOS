/* airplayd/main.c - standalone musicos-airplayd service & CLI probe (ADR-0102).
 *
 * Daemon mode (managed by musicosd):
 *   musicos-airplayd --ctrl-sock <path> --pcm-sock <path>
 *     Control plane: NDJSON lines on AF_UNIX SOCK_STREAM
 *       -> {"cmd":"scan","duration_ms":3000}
 *       -> {"cmd":"connect","ip":"...","port":7000,"name":"...","id":"...","pin":"","volume":60}
 *       -> {"cmd":"disconnect"}
 *       -> {"cmd":"volume","value":60}
 *       -> {"cmd":"flush"}
 *       -> {"cmd":"status"}
 *       -> {"cmd":"quit"}
 *     Data plane: AF_UNIX SOCK_SEQPACKET (AirplayPcmHeader + interleaved S16_LE)
 *
 * CLI test mode (P0-S / P1 bring-up):
 *   musicos-airplayd --scan [ms]
 *   musicos-airplayd --probe <ip> <port> [pin]
 *   musicos-airplayd --tone <ip> <port> <seconds> [pin]
 */
#define _GNU_SOURCE
#include "airplayd/mdns.h"
#include "airplayd/sender.h"
#include "shared/airplay_proto.h"

#include <errno.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static volatile sig_atomic_t g_quit = 0;

static void on_sig(int sig) { (void)sig; g_quit = 1; }

static int json_get_str(const char *line, const char *key, char *out, size_t cap) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\":\"", key);
    const char *p = strstr(line, pat);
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

static int json_get_int(const char *line, const char *key, int defv) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\":", key);
    const char *p = strstr(line, pat);
    if (!p) return defv;
    p += strlen(pat);
    while (*p == ' ') p++;
    return atoi(p);
}

static void json_escape(const char *in, char *out, size_t cap) {
    size_t o = 0;
    for (const char *p = in ? in : ""; *p && o + 2 < cap; p++) {
        if (*p == '"' || *p == '\\') { out[o++] = '\\'; out[o++] = *p; }
        else if ((unsigned char)*p >= 0x20) out[o++] = *p;
    }
    out[o] = 0;
}

static int make_unix_listen(const char *path, int socktype) {
    unlink(path);
    int fd = socket(AF_UNIX, socktype, 0);
    if (fd < 0) return -1;
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", path);
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0 || listen(fd, 4) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

typedef struct {
    AirplaySender *sender;
    int pcm_listen_fd;
    pthread_mutex_t mu;
    uint32_t active_gen;
    int connected;
} DaemonCtx;

static void *pcm_thread_fn(void *arg) {
    DaemonCtx *ctx = (DaemonCtx *)arg;
    uint8_t buf[sizeof(AirplayPcmHeader) + AIRPLAY_PCM_MAX_BYTES];
    int client_fd = -1;

    while (!g_quit) {
        struct pollfd pfds[2];
        int nfds = 1;
        pfds[0].fd = ctx->pcm_listen_fd;
        pfds[0].events = POLLIN;
        if (client_fd >= 0) {
            pfds[1].fd = client_fd;
            pfds[1].events = POLLIN;
            nfds = 2;
        }
        int pr = poll(pfds, (nfds_t)nfds, 100);
        if (pr <= 0) continue;

        if (pfds[0].revents & POLLIN) {
            int nfd = accept(ctx->pcm_listen_fd, NULL, NULL);
            if (nfd >= 0) {
                if (client_fd >= 0) close(client_fd);
                client_fd = nfd;
                continue;
            }
        }
        if (nfds == 2 && (pfds[1].revents & (POLLIN | POLLHUP | POLLERR))) {
            ssize_t n = recv(client_fd, buf, sizeof(buf), 0);
            if (n <= 0) {
                close(client_fd);
                client_fd = -1;
                continue;
            }
            if ((size_t)n < sizeof(AirplayPcmHeader)) continue;
            AirplayPcmHeader hdr;
            memcpy(&hdr, buf, sizeof(hdr));
            if (hdr.version != AIRPLAY_PCM_PROTO_VER ||
                hdr.role != AIRPLAY_ROLE_SENDER ||
                hdr.format != AIRPLAY_FMT_S16_LE ||
                hdr.channels != 2 || hdr.frames == 0 ||
                hdr.frames > AIRPLAY_PCM_MAX_FRAMES)
                continue;
            if ((size_t)n < sizeof(AirplayPcmHeader) + (size_t)hdr.frames * 4)
                continue;

            pthread_mutex_lock(&ctx->mu);
            int ok = ctx->connected;
            if (ok) {
                if (ctx->active_gen > 0 && hdr.generation < ctx->active_gen) {
                    ok = 0; /* stale pre-flush packet */
                } else if (hdr.generation > ctx->active_gen) {
                    ctx->active_gen = hdr.generation;
                }
            }
            pthread_mutex_unlock(&ctx->mu);

            if (ok) {
                /* Never hold ctx->mu while pacing/sending PCM! */
                if (airplay_sender_feed_pcm(ctx->sender,
                        (const int16_t *)(buf + sizeof(AirplayPcmHeader)),
                        hdr.frames) != 0) {
                    pthread_mutex_lock(&ctx->mu);
                    ctx->connected = 0;
                    pthread_mutex_unlock(&ctx->mu);
                }
            }
        }
    }
    if (client_fd >= 0) close(client_fd);
    return NULL;
}

static void send_line(int fd, const char *s) {
    size_t len = strlen(s);
    size_t off = 0;
    while (off < len) {
        ssize_t n = send(fd, s + off, len - off, MSG_NOSIGNAL);
        if (n <= 0) break;
        off += (size_t)n;
    }
}

static int run_daemon(const char *ctrl_path, const char *pcm_path) {
    int ctrl_listen = make_unix_listen(ctrl_path, SOCK_STREAM);
    int pcm_listen = make_unix_listen(pcm_path, SOCK_SEQPACKET);
    if (ctrl_listen < 0 || pcm_listen < 0) {
        fprintf(stderr, "airplayd: failed to bind unix sockets (%s, %s)\n", ctrl_path, pcm_path);
        if (ctrl_listen >= 0) close(ctrl_listen);
        if (pcm_listen >= 0) close(pcm_listen);
        return 1;
    }

    DaemonCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.sender = airplay_sender_create();
    ctx.pcm_listen_fd = pcm_listen;
    pthread_mutex_init(&ctx.mu, NULL);

    pthread_t pcm_thr;
    pthread_create(&pcm_thr, NULL, pcm_thread_fn, &ctx);

    int ctrl_fd = -1;
    char rxbuf[4096];
    size_t rxlen = 0;

    while (!g_quit) {
        struct pollfd pfds[2];
        int nfds = 1;
        pfds[0].fd = ctrl_listen;
        pfds[0].events = POLLIN;
        if (ctrl_fd >= 0) {
            pfds[1].fd = ctrl_fd;
            pfds[1].events = POLLIN;
            nfds = 2;
        }
        int pr = poll(pfds, (nfds_t)nfds, 250);

        /* Keepalive runs on AirplaySender's own background thread so this
         * control loop never blocks status polls on TCP network stalls. */
        AirplaySenderStats kst;
        airplay_sender_stats(ctx.sender, &kst);
        pthread_mutex_lock(&ctx.mu);
        if (ctx.connected && !kst.connected) ctx.connected = 0;
        pthread_mutex_unlock(&ctx.mu);

        if (pr <= 0) continue;
        if (pfds[0].revents & POLLIN) {
            int nfd = accept(ctrl_listen, NULL, NULL);
            if (nfd >= 0) {
                if (ctrl_fd >= 0) close(ctrl_fd);
                ctrl_fd = nfd;
                rxlen = 0;
            }
        }
        if (nfds == 2 && (pfds[1].revents & (POLLIN | POLLHUP | POLLERR))) {
            ssize_t n = recv(ctrl_fd, rxbuf + rxlen, sizeof(rxbuf) - 1 - rxlen, 0);
            if (n <= 0) {
                close(ctrl_fd);
                ctrl_fd = -1;
                rxlen = 0;
                continue;
            }
            rxlen += (size_t)n;
            rxbuf[rxlen] = 0;

            char *nl;
            while ((nl = strchr(rxbuf, '\n')) != NULL) {
                *nl = 0;
                char cmd[32] = {0};
                json_get_str(rxbuf, "cmd", cmd, sizeof(cmd));

                if (!strcmp(cmd, "scan")) {
                    int ms = json_get_int(rxbuf, "duration_ms", 2500);
                    AirplayDiscovered devs[AIRPLAY_MAX_DEVICES];
                    int nd = airplay_mdns_browse(devs, AIRPLAY_MAX_DEVICES, ms);
                    char out[8192];
                    size_t o = (size_t)snprintf(out, sizeof(out), "{\"ok\":true,\"devices\":[");
                    for (int i = 0; i < nd && o + 256 < sizeof(out); i++) {
                        char en[160], em[80], eid[64];
                        json_escape(devs[i].name, en, sizeof(en));
                        json_escape(devs[i].model, em, sizeof(em));
                        json_escape(devs[i].id, eid, sizeof(eid));
                        o += (size_t)snprintf(out + o, sizeof(out) - o,
                            "%s{\"id\":\"%s\",\"name\":\"%s\",\"ip\":\"%s\",\"port\":%u,"
                            "\"model\":\"%s\",\"acl\":%d,\"pw\":%d,\"ap2\":%d}",
                            i ? "," : "", eid, en, devs[i].ip, devs[i].port,
                            em, devs[i].acl, devs[i].requires_pw, devs[i].is_airplay2);
                    }
                    snprintf(out + o, sizeof(out) - o, "]}\n");
                    send_line(ctrl_fd, out);
                } else if (!strcmp(cmd, "connect")) {
                    AirplaySenderTarget t;
                    memset(&t, 0, sizeof(t));
                    json_get_str(rxbuf, "ip", t.ip, sizeof(t.ip));
                    json_get_str(rxbuf, "name", t.name, sizeof(t.name));
                    json_get_str(rxbuf, "id", t.id, sizeof(t.id));
                    json_get_str(rxbuf, "pin", t.pin, sizeof(t.pin));
                    t.port = (uint16_t)json_get_int(rxbuf, "port", 7000);
                    t.initial_vol = json_get_int(rxbuf, "volume", 60);
                    uint32_t gen = (uint32_t)json_get_int(rxbuf, "generation", 1);

                    int rc = airplay_sender_connect(ctx.sender, &t);
                    pthread_mutex_lock(&ctx.mu);
                    ctx.connected = (rc == 0);
                    ctx.active_gen = gen;
                    pthread_mutex_unlock(&ctx.mu);
                    AirplaySenderStats st;
                    airplay_sender_stats(ctx.sender, &st);

                    char ee[256], out[512];
                    json_escape(st.error, ee, sizeof(ee));
                    snprintf(out, sizeof(out),
                             "{\"ok\":%s,\"connected\":%s,\"codec\":\"%s\",\"sample_rate\":%u,"
                             "\"data_port\":%u,\"error\":\"%s\"}\n",
                             rc == 0 ? "true" : "false",
                             st.connected ? "true" : "false",
                             st.codec, st.sample_rate, st.data_port, ee);
                    send_line(ctrl_fd, out);
                } else if (!strcmp(cmd, "disconnect")) {
                    pthread_mutex_lock(&ctx.mu);
                    ctx.connected = 0;
                    pthread_mutex_unlock(&ctx.mu);
                    airplay_sender_disconnect(ctx.sender);
                    send_line(ctrl_fd, "{\"ok\":true,\"connected\":false}\n");
                } else if (!strcmp(cmd, "volume")) {
                    int v = json_get_int(rxbuf, "value", 60);
                    pthread_mutex_lock(&ctx.mu);
                    int conn = ctx.connected;
                    pthread_mutex_unlock(&ctx.mu);
                    int rc = conn ? airplay_sender_set_volume(ctx.sender, v) : -1;
                    send_line(ctrl_fd, rc == 0 ? "{\"ok\":true}\n" : "{\"ok\":false}\n");
                } else if (!strcmp(cmd, "flush")) {
                    uint32_t gen = (uint32_t)json_get_int(rxbuf, "generation", 0);
                    pthread_mutex_lock(&ctx.mu);
                    if (gen > ctx.active_gen) ctx.active_gen = gen;
                    int conn = ctx.connected;
                    pthread_mutex_unlock(&ctx.mu);
                    int rc = conn ? airplay_sender_flush(ctx.sender) : 0;
                    send_line(ctrl_fd, rc == 0 ? "{\"ok\":true}\n" : "{\"ok\":false}\n");
                } else if (!strcmp(cmd, "status")) {
                    AirplaySenderStats st;
                    airplay_sender_stats(ctx.sender, &st);
                    char ee[256], out[512];
                    json_escape(st.error, ee, sizeof(ee));
                    snprintf(out, sizeof(out),
                             "{\"ok\":true,\"connected\":%s,\"streaming\":%s,\"codec\":\"%s\","
                             "\"sample_rate\":%u,\"packets\":%llu,\"retransmits\":%llu,"
                             "\"volume\":%d,\"error\":\"%s\"}\n",
                             st.connected ? "true" : "false",
                             st.streaming ? "true" : "false",
                             st.codec, st.sample_rate,
                             (unsigned long long)st.packets_sent,
                             (unsigned long long)st.retransmits,
                             st.volume, ee);
                    send_line(ctrl_fd, out);
                } else if (!strcmp(cmd, "quit")) {
                    send_line(ctrl_fd, "{\"ok\":true}\n");
                    g_quit = 1;
                }

                size_t consumed = (size_t)((nl + 1) - rxbuf);
                memmove(rxbuf, nl + 1, rxlen - consumed);
                rxlen -= consumed;
                rxbuf[rxlen] = 0;
            }
        }
    }

    pthread_join(pcm_thr, NULL);
    if (ctrl_fd >= 0) close(ctrl_fd);
    close(ctrl_listen);
    close(pcm_listen);
    unlink(ctrl_path);
    unlink(pcm_path);
    airplay_sender_destroy(ctx.sender);
    pthread_mutex_destroy(&ctx.mu);
    return 0;
}

int main(int argc, char **argv) {
    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    signal(SIGPIPE, SIG_IGN);

    if (argc >= 2 && strcmp(argv[1], "--scan") == 0) {
        int ms = argc >= 3 ? atoi(argv[2]) : 3000;
        AirplayDiscovered devs[AIRPLAY_MAX_DEVICES];
        int n = airplay_mdns_browse(devs, AIRPLAY_MAX_DEVICES, ms);
        printf("Found %d AirPlay receiver(s):\n", n);
        for (int i = 0; i < n; i++) {
            printf("  [%d] %s | %s:%u | id=%s | model=%s | os=%s | acl=%d pw=%d ap2=%d\n",
                   i, devs[i].name, devs[i].ip, devs[i].port,
                   devs[i].id, devs[i].model, devs[i].osvers,
                   devs[i].acl, devs[i].requires_pw, devs[i].is_airplay2);
        }
        return n >= 0 ? 0 : 1;
    }

    if (argc >= 4 && (strcmp(argv[1], "--probe") == 0 || strcmp(argv[1], "--tone") == 0)) {
        int do_tone = strcmp(argv[1], "--tone") == 0;
        AirplaySenderTarget t;
        memset(&t, 0, sizeof(t));
        snprintf(t.ip, sizeof(t.ip), "%s", argv[2]);
        t.port = (uint16_t)atoi(argv[3]);
        int sec = (do_tone && argc >= 5) ? atoi(argv[4]) : 0;
        const char *pin = do_tone ? (argc >= 6 ? argv[5] : "") : (argc >= 5 ? argv[4] : "");
        snprintf(t.pin, sizeof(t.pin), "%s", pin);
        t.initial_vol = 30;

        AirplaySender *s = airplay_sender_create();
        int rc = airplay_sender_connect(s, &t);
        AirplaySenderStats st;
        airplay_sender_stats(s, &st);
        printf("connect rc=%d connected=%d data_port=%u ctrl_port=%u event_port=%u err='%s'\n",
               rc, st.connected, st.data_port, st.control_port, st.event_port, st.error);
        if (rc == 0 && do_tone && sec > 0) {
            int16_t pcm[352 * 2];
            double phase = 0.0, step = 2.0 * M_PI * 440.0 / 44100.0;
            int total_pkts = (sec * 44100) / 352;
            for (int p = 0; p < total_pkts && !g_quit; p++) {
                for (int i = 0; i < 352; i++) {
                    int16_t v = (int16_t)(sin(phase) * 4000.0);
                    pcm[i * 2] = v;
                    pcm[i * 2 + 1] = v;
                    phase += step;
                }
                if (airplay_sender_feed_pcm(s, pcm, 352) != 0) break;
                airplay_sender_keepalive(s);
            }
            airplay_sender_stats(s, &st);
            printf("streamed packets=%llu retransmits=%llu\n",
                   (unsigned long long)st.packets_sent, (unsigned long long)st.retransmits);
        }
        airplay_sender_destroy(s);
        return rc == 0 ? 0 : 1;
    }

    const char *ctrl_sock = AIRPLAY_CTRL_SOCK_DEFAULT;
    const char *pcm_sock = AIRPLAY_PCM_SOCK_DEFAULT;
    for (int i = 1; i + 1 < argc; i++) {
        if (!strcmp(argv[i], "--ctrl-sock")) ctrl_sock = argv[++i];
        else if (!strcmp(argv[i], "--pcm-sock")) pcm_sock = argv[++i];
    }
    return run_daemon(ctrl_sock, pcm_sock);
}
