/* airplayd/sender.c - AirPlay 2 RTSP session, HomeKit transient pairing, SETUP & control. */
#define _GNU_SOURCE
#include "airplayd/sender_internal.h"
#include "airplayd/bplist.h"
#include "airplayd/tlv8.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

static void set_err(AirplaySender *s, const char *msg) {
    pthread_mutex_lock(&s->stats_mu);
    snprintf(s->stats.error, sizeof(s->stats.error), "%s", msg ? msg : "");
    pthread_mutex_unlock(&s->stats_mu);
}

typedef struct {
    int status;
    char headers[4096];
    uint8_t *body;
    size_t body_len;
} RtspResp;

static void rtsp_resp_free(RtspResp *r) {
    free(r->body);
    memset(r, 0, sizeof(*r));
}

static int parse_content_length(const char *hdrs) {
    const char *p = hdrs;
    while (*p) {
        if (strncasecmp(p, "Content-Length:", 15) == 0) return atoi(p + 15);
        const char *nl = strchr(p, '\n');
        if (!nl) break;
        p = nl + 1;
    }
    return 0;
}

static int extract_header(const char *hdrs, const char *name, char *out, size_t cap) {
    size_t nlen = strlen(name);
    const char *p = hdrs;
    while (*p) {
        if (strncasecmp(p, name, nlen) == 0 && p[nlen] == ':') {
            const char *v = p + nlen + 1;
            while (*v == ' ' || *v == '\t') v++;
            const char *eol = strpbrk(v, "\r\n");
            size_t len = eol ? (size_t)(eol - v) : strlen(v);
            if (len >= cap) len = cap - 1;
            memcpy(out, v, len);
            out[len] = 0;
            return 0;
        }
        const char *nl = strchr(p, '\n');
        if (!nl) break;
        p = nl + 1;
    }
    return -1;
}

static int parse_rtsp_response_buf(const uint8_t *raw, size_t raw_len, RtspResp *out) {
    memset(out, 0, sizeof(*out));
    const uint8_t *sep = NULL;
    for (size_t i = 0; i + 4 <= raw_len; i++) {
        if (raw[i] == '\r' && raw[i+1] == '\n' && raw[i+2] == '\r' && raw[i+3] == '\n') {
            sep = raw + i;
            break;
        }
    }
    if (!sep) return -1;
    size_t hlen = (size_t)(sep - raw);
    if (hlen >= sizeof(out->headers)) hlen = sizeof(out->headers) - 1;
    memcpy(out->headers, raw, hlen);
    out->headers[hlen] = 0;
    const char *sp = strchr(out->headers, ' ');
    out->status = sp ? atoi(sp + 1) : 0;

    size_t blen = raw_len - (size_t)((sep + 4) - raw);
    if (blen > 0) {
        out->body = malloc(blen);
        if (!out->body) return -1;
        memcpy(out->body, sep + 4, blen);
        out->body_len = blen;
    }
    return 0;
}

