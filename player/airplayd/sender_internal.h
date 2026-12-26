/* airplayd/sender_internal.h - shared state between sender.c (RTSP) and sender_rtp.c. */
#ifndef MUSICOS_AIRPLAYD_SENDER_INTERNAL_H
#define MUSICOS_AIRPLAYD_SENDER_INTERNAL_H

#include "airplayd/sender.h"
#include "airplayd/crypto.h"

#include <netinet/in.h>
#include <pthread.h>
#include <stdint.h>
#include <time.h>

#define AP_SPF          352
#define AP_RATE         44100
#define AP_RETX_SLOTS   512
#define AP_MAX_RTP_PKT  1600
#define NTP_EPOCH_DELTA 2208988800ULL

typedef struct {
    uint16_t seq;
    uint16_t len;
    uint8_t  data[AP_MAX_RTP_PKT];
} RetxSlot;

struct AirplaySender {
    pthread_mutex_t rtsp_mu;
    pthread_mutex_t tx_mu;
    pthread_mutex_t retx_mu;
    pthread_mutex_t stats_mu;

    int rtsp_fd;
    int event_fd;
    int data_fd;
    int ctrl_fd;
    int timing_fd;

    uint16_t local_ctrl_port;
    uint16_t local_timing_port;

    struct sockaddr_in remote_data;
    struct sockaddr_in remote_ctrl;
    struct sockaddr_in remote_timing;

    AirplayCtrlCipher ctrl_cipher;
    uint32_t cseq;
    char client_dev_id[24];
    char client_name[64];
    char client_model[32];
    char dacp_id[24];
    char session_uuid[40];
    char rtsp_uri[128];
    char rtsp_session[64];
    char remote_ip[48];
    uint16_t remote_port;

    uint8_t  shk[32];
    uint32_t ssrc;
    uint32_t stream_conn_id;
    uint16_t rtp_seq;
    uint32_t rtp_ts;
    int      marker_next;
    int      sync_first;
    volatile int flush_pending;

    int16_t  accum[AP_SPF * 2];
    size_t   accum_frames;
    uint64_t next_send_us;
    uint64_t last_sync_us;
    uint64_t last_feedback_us;
    int64_t  ntp_offset_us;

    RetxSlot retx[AP_RETX_SLOTS];

    volatile int running;
    volatile int link_dead;
    int timing_started;
    int ctrl_started;
    int ka_started;
    pthread_t timing_thr;
    pthread_t ctrl_thr;
    pthread_t ka_thr;

    AirplaySenderStats stats;
};

static inline uint64_t ap_mono_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)ts.tv_nsec / 1000ULL;
}

static inline uint64_t ap_now_ntp(const AirplaySender *s) {
    int64_t us = (int64_t)ap_mono_us() + (s ? s->ntp_offset_us : 0);
    if (us < 0) us = 0;
    uint64_t sec = (uint64_t)(us / 1000000LL) + NTP_EPOCH_DELTA;
    uint64_t rem_us = (uint64_t)(us % 1000000LL);
    uint64_t frac = (rem_us << 32) / 1000000ULL;
    return (sec << 32) | (frac & 0xFFFFFFFFULL);
}

static inline void ap_wr16be(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static inline void ap_wr32be(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static inline void ap_wr64be(uint8_t *p, uint64_t v) {
    ap_wr32be(p, (uint32_t)(v >> 32));
    ap_wr32be(p + 4, (uint32_t)v);
}

void *airplay_rtp_timing_thread(void *arg);
void *airplay_rtp_control_thread(void *arg);
void *airplay_keepalive_thread(void *arg);
void  airplay_detect_client_identity(const char *release_path,
                                     char *name_out, size_t name_cap,
                                     char *model_out, size_t model_cap);
int   airplay_build_setup_phase1(const AirplaySender *s,
                                 uint8_t **out_bytes, size_t *out_len);
int   airplay_build_setup_phase2(const AirplaySender *s,
                                 uint8_t **out_bytes, size_t *out_len);
void  airplay_alac_cookie(uint8_t out[24], uint32_t spf, uint32_t rate);
size_t airplay_alac_encode_verbatim(const int16_t *pcm, uint32_t frames, uint8_t *out);
int   airplay_bind_ephemeral_udp(uint16_t *out_port, int qos);
int   airplay_tcp_connect_timeout(const char *ip, uint16_t port, int timeout_ms);
int   airplay_tcp_write_all(int fd, const uint8_t *buf, size_t len);
int   airplay_tcp_read_exact(int fd, uint8_t *buf, size_t len, int timeout_ms,
                             const volatile int *running);

#endif
