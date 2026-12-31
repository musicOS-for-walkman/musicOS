// SPDX-License-Identifier: MIT
/* musicos-dsp-reverb: MIT open-source reference external DSP provider (RFC-0004).
 *
 * Links ONLY the MIT wire layer (wire/dsp_shm.h, wire/dsp_proto.h, wire/json.h)
 * and reverb_core.c — zero musicosd headers or dependencies.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "reverb_core.h"

#include <wire/dsp_proto.h>
#include <wire/dsp_shm.h>
#include <wire/json.h>

#include <errno.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

typedef struct {
    int open;
    uint32_t session_id;
    DspPcmFormat format;
    uint32_t rate;
    uint32_t channels;
    uint32_t max_frames;
    int data_fd;
    DspShmRegion shm;
    ReverbState *dsp;
} ReverbSession;

typedef struct {
    int enabled;
    ReverbParams params;
    uint64_t param_gen;
    ReverbSession sess;
    int quit;
} ReverbApp;

static void session_close(ReverbSession *s) {
    if (!s) return;
    if (s->data_fd >= 0) close(s->data_fd);
    dsp_shm_unmap(&s->shm);
    free(s->dsp);
    memset(s, 0, sizeof(*s));
    s->data_fd = -1;
    s->shm.fd = -1;
}

static int connect_ctrl_sock(const char *path) {
    if (!path || !path[0]) return -1;
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    if (strlen(path) >= sizeof(sa.sun_path)) {
        close(fd);
        return -1;
    }
    snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", path);
    if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void send_err(int ctrl_fd, long long id, const char *err) {
    char buf[512];
    JsonWriter w;
    json_init(&w, buf, sizeof(buf));
    json_obj_open(&w, NULL);
    json_int(&w, "id", id);
    json_bool(&w, "ok", 0);
    json_str(&w, "error", err ? err : "error");
    json_obj_close(&w);
    const char *s = json_done(&w);
    if (s) dsp_ctrl_send_line(ctrl_fd, s, strlen(s), NULL, 0, DSP_CTRL_TIMEOUT_MS);
}

static void write_effect_states(JsonWriter *w, const ReverbApp *app) {
    json_arr_open(w, "effect_states");
    json_obj_open(w, NULL);
    json_str(w, "id", "reverb");
    json_str(w, "effective_state", app->enabled ? "active" : "off");
    json_str(w, "bypass_reason", "");
    json_obj_close(w);
    json_arr_close(w);
}

static void apply_effect_config(ReverbApp *app, const JsonVal *effects_arr) {
    if (!effects_arr || effects_arr->type != JSON_ARR) return;
    for (const JsonVal *e = effects_arr->child; e; e = e->next) {
        if (e->type != JSON_OBJ) continue;
        char eid[48] = { 0 };
        if (!json_str_to(json_get(e, "id"), eid, sizeof(eid))) continue;
        if (strcmp(eid, "reverb") != 0) continue;

        const JsonVal *en = json_get(e, "enabled");
        if (en && en->type == JSON_BOOL) app->enabled = en->bval ? 1 : 0;
        else if (en && en->type == JSON_NUM) app->enabled = (en->num != 0.0) ? 1 : 0;

        const JsonVal *pm = json_get(e, "params");
        if (pm && pm->type == JSON_OBJ) {
            const JsonVal *pv = json_get(pm, "preset");
            if (pv && pv->type == JSON_STR) {
                char pstr[32] = { 0 };
                ReverbPreset pr;
                if (json_str_to(pv, pstr, sizeof(pstr)) &&
                    reverb_preset_parse(pstr, &pr) == 0) {
                    if (pr != REVERB_PRESET_CUSTOM) {
                        reverb_params_apply_preset(&app->params, pr);
                    } else {
                        app->params.preset = REVERB_PRESET_CUSTOM;
                    }
                }
            }
            const JsonVal *rs = json_get(pm, "room_size");
            if (rs && rs->type == JSON_NUM) app->params.room_size = (float)rs->num;
            const JsonVal *dp = json_get(pm, "damping");
            if (dp && dp->type == JSON_NUM) app->params.damping = (float)dp->num;
            const JsonVal *wp = json_get(pm, "wet_pct");
            if (wp && wp->type == JSON_NUM) app->params.wet_pct = (int)llround(wp->num);
            const JsonVal *pd = json_get(pm, "pre_delay_ms");
            if (pd && pd->type == JSON_NUM) app->params.pre_delay_ms = (int)llround(pd->num);
            const JsonVal *fr = json_get(pm, "freeze");
            if (fr && fr->type == JSON_BOOL) app->params.freeze = fr->bval ? 1 : 0;
            else if (fr && fr->type == JSON_NUM) app->params.freeze = (fr->num != 0.0) ? 1 : 0;
        }
        if (app->sess.open && app->sess.dsp)
            reverb_set_params(app->sess.dsp, &app->params);
    }
}

static void handle_hello(int ctrl_fd, long long id) {
    char buf[8192];
    JsonWriter w;
    json_init(&w, buf, sizeof(buf));
    json_obj_open(&w, NULL);
    json_int(&w, "id", id);
    json_bool(&w, "ok", 1);
    json_int(&w, "protocol_version", DSP_PROTO_VERSION);
    json_str(&w, "provider_id", "reverb");
    json_str(&w, "name", "Stereo Reverb");
    json_str(&w, "version", "1.0.0");
    json_str(&w, "vendor", "musicOS");

    json_obj_open(&w, "capabilities");
    json_arr_open(&w, "formats");
    json_str(&w, NULL, "s32le");
    json_str(&w, NULL, "f32le");
    json_arr_close(&w);
    json_arr_open(&w, "sample_rates");
    static const int rates[] = { 44100, 48000, 88200, 96000, 176400, 192000 };
    for (size_t i = 0; i < sizeof(rates) / sizeof(rates[0]); i++) json_int(&w, NULL, rates[i]);
    json_arr_close(&w);
    json_arr_open(&w, "channels");
    json_int(&w, NULL, 2);
    json_arr_close(&w);
    json_str(&w, "block_mode", "flexible");
    json_int(&w, "min_block_frames", 32);
    json_int(&w, "max_block_frames", 2048);
    json_int(&w, "preferred_block_frames", 512);
    json_obj_open(&w, "block_frames_by_rate");
    json_obj_close(&w);
    json_bool(&w, "supports_drain", 1);
    json_bool(&w, "realtime_safe_params", 1);
    json_obj_close(&w);

    json_arr_open(&w, "effects");
    json_obj_open(&w, NULL);
    json_str(&w, "id", "reverb");
    json_str(&w, "title", "Stereo Reverb");
    json_str(&w, "description", "Freeverb-style stereo room reverb");
    json_bool(&w, "default_enabled", 1);
    json_arr_open(&w, "supported_sample_rates");
    for (size_t i = 0; i < sizeof(rates) / sizeof(rates[0]); i++) json_int(&w, NULL, rates[i]);
    json_arr_close(&w);
    json_arr_open(&w, "supported_routes");
    json_str(&w, NULL, "wired");
    json_str(&w, NULL, "bt");
    json_str(&w, NULL, "airplay");
    json_str(&w, NULL, "sim");
    json_str(&w, NULL, "mix");
    json_str(&w, NULL, "usbdac");
    json_str(&w, NULL, "btsink");
    json_arr_close(&w);
    json_bool(&w, "changes_output_rate", 0);
    json_obj_open(&w, "rate_ratios");
    json_obj_close(&w);
    json_num(&w, "headroom_db", -1.5);
    json_bool(&w, "host_apply_headroom", 0);

    json_arr_open(&w, "params");
    /* preset */
    json_obj_open(&w, NULL);
    json_str(&w, "key", "preset"); json_str(&w, "title", "Preset");
    json_str(&w, "type", "enum"); json_str(&w, "default", "room");
    json_arr_open(&w, "values");
    json_str(&w, NULL, "room"); json_str(&w, NULL, "hall");
    json_str(&w, NULL, "studio"); json_str(&w, NULL, "custom");
    json_arr_close(&w);
    json_arr_open(&w, "labels");
    json_str(&w, NULL, "Room"); json_str(&w, NULL, "Hall");
    json_str(&w, NULL, "Studio"); json_str(&w, NULL, "Custom");
    json_arr_close(&w);
    json_obj_close(&w);
    /* room_size */
    json_obj_open(&w, NULL);
    json_str(&w, "key", "room_size"); json_str(&w, "title", "Room Size");
    json_str(&w, "type", "float"); json_num(&w, "default", 0.50);
    json_num(&w, "min", 0.0); json_num(&w, "max", 1.0); json_num(&w, "step", 0.05);
    json_obj_close(&w);
    /* damping */
    json_obj_open(&w, NULL);
    json_str(&w, "key", "damping"); json_str(&w, "title", "Damping");
    json_str(&w, "type", "float"); json_num(&w, "default", 0.50);
    json_num(&w, "min", 0.0); json_num(&w, "max", 1.0); json_num(&w, "step", 0.05);
    json_obj_close(&w);
    /* wet_pct */
    json_obj_open(&w, NULL);
    json_str(&w, "key", "wet_pct"); json_str(&w, "title", "Wet Mix");
    json_str(&w, "unit", "%"); json_str(&w, "type", "int");
    json_int(&w, "default", 25); json_int(&w, "min", 0);
    json_int(&w, "max", 100); json_int(&w, "step", 1);
    json_obj_close(&w);
    /* pre_delay_ms */
    json_obj_open(&w, NULL);
    json_str(&w, "key", "pre_delay_ms"); json_str(&w, "title", "Pre-Delay");
    json_str(&w, "unit", "ms"); json_str(&w, "type", "int");
    json_int(&w, "default", 12); json_int(&w, "min", 0);
    json_int(&w, "max", 80); json_int(&w, "step", 1);
    json_obj_close(&w);
    /* freeze */
    json_obj_open(&w, NULL);
    json_str(&w, "key", "freeze"); json_str(&w, "title", "Freeze");
    json_str(&w, "type", "bool"); json_bool(&w, "default", 0);
    json_obj_close(&w);
    json_arr_close(&w);

    json_obj_close(&w);
    json_arr_close(&w);
    json_obj_close(&w);

    const char *s = json_done(&w);
    if (s) dsp_ctrl_send_line(ctrl_fd, s, strlen(s), NULL, 0, DSP_CTRL_TIMEOUT_MS);
}