static int rtsp_exchange_locked(AirplaySender *s, const char *method, const char *uri,
                                const char *extra_hdrs, const char *content_type,
                                const uint8_t *body, size_t body_len,
                                RtspResp *resp, int timeout_ms) {
    char hbuf[2048];
    uint32_t cseq = ++s->cseq;
    const char *cname = s->client_name[0] ? s->client_name : "musicOS";
    int hlen = snprintf(hbuf, sizeof(hbuf),
        "%s %s RTSP/1.0\r\n"
        "CSeq: %u\r\n"
        "User-Agent: AirPlay/745.83\r\n"
        "X-Apple-Client-Name: %s\r\n"
        "X-Apple-Device-ID: %s\r\n"
        "DACP-ID: %s\r\n"
        "Client-Instance: %s\r\n"
        "Active-Remote: 1234567890\r\n"
        "%s%s%s%s%s%s%s"
        "Content-Length: %zu\r\n\r\n",
        method, uri, cseq, cname, s->client_dev_id, s->dacp_id, s->dacp_id,
        s->rtsp_session[0] ? "Session: " : "",
        s->rtsp_session[0] ? s->rtsp_session : "",
        s->rtsp_session[0] ? "\r\n" : "",
        content_type ? "Content-Type: " : "",
        content_type ? content_type : "",
        content_type ? "\r\n" : "",
        extra_hdrs ? extra_hdrs : "",
        body_len);
    if (hlen < 0 || (size_t)hlen >= sizeof(hbuf)) return -1;

    size_t req_len = (size_t)hlen + body_len;
    uint8_t *req = malloc(req_len);
    if (!req) return -1;
    memcpy(req, hbuf, (size_t)hlen);
    if (body_len > 0) memcpy(req + hlen, body, body_len);

    int wrc;
    if (s->ctrl_cipher.active) {
        uint8_t *enc = NULL;
        size_t enc_len = 0;
        if (airplay_ctrl_encrypt(&s->ctrl_cipher, req, req_len, &enc, &enc_len) != 0) {
            free(req);
            return -1;
        }
        wrc = airplay_tcp_write_all(s->rtsp_fd, enc, enc_len);
        free(enc);
    } else {
        wrc = airplay_tcp_write_all(s->rtsp_fd, req, req_len);
    }
    free(req);
    if (wrc != 0) return -1;

    uint8_t *raw = NULL;
    size_t raw_len = 0, raw_cap = 0;
    uint64_t deadline = ap_mono_us() + (uint64_t)timeout_ms * 1000ULL;

    while (1) {
        if (s->ctrl_cipher.active) {
            const volatile int *runp = s->running ? &s->running : NULL;
            uint8_t lbuf[2];
            int rem = (int)((deadline > ap_mono_us()) ? (deadline - ap_mono_us()) / 1000ULL : 0);
            if (rem <= 0 || airplay_tcp_read_exact(s->rtsp_fd, lbuf, 2, rem, runp) != 0) { free(raw); return -1; }
            uint16_t blen = (uint16_t)(lbuf[0] | (lbuf[1] << 8));
            uint8_t *ct = malloc((size_t)blen + 16);
            if (!ct) { free(raw); return -1; }
            rem = (int)((deadline > ap_mono_us()) ? (deadline - ap_mono_us()) / 1000ULL : 0);
            if (rem <= 0 || airplay_tcp_read_exact(s->rtsp_fd, ct, (size_t)blen + 16, rem, runp) != 0) {
                free(ct); free(raw); return -1;
            }
            if (raw_len + blen + 1 > raw_cap) {
                size_t nc = raw_cap ? raw_cap * 2 : 4096;
                while (nc < raw_len + blen + 1) nc *= 2;
                uint8_t *p = realloc(raw, nc);
                if (!p) { free(ct); free(raw); return -1; }
                raw = p; raw_cap = nc;
            }
            int drc = airplay_ctrl_decrypt_block(&s->ctrl_cipher, blen, ct, raw + raw_len);
            free(ct);
            if (drc != 0) { free(raw); return -1; }
            raw_len += blen;
            raw[raw_len] = 0;
        } else {
            int rem = (int)((deadline > ap_mono_us()) ? (deadline - ap_mono_us()) / 1000ULL : 0);
            if (rem <= 0) { free(raw); return -1; }
            struct pollfd pfd = { .fd = s->rtsp_fd, .events = POLLIN };
            int pr = poll(&pfd, 1, rem);
            if (pr <= 0) { free(raw); return -1; }
            uint8_t tmp[2048];
            ssize_t n = recv(s->rtsp_fd, tmp, sizeof(tmp), 0);
            if (n <= 0) { free(raw); return -1; }
            if (raw_len + (size_t)n + 1 > raw_cap) {
                size_t nc = raw_cap ? raw_cap * 2 : 4096;
                while (nc < raw_len + (size_t)n + 1) nc *= 2;
                uint8_t *p = realloc(raw, nc);
                if (!p) { free(raw); return -1; }
                raw = p; raw_cap = nc;
            }
            memcpy(raw + raw_len, tmp, (size_t)n);
            raw_len += (size_t)n;
            raw[raw_len] = 0;
        }

        const uint8_t *sep = NULL;
        for (size_t i = 0; i + 4 <= raw_len; i++) {
            if (raw[i] == '\r' && raw[i+1] == '\n' && raw[i+2] == '\r' && raw[i+3] == '\n') {
                sep = raw + i;
                break;
            }
        }
        if (sep) {
            size_t hsz = (size_t)(sep - raw);
            char tmp_hdr[4096];
            size_t cp = hsz < sizeof(tmp_hdr) - 1 ? hsz : sizeof(tmp_hdr) - 1;
            memcpy(tmp_hdr, raw, cp);
            tmp_hdr[cp] = 0;
            int cl = parse_content_length(tmp_hdr);
            if (cl < 0) cl = 0;
            if (raw_len >= hsz + 4 + (size_t)cl) {
                int prc = parse_rtsp_response_buf(raw, hsz + 4 + (size_t)cl, resp);
                free(raw);
                return prc;
            }
        }
    }
}

