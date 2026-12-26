/* airplayd/sender_rtp.c - ALAC verbatim framing, RTP AEAD TX, retransmit & NTP timing. */
#define _GNU_SOURCE
#include "airplayd/sender_internal.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

int airplay_tcp_write_all(int fd, const uint8_t *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = send(fd, buf + off, len - off, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -1;
        off += (size_t)n;
    }
    return 0;
}

int airplay_tcp_read_exact(int fd, uint8_t *buf, size_t len, int timeout_ms,
                           const volatile int *running) {
    size_t off = 0;
    uint64_t deadline = ap_mono_us() + (uint64_t)timeout_ms * 1000ULL;
    while (off < len) {
        if (running && !*running) return -1;
        uint64_t now = ap_mono_us();
        if (now >= deadline) return -1;
        struct pollfd pfd = { .fd = fd, .events = POLLIN };
        int wait = (int)((deadline - now) / 1000ULL);
        if (wait < 1) wait = 1;
        if (running && wait > 250) wait = 250;
        int pr = poll(&pfd, 1, wait);
        if (pr < 0) { if (errno == EINTR) continue; return -1; }
        if (pr == 0) continue;
        ssize_t n = recv(fd, buf + off, len - off, 0);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            return -1;
        }
        off += (size_t)n;
    }
    return 0;
}

int airplay_bind_ephemeral_udp(uint16_t *out_port, int qos) {
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK, 0);
    if (fd < 0) return -1;
    if (qos) {
        /* Use WMM AC_VI (DSCP CS4 = 0x80) instead of AC_VO so 1.44 Mbps audio
         * does not starve RTSP TCP keepalive on 1x1 2.4 GHz radios. */
        int tos = 0x80, prio = 5, sb = 262144;
        setsockopt(fd, IPPROTO_IP, IP_TOS, &tos, sizeof(tos));
        setsockopt(fd, SOL_SOCKET, SO_PRIORITY, &prio, sizeof(prio));
        setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sb, sizeof(sb));
    }
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = INADDR_ANY;
    if (bind(fd, (struct sockaddr *)&a, sizeof(a)) != 0) { close(fd); return -1; }
    socklen_t alen = sizeof(a);
    if (getsockname(fd, (struct sockaddr *)&a, &alen) != 0) { close(fd); return -1; }
    if (out_port) *out_port = ntohs(a.sin_port);
    return fd;
}

int airplay_tcp_connect_timeout(const char *ip, uint16_t port, int timeout_ms) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    if (inet_pton(AF_INET, ip, &a.sin_addr) != 1) { close(fd); return -1; }
    struct timeval tv = { timeout_ms / 1000, (timeout_ms % 1000) * 1000 };
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    int one = 1, tos = 0x80;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    setsockopt(fd, IPPROTO_IP, IP_TOS, &tos, sizeof(tos));
    if (connect(fd, (struct sockaddr *)&a, sizeof(a)) != 0) { close(fd); return -1; }
    return fd;
}

void *airplay_keepalive_thread(void *arg) {
    AirplaySender *s = (AirplaySender *)arg;
    while (s->running) {
        struct timespec req = { 0, 250000000L };
        clock_nanosleep(CLOCK_MONOTONIC, 0, &req, NULL);
        if (!s->running) break;
        if (airplay_sender_keepalive(s) != 0) {
            s->link_dead = 1;
            s->running = 0;
            pthread_mutex_lock(&s->stats_mu);
            s->stats.connected = 0;
            s->stats.streaming = 0;
            pthread_mutex_unlock(&s->stats_mu);
            break;
        }
    }
    return NULL;
}

void *airplay_rtp_timing_thread(void *arg) {
    AirplaySender *s = (AirplaySender *)arg;
    while (s->running) {
        struct pollfd pfd = { .fd = s->timing_fd, .events = POLLIN };
        int pr = poll(&pfd, 1, 200);
        if (pr <= 0) continue;
        uint8_t req[64];
        struct sockaddr_in peer;
        socklen_t plen = sizeof(peer);
        ssize_t n = recvfrom(s->timing_fd, req, sizeof(req), 0,
                             (struct sockaddr *)&peer, &plen);
        if (n < 32) continue;
        if ((req[1] & 0x7F) != 82) continue;
        uint64_t t2 = ap_now_ntp(s);
        uint8_t rep[32];
        memset(rep, 0, sizeof(rep));
        rep[0] = 0x80;
        rep[1] = 83 | 0x80;
        rep[2] = req[2];
        rep[3] = req[3];
        memcpy(rep + 8, req + 24, 8);
        ap_wr64be(rep + 16, t2);
        ap_wr64be(rep + 24, ap_now_ntp(s));
        sendto(s->timing_fd, rep, sizeof(rep), 0,
               (struct sockaddr *)&peer, plen);
    }
    return NULL;
}

