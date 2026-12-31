// SPDX-License-Identifier: MIT
/* dsp_mock_provider.c - configurable multi-effect/upsampling/fault-injection DSP
 * provider for RFC-0004 testing (1x/4x upsampling, fixed blocks, per-effect
 * bypass, needs_reopen, hang/crash/bad_frames/slow_start/load_us).
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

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
#include <time.h>
#include <unistd.h>

typedef struct {
    int open;
    uint32_t session_id;
    DspPcmFormat format;
    uint32_t in_rate;
    uint32_t out_rate;
    uint32_t rate_ratio;
    uint32_t channels;
    uint32_t fixed_block_frames;
    uint32_t max_frames;
    char route[16];
    int data_fd;
    DspShmRegion shm;
    int32_t prev_l;
    int32_t prev_r;
} MockSession;

typedef struct {
    int upsampler_enabled;
    int upsampler_linear;
    int post_enabled;
    int gain_pct;
    int fixed_mode;
    int hang_after;
    int crash_after;
    int bad_frames_after;
    int load_us;
    int block_count;
    uint64_t param_gen;
    const char *trace_path;
    MockSession sess;
    int quit;
} MockApp;

static int env_int(const char *name, int dflt) {
    const char *v = getenv(name);
    return (v && v[0]) ? atoi(v) : dflt;
}

static uint64_t mono_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)(ts.tv_nsec / 1000L);
}

static void busy_spin_us(int us) {
    if (us <= 0) return;
    uint64_t end = mono_us() + (uint64_t)us;
    volatile uint32_t sink = 1u;
    while (mono_us() < end) sink = sink * 1664525u + 1013904223u;
    (void)sink;
}

static void trace_block(const MockApp *app, const DspBlockReq *req) {
    if (!app->trace_path || !app->trace_path[0]) return;
    FILE *fp = fopen(app->trace_path, "a");
    if (!fp) return;
    fprintf(fp, "session=%u seq=%u frames=%u flags=%u\n",
            req->session_id, req->seq, req->frames, req->flags);
    fclose(fp);
}

static void session_close(MockSession *s) {
    if (!s) return;
    if (s->data_fd >= 0) close(s->data_fd);
    dsp_shm_unmap(&s->shm);
    memset(s, 0, sizeof(*s));
    s->data_fd = -1;
    s->shm.fd = -1;
}

static int connect_ctrl_sock(const char *path) {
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
    json_str(&w, "error", err);
    json_obj_close(&w);
    const char *s = json_done(&w);
    if (s) dsp_ctrl_send_line(ctrl_fd, s, strlen(s), NULL, 0, DSP_CTRL_TIMEOUT_MS);
}

static uint32_t fixed_frames_for_rate(const MockApp *app, uint32_t in_rate) {
    if (!app->fixed_mode) return 0u;
    if (in_rate <= 48000u) return 512u;
    if (in_rate <= 96000u) return 1024u;
    return 2048u;
}

static int upsampler_can_run(uint32_t in_rate, const char *route, const char **reason_out) {
    if (route && strcmp(route, "wired") != 0 && strcmp(route, "sim") != 0) {
        if (reason_out) *reason_out = "route_unsupported";
        return 0;
    }
    if (in_rate != 44100u && in_rate != 48000u) {
        if (reason_out) *reason_out = "unsupported_format";
        return 0;
    }
    if (reason_out) *reason_out = "";
    return 1;
}

static uint32_t desired_ratio(const MockApp *app, uint32_t in_rate, const char *route) {
    if (app->upsampler_enabled && upsampler_can_run(in_rate, route, NULL)) return 4u;
    return 1u;
}

static void write_effect_states(JsonWriter *w, const MockApp *app,
                                uint32_t in_rate, const char *route) {
    const char *up_reason = "";
    int up_ok = upsampler_can_run(in_rate, route, &up_reason);
    json_arr_open(w, "effect_states");

    json_obj_open(w, NULL);
    json_str(w, "id", "upsampler");
    if (!app->upsampler_enabled) {
        json_str(w, "effective_state", "off");
        json_str(w, "bypass_reason", "");
    } else if (!up_ok) {
        json_str(w, "effective_state", "bypassed");
        json_str(w, "bypass_reason", up_reason);
    } else {
        json_str(w, "effective_state", "active");
        json_str(w, "bypass_reason", "");
    }
    json_obj_close(w);

    json_obj_open(w, NULL);
    json_str(w, "id", "post");
    json_str(w, "effective_state", app->post_enabled ? "active" : "off");
    json_str(w, "bypass_reason", "");
    json_obj_close(w);

    json_arr_close(w);
}

static void apply_effects(MockApp *app, const JsonVal *arr) {
    if (!arr || arr->type != JSON_ARR) return;
    for (const JsonVal *e = arr->child; e; e = e->next) {
        if (e->type != JSON_OBJ) continue;
        char eid[48] = { 0 };
        if (!json_str_to(json_get(e, "id"), eid, sizeof(eid))) continue;
        const JsonVal *en = json_get(e, "enabled");
        const JsonVal *pm = json_get(e, "params");

        if (strcmp(eid, "upsampler") == 0) {
            if (en && en->type == JSON_BOOL) app->upsampler_enabled = en->bval ? 1 : 0;
            else if (en && en->type == JSON_NUM) app->upsampler_enabled = (en->num != 0.0) ? 1 : 0;
            if (pm && pm->type == JSON_OBJ) {
                char mode[16] = { 0 };
                if (json_str_to(json_get(pm, "mode"), mode, sizeof(mode)))
                    app->upsampler_linear = (strcmp(mode, "hold") != 0);
            }
        } else if (strcmp(eid, "post") == 0) {
            if (en && en->type == JSON_BOOL) app->post_enabled = en->bval ? 1 : 0;
            else if (en && en->type == JSON_NUM) app->post_enabled = (en->num != 0.0) ? 1 : 0;
            if (pm && pm->type == JSON_OBJ) {
                const JsonVal *gp = json_get(pm, "gain_pct");
                if (gp && gp->type == JSON_NUM) {
                    int v = (int)llround(gp->num);
                    if (v < 50) v = 50;
                    if (v > 150) v = 150;
                    app->gain_pct = v;
                }
            }
        }
    }
}

static void handle_hello(const MockApp *app, int ctrl_fd, long long id) {
    char buf[8192];
    JsonWriter w;
    json_init(&w, buf, sizeof(buf));
    json_obj_open(&w, NULL);
    json_int(&w, "id", id); json_bool(&w, "ok", 1);
    json_int(&w, "protocol_version", DSP_PROTO_VERSION);
    json_str(&w, "provider_id", "mock"); json_str(&w, "name", "Mock Multi-Effect DSP");
    json_str(&w, "version", "1.0.0"); json_str(&w, "vendor", "musicOS-test");

    static const int all_rates[] = { 44100, 48000, 88200, 96000, 176400, 192000 };
    json_obj_open(&w, "capabilities");
    json_arr_open(&w, "formats"); json_str(&w, NULL, "s32le"); json_str(&w, NULL, "f32le"); json_arr_close(&w);
    json_arr_open(&w, "sample_rates");
    for (size_t i = 0; i < 6; i++) json_int(&w, NULL, all_rates[i]);
    json_arr_close(&w);
    json_arr_open(&w, "channels"); json_int(&w, NULL, 2); json_arr_close(&w);
    json_str(&w, "block_mode", app->fixed_mode ? "fixed" : "flexible");
    json_int(&w, "min_block_frames", app->fixed_mode ? 512 : 64);
    json_int(&w, "max_block_frames", 2048); json_int(&w, "preferred_block_frames", 512);
    json_obj_open(&w, "block_frames_by_rate");
    if (app->fixed_mode) {
        json_int(&w, "44100", 512); json_int(&w, "48000", 512);
        json_int(&w, "88200", 1024); json_int(&w, "96000", 1024);
        json_int(&w, "176400", 2048); json_int(&w, "192000", 2048);
    }
    json_obj_close(&w);
    json_bool(&w, "supports_drain", 0); json_bool(&w, "realtime_safe_params", 1);
    json_obj_close(&w);

    json_arr_open(&w, "effects");
    json_obj_open(&w, NULL);
    json_str(&w, "id", "upsampler"); json_str(&w, "title", "4x Upsampler");
    json_bool(&w, "default_enabled", 1);
    json_arr_open(&w, "supported_sample_rates"); json_int(&w, NULL, 44100); json_int(&w, NULL, 48000); json_arr_close(&w);
    json_arr_open(&w, "supported_routes"); json_str(&w, NULL, "wired"); json_str(&w, NULL, "sim"); json_arr_close(&w);
    json_bool(&w, "changes_output_rate", 1);
    json_obj_open(&w, "rate_ratios"); json_int(&w, "44100", 4); json_int(&w, "48000", 4); json_obj_close(&w);
    json_num(&w, "headroom_db", -1.5); json_bool(&w, "host_apply_headroom", 0);
    json_arr_open(&w, "params");
    json_obj_open(&w, NULL);
    json_str(&w, "key", "mode"); json_str(&w, "title", "Filter");
    json_str(&w, "type", "enum"); json_str(&w, "default", "linear");
    json_arr_open(&w, "values"); json_str(&w, NULL, "linear"); json_str(&w, NULL, "hold"); json_arr_close(&w);
    json_arr_open(&w, "labels"); json_str(&w, NULL, "Linear"); json_str(&w, NULL, "Hold"); json_arr_close(&w);
    json_obj_close(&w); json_arr_close(&w); json_obj_close(&w);

    json_obj_open(&w, NULL);
    json_str(&w, "id", "post"); json_str(&w, "title", "Post Gain");
    json_bool(&w, "default_enabled", 1);
    json_arr_open(&w, "supported_sample_rates");
    for (size_t i = 0; i < 6; i++) json_int(&w, NULL, all_rates[i]);
    json_arr_close(&w);
    json_arr_open(&w, "supported_routes");
    json_str(&w, NULL, "wired"); json_str(&w, NULL, "bt");
    json_str(&w, NULL, "airplay"); json_str(&w, NULL, "sim");
    json_arr_close(&w);
    json_bool(&w, "changes_output_rate", 0);
    json_obj_open(&w, "rate_ratios"); json_obj_close(&w);
    json_num(&w, "headroom_db", 0.0); json_bool(&w, "host_apply_headroom", 0);
    json_arr_open(&w, "params");
    json_obj_open(&w, NULL);
    json_str(&w, "key", "gain_pct"); json_str(&w, "title", "Gain");
    json_str(&w, "unit", "%"); json_str(&w, "type", "int");
    json_int(&w, "default", 100); json_int(&w, "min", 50); json_int(&w, "max", 150); json_int(&w, "step", 5);
    json_obj_close(&w); json_arr_close(&w); json_obj_close(&w);

    json_arr_close(&w);
    json_obj_close(&w);
    const char *s = json_done(&w);
    if (s) dsp_ctrl_send_line(ctrl_fd, s, strlen(s), NULL, 0, DSP_CTRL_TIMEOUT_MS);
}

static void handle_session_open(MockApp *app, int ctrl_fd, long long id,
                                const JsonVal *params, int *fds, size_t nfds) {
    if (!params || nfds < 2u) {
        for (size_t i = 0; i < nfds; i++) if (fds[i] >= 0) close(fds[i]);
        send_err(ctrl_fd, id, "missing fds");
        return;
    }
    int shm_fd = fds[0], data_fd = fds[1];
    for (size_t i = 2u; i < nfds; i++) if (fds[i] >= 0) close(fds[i]);

    apply_effects(app, json_get(params, "effects"));

    uint32_t sid = (uint32_t)json_int_or(json_get(params, "session_id"), 0);
    uint32_t in_rate = (uint32_t)json_int_or(json_get(params, "in_rate"), 0);
    uint32_t channels = (uint32_t)json_int_or(json_get(params, "channels"), 0);
    uint32_t max_frames = (uint32_t)json_int_or(json_get(params, "max_block_frames"), 2048);
    size_t shm_bytes = (size_t)json_int_or(json_get(params, "shm_bytes"), MUSICOS_DSP_SHM_TOTAL_BYTES);
    char fmt_s[16] = { 0 }, route[16] = "wired";
    json_str_to(json_get(params, "format"), fmt_s, sizeof(fmt_s));
    json_str_to(json_get(params, "route"), route, sizeof(route));
    DspPcmFormat fmt = dsp_format_parse(fmt_s);

    uint32_t ratio = desired_ratio(app, in_rate, route);
    uint32_t out_rate = in_rate * ratio;
    uint32_t fixed_frames = fixed_frames_for_rate(app, in_rate);

    if (sid == 0u || dsp_spec_validate(in_rate, out_rate, channels, fmt, fixed_frames, max_frames) != 0) {
        close(shm_fd);
        close(data_fd);
        send_err(ctrl_fd, id, "invalid spec");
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

    app->sess.open = 1;
    app->sess.session_id = sid;
    app->sess.format = fmt;
    app->sess.in_rate = in_rate;
    app->sess.out_rate = out_rate;
    app->sess.rate_ratio = ratio;
    app->sess.channels = channels;
    app->sess.fixed_block_frames = fixed_frames;
    app->sess.max_frames = max_frames;
    snprintf(app->sess.route, sizeof(app->sess.route), "%s", route);
    app->sess.data_fd = data_fd;
    app->sess.shm = shm;

    char buf[1024];
    JsonWriter w;
    json_init(&w, buf, sizeof(buf));
    json_obj_open(&w, NULL);
    json_int(&w, "id", id);
    json_bool(&w, "ok", 1);
    json_int(&w, "out_rate", (long long)out_rate);
    json_int(&w, "rate_ratio", (long long)ratio);
    json_str(&w, "out_format", dsp_format_name(fmt));
    json_int(&w, "out_channels", (long long)channels);
    json_int(&w, "fixed_block_frames", (long long)fixed_frames);
    json_int(&w, "latency_frames", 0);
    json_num(&w, "headroom_db", ratio > 1u ? -1.5 : 0.0);
    write_effect_states(&w, app, in_rate, route);
    json_obj_close(&w);
    const char *s = json_done(&w);
    if (s) dsp_ctrl_send_line(ctrl_fd, s, strlen(s), NULL, 0, DSP_CTRL_TIMEOUT_MS);
}

static void handle_set_config(MockApp *app, int ctrl_fd, long long id,
                              const JsonVal *params) {
    if (params) {
        app->param_gen = (uint64_t)json_int_or(json_get(params, "param_gen"), (long long)app->param_gen);
        apply_effects(app, json_get(params, "effects"));
    }
    int needs_reopen = 0;
    uint32_t next_out_rate = app->sess.open ? app->sess.out_rate : 0u;
    uint32_t next_fixed = app->sess.open ? app->sess.fixed_block_frames : 0u;
    if (app->sess.open) {
        uint32_t nr = desired_ratio(app, app->sess.in_rate, app->sess.route);
        next_out_rate = app->sess.in_rate * nr;
        if (next_out_rate != app->sess.out_rate) needs_reopen = 1;
    }

    char buf[1024];
    JsonWriter w;
    json_init(&w, buf, sizeof(buf));
    json_obj_open(&w, NULL);
    json_int(&w, "id", id);
    json_bool(&w, "ok", 1);
    json_int(&w, "param_gen", (long long)app->param_gen);
    json_bool(&w, "needs_reopen", needs_reopen);
    if (needs_reopen) {
        json_int(&w, "next_out_rate", (long long)next_out_rate);
        json_int(&w, "next_fixed_block_frames", (long long)next_fixed);
    }
    json_int(&w, "latency_frames", 0);
    json_num(&w, "headroom_db", (app->sess.open && app->sess.rate_ratio > 1u) ? -1.5 : 0.0);
    write_effect_states(&w, app, app->sess.open ? app->sess.in_rate : 44100u,
                        app->sess.open ? app->sess.route : "wired");
    json_obj_close(&w);
    const char *s = json_done(&w);
    if (s) dsp_ctrl_send_line(ctrl_fd, s, strlen(s), NULL, 0, DSP_CTRL_TIMEOUT_MS);
}

static inline int32_t scale_s32(int32_t v, double g) {
    double d = (double)v * g;
    if (d >= 2147483647.0) return INT32_MAX;
    if (d <= -2147483648.0) return INT32_MIN;
    return (int32_t)llround(d);
}

static void handle_data_block(MockApp *app) {
    MockSession *s = &app->sess;
    DspBlockReq req;
    int rc = dsp_doorbell_recv_req(s->data_fd, &req, 0);
    if (rc == -EPIPE) { session_close(s); return; }
    if (rc != 0) return;

    trace_block(app, &req);
    app->block_count++;
    if (app->crash_after > 0 && app->block_count >= app->crash_after) _exit(99);
    if (app->hang_after > 0 && app->block_count >= app->hang_after) usleep(250000);
    if (app->load_us > 0) busy_spin_us(app->load_us);

    DspBlockRsp rsp;
    memset(&rsp, 0, sizeof(rsp));
    rsp.session_id = s->session_id;
    rsp.seq = req.seq;
    rsp.latency_frames = 0u;

    if (req.session_id != s->session_id || req.frames == 0u ||
        (s->fixed_block_frames > 0u && req.frames != s->fixed_block_frames) ||
        (uint64_t)req.frames * (uint64_t)s->rate_ratio > s->max_frames) {
        rsp.status = -EINVAL;
        dsp_doorbell_send_rsp(s->data_fd, &rsp);
        return;
    }

    if (req.flags & DSP_BLOCK_FLAG_RESET) { s->prev_l = 0; s->prev_r = 0; }

    /* Frozen contract guarantees out_frames == req.frames * s->rate_ratio. */
    uint32_t ratio = s->rate_ratio;
    double post_g = (app->post_enabled && !(req.flags & DSP_BLOCK_FLAG_BYPASS))
                    ? ((double)app->gain_pct / 100.0) : 1.0;

    if (s->format == DSP_FMT_S32_LE) {
        const int32_t *in = (const int32_t *)dsp_shm_in_buf(&s->shm);
        int32_t *out = (int32_t *)dsp_shm_out_buf(&s->shm);
        for (uint32_t i = 0; i < req.frames; i++) {
            int32_t cur_l = in[i * 2u];
            int32_t cur_r = in[i * 2u + 1u];
            for (uint32_t k = 0; k < ratio; k++) {
                int32_t sl, sr;
                if (ratio == 1u || !app->upsampler_linear) {
                    sl = cur_l;
                    sr = cur_r;
                } else {
                    double t = (double)(k + 1u) / (double)ratio;
                    sl = (int32_t)llround((double)s->prev_l * (1.0 - t) + (double)cur_l * t);
                    sr = (int32_t)llround((double)s->prev_r * (1.0 - t) + (double)cur_r * t);
                }
                size_t idx = ((size_t)i * ratio + k) * 2u;
                out[idx] = scale_s32(sl, post_g);
                out[idx + 1u] = scale_s32(sr, post_g);
            }
            s->prev_l = cur_l;
            s->prev_r = cur_r;
        }
    } else if (s->format == DSP_FMT_F32_LE) {
        const float *in = (const float *)dsp_shm_in_buf(&s->shm);
        float *out = (float *)dsp_shm_out_buf(&s->shm);
        for (uint32_t i = 0; i < req.frames; i++) {
            float l = in[i * 2u] * (float)post_g;
            float r = in[i * 2u + 1u] * (float)post_g;
            for (uint32_t k = 0; k < ratio; k++) {
                size_t idx = ((size_t)i * ratio + k) * 2u;
                out[idx] = l;
                out[idx + 1u] = r;
            }
        }
    }

    rsp.out_frames = req.frames * ratio;
    if (app->bad_frames_after > 0 && app->block_count >= app->bad_frames_after && rsp.out_frames > 0u)
        rsp.out_frames -= 1u;
    rsp.status = 0;
    if (dsp_doorbell_send_rsp(s->data_fd, &rsp) == -EPIPE) session_close(s);
}