static void handle_session_open(ReverbApp *app, int ctrl_fd, long long id,
                                const JsonVal *params, int *fds, size_t nfds) {
    if (!params || nfds < 2u) {
        for (size_t i = 0; i < nfds; i++) if (fds[i] >= 0) close(fds[i]);
        send_err(ctrl_fd, id, "missing shm/data fds");
        return;
    }
    int shm_fd = fds[0];
    int data_fd = fds[1];
    for (size_t i = 2u; i < nfds; i++) if (fds[i] >= 0) close(fds[i]);

    uint32_t sid = (uint32_t)json_int_or(json_get(params, "session_id"), 0);
    uint32_t in_rate = (uint32_t)json_int_or(json_get(params, "in_rate"), 0);
    uint32_t channels = (uint32_t)json_int_or(json_get(params, "channels"), 0);
    uint32_t max_frames = (uint32_t)json_int_or(json_get(params, "max_block_frames"), 2048);
    size_t shm_bytes = (size_t)json_int_or(json_get(params, "shm_bytes"), MUSICOS_DSP_SHM_TOTAL_BYTES);
    char fmt_s[16] = { 0 };
    json_str_to(json_get(params, "format"), fmt_s, sizeof(fmt_s));
    DspPcmFormat fmt = dsp_format_parse(fmt_s);

    if (sid == 0u || (fmt != DSP_FMT_S32_LE && fmt != DSP_FMT_F32_LE) ||
        dsp_spec_validate(in_rate, in_rate, channels, fmt, 0u, max_frames) != 0) {
        close(shm_fd);
        close(data_fd);
        send_err(ctrl_fd, id, "unsupported session spec");
        return;
    }

    session_close(&app->sess);

    DspShmRegion shm;
    if (dsp_shm_map_fd(shm_fd, shm_bytes, &shm) != 0) {
        close(shm_fd);
        close(data_fd);
        send_err(ctrl_fd, id, "shm map failed");
        return;
    }
    const MusicosDspShmHeader *hdr = dsp_shm_header(&shm);
    if (hdr->session_id != sid || hdr->in_rate != in_rate ||
        hdr->out_rate != in_rate || hdr->format != (uint32_t)fmt) {
        dsp_shm_unmap(&shm);
        close(data_fd);
        send_err(ctrl_fd, id, "shm header mismatch");
        return;
    }

    ReverbState *dsp = calloc(1, sizeof(*dsp));
    if (!dsp) {
        dsp_shm_unmap(&shm);
        close(data_fd);
        send_err(ctrl_fd, id, "oom");
        return;
    }

    apply_effect_config(app, json_get(params, "effects"));
    reverb_init(dsp, in_rate, &app->params);

    app->sess.open = 1;
    app->sess.session_id = sid;
    app->sess.format = fmt;
    app->sess.rate = in_rate;
    app->sess.channels = channels;
    app->sess.max_frames = hdr->max_frames;
    app->sess.data_fd = data_fd;
    app->sess.shm = shm;
    app->sess.dsp = dsp;

    char buf[1024];
    JsonWriter w;
    json_init(&w, buf, sizeof(buf));
    json_obj_open(&w, NULL);
    json_int(&w, "id", id);
    json_bool(&w, "ok", 1);
    json_int(&w, "out_rate", (long long)in_rate);
    json_int(&w, "rate_ratio", 1);
    json_str(&w, "out_format", dsp_format_name(fmt));
    json_int(&w, "out_channels", (long long)channels);
    json_int(&w, "fixed_block_frames", 0);
    json_int(&w, "latency_frames", 0);
    json_num(&w, "headroom_db", -1.5);
    write_effect_states(&w, app);
    json_obj_close(&w);
    const char *s = json_done(&w);
    if (s) dsp_ctrl_send_line(ctrl_fd, s, strlen(s), NULL, 0, DSP_CTRL_TIMEOUT_MS);
}