void *airplay_rtp_control_thread(void *arg) {
    AirplaySender *s = (AirplaySender *)arg;
    int ev_open = (s->event_fd >= 0);
    while (s->running) {
        struct pollfd pfds[2];
        int nfds = 1;
        pfds[0].fd = s->ctrl_fd;
        pfds[0].events = POLLIN;
        if (ev_open && s->event_fd >= 0) {
            pfds[1].fd = s->event_fd;
            pfds[1].events = POLLIN;
            nfds = 2;
        }
        int pr = poll(pfds, (nfds_t)nfds, 200);
        if (pr <= 0) continue;
        if (nfds == 2 && (pfds[1].revents & (POLLIN | POLLHUP | POLLERR))) {
            uint8_t sink[512];
            ssize_t en = recv(s->event_fd, sink, sizeof(sink), MSG_DONTWAIT);
            if (en <= 0) ev_open = 0;
        }
        if (!(pfds[0].revents & POLLIN)) continue;
        uint8_t req[128];
        struct sockaddr_in peer;
        socklen_t plen = sizeof(peer);
        ssize_t n = recvfrom(s->ctrl_fd, req, sizeof(req), 0,
                             (struct sockaddr *)&peer, &plen);
        if (n < 8) continue;
        uint8_t pt = req[1] & 0x7F;
        if (pt == 85 && n >= 8) {
            uint16_t first_seq = (uint16_t)((req[4] << 8) | req[5]);
            uint16_t count = (uint16_t)((req[6] << 8) | req[7]);
            if (count > 32) count = 32;
            uint64_t retx_inc = 0;
            for (uint16_t i = 0; i < count; i++) {
                uint16_t want = (uint16_t)(first_seq + i);
                uint8_t pkt_copy[4 + AP_MAX_RTP_PKT];
                uint16_t plen_copy = 0;
                pthread_mutex_lock(&s->retx_mu);
                RetxSlot *sl = &s->retx[want % AP_RETX_SLOTS];
                if (sl->len > 0 && sl->seq == want) {
                    pkt_copy[0] = 0x80;
                    pkt_copy[1] = 86 | 0x80;
                    ap_wr16be(pkt_copy + 2, want);
                    memcpy(pkt_copy + 4, sl->data, sl->len);
                    plen_copy = (uint16_t)(4 + sl->len);
                    retx_inc++;
                }
                pthread_mutex_unlock(&s->retx_mu);
                if (plen_copy > 0) {
                    sendto(s->ctrl_fd, pkt_copy, plen_copy, 0,
                           (struct sockaddr *)&s->remote_ctrl, sizeof(s->remote_ctrl));
                }
            }
            if (retx_inc > 0) {
                pthread_mutex_lock(&s->stats_mu);
                s->stats.retransmits += retx_inc;
                pthread_mutex_unlock(&s->stats_mu);
            }
        }
    }
    return NULL;
}

static void send_sync_packet(AirplaySender *s, uint32_t next_rtp_ts) {
    if (s->ctrl_fd < 0 || s->remote_ctrl.sin_port == 0) return;
    uint8_t pkt[20];
    pkt[0] = s->sync_first ? 0x90 : 0x80;
    s->sync_first = 0;
    pkt[1] = 84 | 0x80;
    ap_wr16be(pkt + 2, 7);
    ap_wr32be(pkt + 4, next_rtp_ts - 88200U);
    ap_wr64be(pkt + 8, ap_now_ntp(s));
    ap_wr32be(pkt + 16, next_rtp_ts);
    sendto(s->ctrl_fd, pkt, sizeof(pkt), 0,
           (struct sockaddr *)&s->remote_ctrl, sizeof(s->remote_ctrl));
}

void airplay_alac_cookie(uint8_t out[24], uint32_t spf, uint32_t rate) {
    memset(out, 0, 24);
    ap_wr32be(out + 0, spf);
    out[4] = 0;
    out[5] = 16;
    out[6] = 40;
    out[7] = 10;
    out[8] = 14;
    out[9] = 2;
    ap_wr16be(out + 10, 255);
    ap_wr32be(out + 20, rate);
}

typedef struct {
    uint8_t *buf;
    size_t bitpos;
} BitW;

static void bw_put(BitW *bw, uint32_t val, int nbits) {
    for (int i = nbits - 1; i >= 0; i--) {
        size_t bi = bw->bitpos >> 3;
        int bit = 7 - (int)(bw->bitpos & 7);
        if (bit == 7) bw->buf[bi] = 0;
        if ((val >> i) & 1U) bw->buf[bi] |= (uint8_t)(1U << bit);
        bw->bitpos++;
    }
}