static void send_simple_ok(int ctrl_fd, long long id) {
    char ok[96];
    snprintf(ok, sizeof(ok), "{\"id\":%lld,\"ok\":true}", id);
    dsp_ctrl_send_line(ctrl_fd, ok, strlen(ok), NULL, 0, DSP_CTRL_TIMEOUT_MS);
}

static void handle_ctrl(MockApp *app, int ctrl_fd, const char *line, int *fds, size_t nfds) {
    JsonVal arena[512];
    JsonVal *root = json_parse(line, strlen(line), arena, 512);
    if (!root || root->type != JSON_OBJ) {
        for (size_t i = 0; i < nfds; i++) if (fds[i] >= 0) close(fds[i]);
        send_err(ctrl_fd, 0, "invalid json");
        return;
    }
    long long id = json_int_or(json_get(root, "id"), 0);
    char method[64] = { 0 };
    json_str_to(json_get(root, "method"), method, sizeof(method));
    const JsonVal *params = json_get(root, "params");

    if (strcmp(method, "dsp.session_open") == 0) {
        handle_session_open(app, ctrl_fd, id, params, fds, nfds);
        return;
    }
    for (size_t i = 0; i < nfds; i++) if (fds[i] >= 0) close(fds[i]);

    if (strcmp(method, "dsp.hello") == 0) handle_hello(app, ctrl_fd, id);
    else if (strcmp(method, "dsp.set_config") == 0) handle_set_config(app, ctrl_fd, id, params);
    else if (strcmp(method, "dsp.session_reset") == 0) {
        app->sess.prev_l = 0; app->sess.prev_r = 0;
        send_simple_ok(ctrl_fd, id);
    } else if (strcmp(method, "dsp.session_close") == 0) {
        session_close(&app->sess);
        send_simple_ok(ctrl_fd, id);
    } else if (strcmp(method, "dsp.ping") == 0) {
        send_simple_ok(ctrl_fd, id);
    } else if (strcmp(method, "dsp.shutdown") == 0) {
        session_close(&app->sess);
        send_simple_ok(ctrl_fd, id);
        app->quit = 1;
    } else {
        send_err(ctrl_fd, id, "unknown method");
    }
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    const char *sock_path = NULL;
    for (int i = 1; i + 1 < argc; i++) {
        if (strcmp(argv[i], "--ctrl-sock") == 0) sock_path = argv[i + 1];
    }
    if (!sock_path) return 2;

    int slow_ms = env_int("DSP_MOCK_SLOW_START_MS", 0);
    if (slow_ms > 0) usleep((useconds_t)slow_ms * 1000u);

    int ctrl_fd = connect_ctrl_sock(sock_path);
    if (ctrl_fd < 0) return 1;

    MockApp app;
    memset(&app, 0, sizeof(app));
    app.upsampler_enabled = 1;
    app.upsampler_linear = 1;
    app.post_enabled = 1;
    app.gain_pct = 100;
    app.fixed_mode = env_int("DSP_MOCK_FIXED_MODE", 1);
    app.hang_after = env_int("DSP_MOCK_HANG_AFTER", 0);
    app.crash_after = env_int("DSP_MOCK_CRASH_AFTER", 0);
    app.bad_frames_after = env_int("DSP_MOCK_BAD_FRAMES_AFTER", 0);
    app.load_us = env_int("DSP_MOCK_LOAD_US", 0);
    app.trace_path = getenv("DSP_MOCK_TRACE_FILE");
    app.sess.data_fd = -1;
    app.sess.shm.fd = -1;

    DspCtrlConn ctrl;
    dsp_ctrl_init(&ctrl, ctrl_fd);
    char line[DSP_CTRL_MAX_LINE];

    while (!app.quit) {
        struct pollfd pfds[2];
        nfds_t n = 1;
        pfds[0].fd = ctrl_fd; pfds[0].events = POLLIN; pfds[0].revents = 0;
        if (app.sess.open && app.sess.data_fd >= 0) {
            pfds[1].fd = app.sess.data_fd; pfds[1].events = POLLIN; pfds[1].revents = 0;
            n = 2;
        }
        int pr = poll(pfds, n, 1000);
        if (pr <= 0) { if (pr < 0 && errno != EINTR) break; continue; }
        if (n == 2 && (pfds[1].revents & (POLLIN | POLLHUP | POLLERR))) handle_data_block(&app);
        if (pfds[0].revents & (POLLIN | POLLHUP | POLLERR)) {
            int fds[DSP_CTRL_MAX_FDS]; size_t nf = 0;
            int rlen = dsp_ctrl_recv_line(&ctrl, line, sizeof(line), fds, DSP_CTRL_MAX_FDS, &nf, 200);
            if (rlen == -EPIPE || rlen < 0) {
                for (size_t i = 0; i < nf; i++) if (fds[i] >= 0) close(fds[i]);
                if (rlen == -EPIPE) break;
                continue;
            }
            handle_ctrl(&app, ctrl_fd, line, fds, nf);
        }
    }
    session_close(&app.sess);
    dsp_ctrl_close_pending_fds(&ctrl);
    close(ctrl_fd);
    return 0;
}