static int do_pair_setup(AirplaySender *s, const char *pin) {
    AirplaySrp srp;
    if (airplay_srp_init(&srp) != 0) { set_err(s, "@i18n:AP_SRP_INIT"); return -1; }

    RtspResp resp;
    memset(&resp, 0, sizeof(resp));
    TlvBuf m1;
    tlv_buf_init(&m1);
    tlv_put_u8(&m1, TLV_METHOD, 0x00);
    tlv_put_u8(&m1, TLV_STATE, 0x01);
    tlv_put_u32_le(&m1, TLV_FLAGS, 0x00000010U);
    int rc = rtsp_exchange_locked(s, "POST", "/pair-setup", "X-Apple-HKP: 4\r\n",
                                  "application/octet-stream", m1.data, m1.len, &resp, 5000);
    tlv_buf_free(&m1);
    if (rc != 0 || resp.status != 200) {
        if (resp.status == 403 || resp.status == 470)
            set_err(s, "@i18n:AP_POLICY_DENY");
        else
            set_err(s, "@i18n:AP_M1M2_DENY");
        rtsp_resp_free(&resp);
        return -1;
    }

    uint8_t tlv_err = 0;
    if (tlv_get_u8(resp.body, resp.body_len, TLV_ERROR, &tlv_err) == 0) {
        snprintf(s->stats.error, sizeof(s->stats.error), "@i18n:AP_M2_ERR|0x%02x", tlv_err);
        rtsp_resp_free(&resp);
        return -1;
    }
    uint8_t salt[16], srv_B[384];
    int salt_n = tlv_get(resp.body, resp.body_len, TLV_SALT, salt, sizeof(salt));
    int B_n = tlv_get(resp.body, resp.body_len, TLV_PUBLIC_KEY, srv_B, sizeof(srv_B));
    rtsp_resp_free(&resp);
    if (salt_n != 16 || B_n <= 0 || airplay_srp_process_m2(&srp, pin, salt, srv_B, (size_t)B_n) != 0) {
        set_err(s, "@i18n:AP_SRP_NEG");
        return -1;
    }

    TlvBuf m3;
    tlv_buf_init(&m3);
    tlv_put_u8(&m3, TLV_STATE, 0x03);
    tlv_put(&m3, TLV_PUBLIC_KEY, srp.pub_A, 384);
    tlv_put(&m3, TLV_PROOF, srp.proof_M1, 64);
    rc = rtsp_exchange_locked(s, "POST", "/pair-setup", "X-Apple-HKP: 4\r\n",
                              "application/octet-stream", m3.data, m3.len, &resp, 5000);
    tlv_buf_free(&m3);
    if (rc != 0 || resp.status != 200) {
        set_err(s, "@i18n:AP_M3M4_AUTH");
        rtsp_resp_free(&resp);
        return -1;
    }
    if (tlv_get_u8(resp.body, resp.body_len, TLV_ERROR, &tlv_err) == 0) {
        if (tlv_err == 0x02) set_err(s, "@i18n:AP_AUTH_FAIL");
        else snprintf(s->stats.error, sizeof(s->stats.error), "@i18n:AP_M4_ERR|0x%02x", tlv_err);
        rtsp_resp_free(&resp);
        return -1;
    }
    uint8_t srv_M2[64];
    int m2_n = tlv_get(resp.body, resp.body_len, TLV_PROOF, srv_M2, sizeof(srv_M2));
    rtsp_resp_free(&resp);
    if (m2_n != 64 || airplay_srp_verify_m4(&srp, srv_M2) != 0) {
        set_err(s, "@i18n:AP_PROOF_ERR");
        return -1;
    }

    uint8_t wkey[32], rkey[32];
    if (airplay_hkdf_sha512(srp.shared_K, 64, "Control-Salt",
                            "Control-Write-Encryption-Key", wkey, 32) != 0 ||
        airplay_hkdf_sha512(srp.shared_K, 64, "Control-Salt",
                            "Control-Read-Encryption-Key", rkey, 32) != 0) {
        set_err(s, "@i18n:AP_KEY_DERIVE");
        return -1;
    }
    airplay_ctrl_cipher_init(&s->ctrl_cipher, wkey, rkey);
    return 0;
}