size_t airplay_alac_encode_verbatim(const int16_t *pcm, uint32_t frames, uint8_t *out) {
    BitW bw = { .buf = out, .bitpos = 0 };
    int has_size = (frames != AP_SPF) ? 1 : 0;
    bw_put(&bw, 1, 3);  /* ID_CPE */
    bw_put(&bw, 0, 4);  /* instance */
    bw_put(&bw, 0, 12); /* unused */
    bw_put(&bw, (uint32_t)has_size, 1);
    bw_put(&bw, 0, 2);  /* unused */
    bw_put(&bw, 1, 1);  /* isNotCompressed */
    if (has_size) bw_put(&bw, frames, 32);
    for (uint32_t i = 0; i < frames * 2; i++) {
        bw_put(&bw, (uint16_t)pcm[i], 16);
    }
    bw_put(&bw, 7, 3);  /* ID_END */
    return (bw.bitpos + 7) >> 3;
}

static int send_one_alac_packet(AirplaySender *s, const int16_t *pcm352) {
    /* Encode ALAC and pace completely outside any mutex so RTSP keepalive,
     * status polls, volume, and flush are never starved by audio TX sleep. */
    uint8_t alac_buf[1500];
    size_t alac_len = airplay_alac_encode_verbatim(pcm352, AP_SPF, alac_buf);

    uint64_t now = ap_mono_us();
    if (s->flush_pending || s->next_send_us == 0 || now > s->next_send_us + 200000ULL) {
        s->next_send_us = now;
    } else if (s->next_send_us > now) {
        uint64_t d = s->next_send_us - now;
        struct timespec req = { (time_t)(d / 1000000ULL), (long)((d % 1000000ULL) * 1000ULL) };
        clock_nanosleep(CLOCK_MONOTONIC, 0, &req, NULL);
    }
    s->next_send_us += 7982ULL;

    pthread_mutex_lock(&s->tx_mu);
    if (!s->running || s->data_fd < 0) {
        pthread_mutex_unlock(&s->tx_mu);
        return -1;
    }
    if (s->flush_pending) {
        s->flush_pending = 0;
        s->last_sync_us = 0;
        s->marker_next = 1;
        s->sync_first = 1;
    }

    uint64_t t = ap_mono_us();
    if (s->last_sync_us == 0 || t - s->last_sync_us >= 1000000ULL) {
        send_sync_packet(s, s->rtp_ts);
        s->last_sync_us = t;
    }

    uint8_t pkt[AP_MAX_RTP_PKT];
    uint16_t seq = s->rtp_seq++;
    uint32_t ts = s->rtp_ts;
    s->rtp_ts += AP_SPF;

    pkt[0] = 0x80;
    pkt[1] = (uint8_t)((s->marker_next ? 0x80 : 0x00) | 96);
    s->marker_next = 0;
    ap_wr16be(pkt + 2, seq);
    ap_wr32be(pkt + 4, ts);
    ap_wr32be(pkt + 8, s->ssrc);

    int clen = airplay_audio_encrypt(s->shk, seq, pkt + 4, alac_buf, alac_len, pkt + 12);
    if (clen < 0) {
        pthread_mutex_unlock(&s->tx_mu);
        return -1;
    }
    size_t total = 12 + (size_t)clen;

    pthread_mutex_lock(&s->retx_mu);
    RetxSlot *sl = &s->retx[seq % AP_RETX_SLOTS];
    sl->seq = seq;
    sl->len = (uint16_t)total;
    memcpy(sl->data, pkt, total);
    pthread_mutex_unlock(&s->retx_mu);

    ssize_t n = sendto(s->data_fd, pkt, total, 0,
                       (struct sockaddr *)&s->remote_data, sizeof(s->remote_data));
    int se = (n < 0) ? errno : 0;
    pthread_mutex_unlock(&s->tx_mu);
    /* Transient Wi-Fi TX congestion/roaming (EAGAIN/ENOBUFS/ENETUNREACH):
     * packet is already in retx[] for PT=85 recovery; never kill the session
     * or stall pcm_thread_fn over a single dropped datagram. */
    if (n < 0 && se != EAGAIN && se != EWOULDBLOCK && se != ENOBUFS &&
        se != ENETUNREACH && se != EHOSTUNREACH && se != ENETDOWN &&
        se != EADDRNOTAVAIL) {
        return -1;
    }

    pthread_mutex_lock(&s->stats_mu);
    if (n >= 0) s->stats.packets_sent++;
    s->stats.streaming = 1;
    pthread_mutex_unlock(&s->stats_mu);
    return 0;
}

int airplay_sender_feed_pcm(AirplaySender *s, const int16_t *pcm, size_t frames) {
    if (!s || !s->running || !pcm) return -1;
    if (s->flush_pending) {
        s->accum_frames = 0;
        s->next_send_us = 0;
    }
    size_t off = 0;
    while (off < frames) {
        size_t need = AP_SPF - s->accum_frames;
        size_t take = (frames - off < need) ? (frames - off) : need;
        memcpy(s->accum + s->accum_frames * 2, pcm + off * 2, take * 2 * sizeof(int16_t));
        s->accum_frames += take;
        off += take;
        if (s->accum_frames == AP_SPF) {
            if (send_one_alac_packet(s, s->accum) != 0) return -1;
            s->accum_frames = 0;
        }
    }
    return 0;
}