static void handle_set_config(ReverbApp *app, int ctrl_fd, long long id,
                              const JsonVal *params) {
    if (params) {
        app->param_gen = (uint64_t)json_int_or(json_get(params, "param_gen"), (long long)app->param_gen);
        apply_effect_config(app, json_get(params, "effects"));
    }
    char buf[1024];
    JsonWriter w;
    json_init(&w, buf, sizeof(buf));
    json_obj_open(&w, NULL);
    json_int(&w, "id", id);
    json_bool(&w, "ok", 1);
    json_int(&w, "param_gen", (long long)app->param_gen);
    json_bool(&w, "needs_reopen", 0);
    json_int(&w, "latency_frames", 0);
    json_num(&w, "headroom_db", -1.5);
    write_effect_states(&w, app);
    json_obj_close(&w);
    const char *s = json_done(&w);
    if (s) dsp_ctrl_send_line(ctrl_fd, s, strlen(s), NULL, 0, DSP_CTRL_TIMEOUT_MS);
}

static void handle_ctrl_line(ReverbApp *app, int ctrl_fd, const char *line,
                             int *fds, size_t nfds) {
    JsonVal arena[512];
    JsonVal *root = json_parse(line, strlen(line), arena, 512);
    if (!root || root->type != JSON_OBJ) {
        for (size_t i = 0; i < nfds; i++) if (fds[i] >= 0) close(fds[i]);
        send_err(ctrl_fd, 0, "invalid json");
        return;
    }
    long long id = json_int_or(json_get(root, "id"), 0);
    char method[64] = { 0 };
    if (!json_str_to(json_get(root, "method"), method, sizeof(method))) {
        for (size_t i = 0; i < nfds; i++) if (fds[i] >= 0) close(fds[i]);
        send_err(ctrl_fd, id, "missing method");
        return;
    }
    const JsonVal *params = json_get(root, "params");

    if (strcmp(method, "dsp.session_open") == 0) {
        handle_session_open(app, ctrl_fd, id, params, fds, nfds);
        return;
    }
    for (size_t i = 0; i < nfds; i++) if (fds[i] >= 0) close(fds[i]);

    if (strcmp(method, "dsp.hello") == 0) {
        handle_hello(ctrl_fd, id);
    } else if (strcmp(method, "dsp.set_config") == 0) {
        handle_set_config(app, ctrl_fd, id, params);
    } else if (strcmp(method, "dsp.session_reset") == 0) {
        if (app->sess.open && app->sess.dsp) reverb_reset(app->sess.dsp);
        char ok[128];
        snprintf(ok, sizeof(ok), "{\"id\":%lld,\"ok\":true}", id);
        dsp_ctrl_send_line(ctrl_fd, ok, strlen(ok), NULL, 0, DSP_CTRL_TIMEOUT_MS);
    } else if (strcmp(method, "dsp.session_close") == 0) {
        session_close(&app->sess);
        char ok[128];
        snprintf(ok, sizeof(ok), "{\"id\":%lld,\"ok\":true}", id);
        dsp_ctrl_send_line(ctrl_fd, ok, strlen(ok), NULL, 0, DSP_CTRL_TIMEOUT_MS);
    } else if (strcmp(method, "dsp.ping") == 0) {
        char ok[128];
        snprintf(ok, sizeof(ok), "{\"id\":%lld,\"ok\":true}", id);
        dsp_ctrl_send_line(ctrl_fd, ok, strlen(ok), NULL, 0, DSP_CTRL_TIMEOUT_MS);
    } else if (strcmp(method, "dsp.shutdown") == 0) {
        session_close(&app->sess);
        char ok[128];
        snprintf(ok, sizeof(ok), "{\"id\":%lld,\"ok\":true}", id);
        dsp_ctrl_send_line(ctrl_fd, ok, strlen(ok), NULL, 0, DSP_CTRL_TIMEOUT_MS);
        app->quit = 1;
    } else {
        send_err(ctrl_fd, id, "unknown method");
    }
}