AirplaySender *airplay_sender_create(void) {
    AirplaySender *s = calloc(1, sizeof(*s));
    if (!s) return NULL;
    pthread_mutex_init(&s->rtsp_mu, NULL);
    pthread_mutex_init(&s->tx_mu, NULL);
    pthread_mutex_init(&s->retx_mu, NULL);
    pthread_mutex_init(&s->stats_mu, NULL);
    s->rtsp_fd = s->event_fd = s->data_fd = s->ctrl_fd = s->timing_fd = -1;
    airplay_detect_client_identity("/etc/musicos-release",
                                   s->client_name, sizeof(s->client_name),
                                   s->client_model, sizeof(s->client_model));
    snprintf(s->stats.codec, sizeof(s->stats.codec), "ALAC");
    return s;
}

void airplay_sender_destroy(AirplaySender *s) {
    if (!s) return;
    airplay_sender_disconnect(s);
    pthread_mutex_destroy(&s->rtsp_mu);
    pthread_mutex_destroy(&s->tx_mu);
    pthread_mutex_destroy(&s->retx_mu);
    pthread_mutex_destroy(&s->stats_mu);
    free(s);
}

int airplay_sender_connect(AirplaySender *s, const AirplaySenderTarget *t) {
    if (!s || !t || !t->ip[0] || t->port == 0) return -1;
    airplay_sender_disconnect(s);

    pthread_mutex_lock(&s->stats_mu);
    memset(&s->stats, 0, sizeof(s->stats));
    snprintf(s->stats.codec, sizeof(s->stats.codec), "ALAC");
    s->stats.sample_rate = AP_RATE;
    s->stats.volume = t->initial_vol;
    pthread_mutex_unlock(&s->stats_mu);

    struct timespec rts;
    clock_gettime(CLOCK_REALTIME, &rts);
    int64_t real_us = (int64_t)rts.tv_sec * 1000000LL + (int64_t)rts.tv_nsec / 1000LL;
    s->ntp_offset_us = real_us - (int64_t)ap_mono_us();

    uint8_t rnd[48];
    if (airplay_rand_bytes(rnd, sizeof(rnd)) != 0) { set_err(s, "@i18n:AP_RAND_ERR"); return -1; }
    snprintf(s->client_dev_id, sizeof(s->client_dev_id), "%02X:%02X:%02X:%02X:%02X:%02X",
             (rnd[0] | 0x02) & 0xFE, rnd[1], rnd[2], rnd[3], rnd[4], rnd[5]);
    snprintf(s->dacp_id, sizeof(s->dacp_id), "%02X%02X%02X%02X%02X%02X",
             (rnd[0] | 0x02) & 0xFE, rnd[1], rnd[2], rnd[3], rnd[4], rnd[5]);
    snprintf(s->session_uuid, sizeof(s->session_uuid),
             "%02X%02X%02X%02X-%02X%02X-4%01X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X",
             rnd[6], rnd[7], rnd[8], rnd[9], rnd[10], rnd[11],
             rnd[12] & 0x0F, rnd[13], (rnd[14] & 0x3F) | 0x80, rnd[15],
             rnd[16], rnd[17], rnd[18], rnd[19], rnd[20], rnd[21]);
    snprintf(s->remote_ip, sizeof(s->remote_ip), "%s", t->ip);
    s->remote_port = t->port;
    snprintf(s->rtsp_uri, sizeof(s->rtsp_uri), "rtsp://%s/%s", s->remote_ip, s->session_uuid);
    s->rtsp_session[0] = 0;
    s->cseq = 0;
    memset(&s->ctrl_cipher, 0, sizeof(s->ctrl_cipher));
    airplay_rand_bytes(s->shk, sizeof(s->shk));
    airplay_rand_bytes((uint8_t *)&s->ssrc, sizeof(s->ssrc));
    airplay_rand_bytes((uint8_t *)&s->stream_conn_id, sizeof(s->stream_conn_id));
    s->rtp_seq = 1;
    s->rtp_ts = 0;
    s->marker_next = 1;
    s->sync_first = 1;
    s->flush_pending = 0;
    s->accum_frames = 0;
    s->next_send_us = s->last_sync_us = s->last_feedback_us = 0;
    memset(s->retx, 0, sizeof(s->retx));

    s->rtsp_fd = airplay_tcp_connect_timeout(s->remote_ip, s->remote_port, 5000);
    if (s->rtsp_fd < 0) { set_err(s, "@i18n:AP_TCP_ERR"); return -1; }

    RtspResp resp;
    memset(&resp, 0, sizeof(resp));
    if (rtsp_exchange_locked(s, "GET", "/info", NULL, NULL, NULL, 0, &resp, 5000) != 0 ||
        resp.status != 200) {
        set_err(s, "@i18n:AP_INFO_ERR");
        rtsp_resp_free(&resp);
        goto fail;
    }
    rtsp_resp_free(&resp);

    if (do_pair_setup(s, t->pin[0] ? t->pin : "3939") != 0) goto fail;

    if (rtsp_exchange_locked(s, "OPTIONS", "*", NULL, NULL, NULL, 0, &resp, 4000) == 0)
        rtsp_resp_free(&resp);

    s->timing_fd = airplay_bind_ephemeral_udp(&s->local_timing_port, 0);
    s->ctrl_fd = airplay_bind_ephemeral_udp(&s->local_ctrl_port, 0);
    s->data_fd = airplay_bind_ephemeral_udp(NULL, 1);
    if (s->timing_fd < 0 || s->ctrl_fd < 0 || s->data_fd < 0) {
        set_err(s, "@i18n:AP_UDP_BIND");
        goto fail;
    }

    s->running = 1;
    s->link_dead = 0;
    if (pthread_create(&s->timing_thr, NULL, airplay_rtp_timing_thread, s) == 0)
        s->timing_started = 1;

    /* SETUP Phase 1 */
    uint8_t *p1_bytes = NULL; size_t p1_len = 0;
    if (airplay_build_setup_phase1(s, &p1_bytes, &p1_len) != 0) {
        set_err(s, "@i18n:AP_SETUP1_ENC");
        goto fail;
    }
    int rc = rtsp_exchange_locked(s, "SETUP", s->rtsp_uri, NULL,
                                  "application/x-apple-binary-plist",
                                  p1_bytes, p1_len, &resp, 5000);
    free(p1_bytes);
    if (rc != 0 || resp.status != 200) {
        snprintf(s->stats.error, sizeof(s->stats.error), "@i18n:AP_SETUP1_ERR|%d", resp.status);
        rtsp_resp_free(&resp);
        goto fail;
    }
    if (extract_header(resp.headers, "Session", s->rtsp_session, sizeof(s->rtsp_session)) != 0)
        snprintf(s->rtsp_session, sizeof(s->rtsp_session), "1");
    BpNode *r1 = bp_decode(resp.body, resp.body_len);
    rtsp_resp_free(&resp);
    if (r1) {
        uint64_t evp = 0, tp = 0;
        if (bp_get_u64(r1, "eventPort", &evp) == 0) s->stats.event_port = (uint16_t)evp;
        if (bp_get_u64(r1, "timingPort", &tp) == 0) s->stats.timing_port = (uint16_t)tp;
        bp_free(r1);
    }
    if (s->stats.event_port > 0)
        s->event_fd = airplay_tcp_connect_timeout(s->remote_ip, s->stats.event_port, 2000);

    /* SETUP Phase 2 (Realtime ALAC PT=96) */
    uint8_t *p2_bytes = NULL; size_t p2_len = 0;
    if (airplay_build_setup_phase2(s, &p2_bytes, &p2_len) != 0) {
        set_err(s, "@i18n:AP_SETUP2_ENC");
        goto fail;
    }
    rc = rtsp_exchange_locked(s, "SETUP", s->rtsp_uri, NULL,
                              "application/x-apple-binary-plist",
                              p2_bytes, p2_len, &resp, 5000);
    free(p2_bytes);
    if (rc != 0 || resp.status != 200) {
        snprintf(s->stats.error, sizeof(s->stats.error), "@i18n:AP_SETUP2_ERR|%d", resp.status);
        rtsp_resp_free(&resp);
        goto fail;
    }
    BpNode *r2 = bp_decode(resp.body, resp.body_len);
    rtsp_resp_free(&resp);
    if (r2) {
        const BpNode *arr = bp_dict_get(r2, "streams");
        if (arr && arr->type == BP_ARRAY && arr->u.arr.count > 0) {
            const BpNode *s0 = arr->u.arr.items[0];
            uint64_t dp = 0, cp = 0;
            if (bp_get_u64(s0, "dataPort", &dp) == 0) s->stats.data_port = (uint16_t)dp;
            if (bp_get_u64(s0, "controlPort", &cp) == 0) s->stats.control_port = (uint16_t)cp;
        }
        bp_free(r2);
    }
    if (s->stats.data_port == 0) { set_err(s, "@i18n:AP_SETUP2_PORT"); goto fail; }

    memset(&s->remote_data, 0, sizeof(s->remote_data));
    s->remote_data.sin_family = AF_INET;
    s->remote_data.sin_port = htons(s->stats.data_port);
    inet_pton(AF_INET, s->remote_ip, &s->remote_data.sin_addr);

    memset(&s->remote_ctrl, 0, sizeof(s->remote_ctrl));
    s->remote_ctrl.sin_family = AF_INET;
    s->remote_ctrl.sin_port = htons(s->stats.control_port);
    inet_pton(AF_INET, s->remote_ip, &s->remote_ctrl.sin_addr);

    if (pthread_create(&s->ctrl_thr, NULL, airplay_rtp_control_thread, s) == 0)
        s->ctrl_started = 1;

    char rec_hdr[128];
    snprintf(rec_hdr, sizeof(rec_hdr), "Range: npt=0-\r\nRTP-Info: seq=%u;rtptime=%u\r\n",
             s->rtp_seq, s->rtp_ts);
    if (rtsp_exchange_locked(s, "RECORD", s->rtsp_uri, rec_hdr, NULL, NULL, 0, &resp, 3000) == 0)
        rtsp_resp_free(&resp);

    pthread_mutex_lock(&s->stats_mu);
    s->stats.connected = 1;
    pthread_mutex_unlock(&s->stats_mu);
    s->last_feedback_us = ap_mono_us();
    airplay_sender_set_volume(s, t->initial_vol);
    if (pthread_create(&s->ka_thr, NULL, airplay_keepalive_thread, s) == 0)
        s->ka_started = 1;
    return 0;

fail:
    airplay_sender_disconnect(s);
    return -1;
}

void airplay_sender_disconnect(AirplaySender *s) {
    if (!s) return;
    s->running = 0;
    /* Barrier: wait for any in-flight UDP TX packet (sub-ms, never sleeps). */
    pthread_mutex_lock(&s->tx_mu);
    pthread_mutex_unlock(&s->tx_mu);
    if (s->ka_started)     { pthread_join(s->ka_thr, NULL);     s->ka_started = 0; }
    if (s->timing_started) { pthread_join(s->timing_thr, NULL); s->timing_started = 0; }
    if (s->ctrl_started)   { pthread_join(s->ctrl_thr, NULL);   s->ctrl_started = 0; }

    pthread_mutex_lock(&s->rtsp_mu);
    pthread_mutex_lock(&s->stats_mu);
    int was_conn = s->stats.connected;
    s->stats.connected = 0;
    s->stats.streaming = 0;
    pthread_mutex_unlock(&s->stats_mu);
    if (s->rtsp_fd >= 0 && was_conn && !s->link_dead) {
        RtspResp resp;
        if (rtsp_exchange_locked(s, "TEARDOWN", s->rtsp_uri, NULL, NULL, NULL, 0, &resp, 1500) == 0)
            rtsp_resp_free(&resp);
    }
    if (s->rtsp_fd >= 0)   { close(s->rtsp_fd);   s->rtsp_fd = -1; }
    if (s->event_fd >= 0)  { close(s->event_fd);  s->event_fd = -1; }
    if (s->data_fd >= 0)   { close(s->data_fd);   s->data_fd = -1; }
    if (s->ctrl_fd >= 0)   { close(s->ctrl_fd);   s->ctrl_fd = -1; }
    if (s->timing_fd >= 0) { close(s->timing_fd); s->timing_fd = -1; }
    pthread_mutex_unlock(&s->rtsp_mu);
}