static void handle_data_block(ReverbApp *app) {
    ReverbSession *s = &app->sess;
    DspBlockReq req;
    int rc = dsp_doorbell_recv_req(s->data_fd, &req, 0);
    if (rc == -EPIPE) {
        session_close(s);
        return;
    }
    if (rc != 0) return;

    DspBlockRsp rsp;
    memset(&rsp, 0, sizeof(rsp));
    rsp.session_id = s->session_id;
    rsp.seq = req.seq;
    rsp.latency_frames = 0u;

    if (req.session_id != s->session_id || req.frames == 0u || req.frames > s->max_frames) {
        rsp.status = -EINVAL;
        dsp_doorbell_send_rsp(s->data_fd, &rsp);
        return;
    }

    if (req.flags & DSP_BLOCK_FLAG_RESET) reverb_reset(s->dsp);

    void *in_buf = dsp_shm_in_buf(&s->shm);
    void *out_buf = dsp_shm_out_buf(&s->shm);
    size_t bytes = (size_t)req.frames * (size_t)s->channels * dsp_pcm_bytes_per_sample(s->format);

    if (!app->enabled || (req.flags & DSP_BLOCK_FLAG_BYPASS)) {
        memcpy(out_buf, in_buf, bytes);
        rsp.flags |= DSP_RSP_FLAG_BYPASSED;
    } else {
        int clipped = 0;
        if (s->format == DSP_FMT_F32_LE)
            clipped = reverb_process_f32(s->dsp, (const float *)in_buf, (float *)out_buf, req.frames);
        else
            clipped = reverb_process_s32(s->dsp, (const int32_t *)in_buf, (int32_t *)out_buf, req.frames);
        if (clipped) rsp.flags |= DSP_RSP_FLAG_CLIPPED;
    }

    rsp.out_frames = req.frames;
    rsp.status = 0;
    if (dsp_doorbell_send_rsp(s->data_fd, &rsp) == -EPIPE) session_close(s);
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    const char *sock_path = NULL;
    for (int i = 1; i + 1 < argc; i++) {
        if (strcmp(argv[i], "--ctrl-sock") == 0) sock_path = argv[i + 1];
    }
    if (!sock_path) {
        fprintf(stderr, "usage: %s --ctrl-sock <path>\n", argv[0]);
        return 2;
    }

    int ctrl_fd = connect_ctrl_sock(sock_path);
    if (ctrl_fd < 0) {
        perror("musicos-dsp-reverb: connect");
        return 1;
    }

    ReverbApp app;
    memset(&app, 0, sizeof(app));
    app.enabled = 1;
    reverb_params_default(&app.params);
    app.sess.data_fd = -1;
    app.sess.shm.fd = -1;

    DspCtrlConn ctrl;
    dsp_ctrl_init(&ctrl, ctrl_fd);
    char line[DSP_CTRL_MAX_LINE];

    while (!app.quit) {
        struct pollfd pfds[2];
        nfds_t n = 1;
        pfds[0].fd = ctrl_fd;
        pfds[0].events = POLLIN;
        pfds[0].revents = 0;
        if (app.sess.open && app.sess.data_fd >= 0) {
            pfds[1].fd = app.sess.data_fd;
            pfds[1].events = POLLIN;
            pfds[1].revents = 0;
            n = 2;
        }
        int pr = poll(pfds, n, 1000);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (pr == 0) continue;

        /* Prioritize data plane first for minimal jitter. */
        if (n == 2 && (pfds[1].revents & (POLLIN | POLLHUP | POLLERR))) {
            handle_data_block(&app);
        }
        if (pfds[0].revents & (POLLIN | POLLHUP | POLLERR)) {
            int fds[DSP_CTRL_MAX_FDS];
            size_t nf = 0;
            int rlen = dsp_ctrl_recv_line(&ctrl, line, sizeof(line), fds, DSP_CTRL_MAX_FDS, &nf, 200);
            if (rlen == -EPIPE || rlen < 0) {
                for (size_t i = 0; i < nf; i++) if (fds[i] >= 0) close(fds[i]);
                if (rlen == -EPIPE) break;
                continue;
            }
            handle_ctrl_line(&app, ctrl_fd, line, fds, nf);
        }
    }

    session_close(&app.sess);
    dsp_ctrl_close_pending_fds(&ctrl);
    close(ctrl_fd);
    return 0;
}