int airplay_sender_flush(AirplaySender *s) {
    if (!s || !s->running) return -1;
    s->flush_pending = 1;
    pthread_mutex_lock(&s->stats_mu);
    s->stats.streaming = 0;
    pthread_mutex_unlock(&s->stats_mu);
    pthread_mutex_lock(&s->tx_mu);
    uint16_t seq = s->rtp_seq;
    uint32_t ts = s->rtp_ts;
    pthread_mutex_unlock(&s->tx_mu);
    pthread_mutex_lock(&s->rtsp_mu);
    char hdr[128];
    snprintf(hdr, sizeof(hdr), "RTP-Info: seq=%u;rtptime=%u\r\n", seq, ts);
    RtspResp resp;
    int rc = rtsp_exchange_locked(s, "FLUSH", s->rtsp_uri, hdr, NULL, NULL, 0, &resp, 2000);
    if (rc == 0) rtsp_resp_free(&resp);
    pthread_mutex_unlock(&s->rtsp_mu);
    return rc;
}

int airplay_sender_set_volume(AirplaySender *s, int volume_0_120) {
    if (!s || !s->running) return -1;
    if (volume_0_120 < 0) volume_0_120 = 0;
    if (volume_0_120 > 120) volume_0_120 = 120;
    pthread_mutex_lock(&s->stats_mu);
    s->stats.volume = volume_0_120;
    pthread_mutex_unlock(&s->stats_mu);
    double db = (volume_0_120 == 0) ? -144.0 : (-30.0 + 30.0 * ((double)volume_0_120 / 120.0));
    char body[64];
    int blen = snprintf(body, sizeof(body), "volume: %.2f\r\n", db);
    pthread_mutex_lock(&s->rtsp_mu);
    RtspResp resp;
    int rc = rtsp_exchange_locked(s, "SET_PARAMETER", s->rtsp_uri, NULL,
                                  "text/parameters", (const uint8_t *)body, (size_t)blen,
                                  &resp, 2000);
    if (rc == 0) rtsp_resp_free(&resp);
    pthread_mutex_unlock(&s->rtsp_mu);
    return rc;
}

int airplay_sender_keepalive(AirplaySender *s) {
    if (!s || !s->running) return 0;
    uint64_t now = ap_mono_us();
    if (now - s->last_feedback_us < 2500000ULL) return 0;
    s->last_feedback_us = now;
    pthread_mutex_lock(&s->rtsp_mu);
    RtspResp resp;
    /* 8 s timeout gives TCP enough room to recover from double-Wi-Fi loss
     * or a multi-AP roaming blackout without killing the session. */
    int rc = rtsp_exchange_locked(s, "POST", "/feedback", NULL, NULL, NULL, 0, &resp, 8000);
    if (rc == 0) rtsp_resp_free(&resp);
    pthread_mutex_unlock(&s->rtsp_mu);
    if (rc != 0) set_err(s, "@i18n:AP_HEARTBEAT");
    return rc;
}

void airplay_sender_stats(AirplaySender *s, AirplaySenderStats *out) {
    if (!s || !out) return;
    pthread_mutex_lock(&s->stats_mu);
    *out = s->stats;
    pthread_mutex_unlock(&s->stats_mu);
}
