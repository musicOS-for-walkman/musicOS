/* daemon/dsp/dsp_ipc.c - child spawn, SO_PEERCRED & control-plane NDJSON RPC (RFC-0004).
 *
 * Called exclusively on the supervisor thread (never on writer_thread or main loop).
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "daemon/dsp/dsp_internal.h"
#include "shared/fsutil.h"
#include "shared/log.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#if defined(MUSICOS_WASM)

void dsp_ipc_init(DspChildProc *ch) {
    if (!ch) return;
    memset(ch, 0, sizeof(*ch));
    ch->pid = -1;
    ch->ctrl_fd = -1;
}
void dsp_ipc_stop_child(DspChildProc *ch, int graceful) { (void)ch; (void)graceful; }
int dsp_ipc_spawn_and_hello(DspChildProc *ch, const DspProviderInfo *prov,
                            int (*is_cancelled)(void *ctx), void *ctx,
                            DspProviderInfo *parsed_out) {
    (void)ch; (void)prov; (void)is_cancelled; (void)ctx; (void)parsed_out;
    return -1;
}
DspDataSession *dsp_ipc_open_session(DspChildProc *ch, const DspProviderInfo *snap,
                                     int ir, int or_, int rr, int c, const char *rt,
                                     uint64_t pg, DspProviderInfo *st, float *hr) {
    (void)ch; (void)snap; (void)ir; (void)or_; (void)rr; (void)c;
    (void)rt; (void)pg; (void)st; (void)hr;
    return NULL;
}
int dsp_ipc_close_session(DspChildProc *ch, uint32_t sid) { (void)ch; (void)sid; return 0; }
int dsp_ipc_set_config(DspChildProc *ch, const DspProviderInfo *snap, uint64_t pg,
                       DspProviderInfo *st, int *nr) {
    (void)ch; (void)snap; (void)pg; (void)st;
    if (nr) *nr = 0;
    return -1;
}

#else

#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>

void dsp_ipc_init(DspChildProc *ch) {
    if (!ch) return;
    memset(ch, 0, sizeof(*ch));
    ch->pid = -1;
    ch->ctrl_fd = -1;
    ch->next_rpc_id = 1;
    ch->next_session_id = 1u;
}

static int ctrl_rpc(DspChildProc *ch, const char *json_req, const int *fds, size_t nfds,
                    char *rx_buf, size_t rx_cap, int timeout_ms) {
    if (!ch || ch->ctrl_fd < 0) return -EPIPE;
    int rc = dsp_ctrl_send_line(ch->ctrl_fd, json_req, strlen(json_req), fds, nfds, timeout_ms);
    if (rc != 0) return rc;
    int n = dsp_ctrl_recv_line(&ch->ctrl, rx_buf, rx_cap, NULL, 0, NULL, timeout_ms);
    return (n > 0) ? n : (n == 0 ? -EPROTO : n);
}

void dsp_ipc_stop_child(DspChildProc *ch, int graceful) {
    if (!ch) return;
    if (graceful && ch->ctrl_fd >= 0) {
        char req[128], rx[256];
        snprintf(req, sizeof(req), "{\"id\":%lld,\"method\":\"dsp.shutdown\",\"params\":{}}",
                 ch->next_rpc_id++);
        (void)ctrl_rpc(ch, req, NULL, 0, rx, sizeof(rx), 250);
    }
    if (ch->ctrl_fd >= 0) {
        dsp_ctrl_close_pending_fds(&ch->ctrl);
        close(ch->ctrl_fd);
        ch->ctrl_fd = -1;
    }
    if (ch->pid > 0) {
        int st = 0;
        pid_t r = 0;
        if (graceful) {
            for (int i = 0; i < 20; i++) {
                r = waitpid(ch->pid, &st, WNOHANG);
                if (r == ch->pid || r < 0) break;
                usleep(10000);
            }
        }
        if (r != ch->pid) {
            kill(ch->pid, SIGKILL);
            while (waitpid(ch->pid, &st, 0) < 0 && errno == EINTR) {}
        }
        ch->pid = -1;
    }
    ch->open_session_id = 0u;
}

int dsp_ipc_spawn_and_hello(DspChildProc *ch, const DspProviderInfo *prov,
                            int (*is_cancelled)(void *ctx), void *ctx,
                            DspProviderInfo *parsed_out) {
    char sock_dir[64];
    if (geteuid() == 0) {
        snprintf(sock_dir, sizeof(sock_dir), "/run/musicos/dsp");
        (void)fsutil_mkdir_p(sock_dir);
        (void)chown(sock_dir, DSP_UID_GID, DSP_UID_GID);
        (void)chmod(sock_dir, 0750);
    } else {
        snprintf(sock_dir, sizeof(sock_dir), "/tmp");
    }

    static unsigned s_sock_seq = 0u;
    char sock_path[96];
    snprintf(sock_path, sizeof(sock_path), "%s/musicos-dsp-%d-%u.sock",
             sock_dir, (int)getpid(), ++s_sock_seq);
    unlink(sock_path);

    int lfd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (lfd < 0) return -1;
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", sock_path);
    if (bind(lfd, (struct sockaddr *)&sa, sizeof(sa)) != 0 || listen(lfd, 1) != 0) {
        close(lfd);
        unlink(sock_path);
        return -1;
    }
    (void)chmod(sock_path, 0600);
    if (geteuid() == 0) (void)chown(sock_path, DSP_UID_GID, DSP_UID_GID);

    char *argv[] = { (char *)prov->exec_path, (char *)"--ctrl-sock", sock_path, NULL };
    ProcSpawnOpts opts;
    memset(&opts, 0, sizeof(opts));
    opts.uid = (geteuid() == 0) ? (uid_t)DSP_UID_GID : (uid_t)-1;
    opts.gid = (geteuid() == 0) ? (gid_t)DSP_UID_GID : (gid_t)-1;
    opts.has_nice = 1;
    opts.nice_val = -10;
    opts.rlimit_nofile = 64u;

#ifdef MUSICOS_DEVICE
    char ld_buf[600];
    char *dev_env[3] = { (char *)"PATH=/usr/bin:/bin", NULL, NULL };
    if (prov->lib_dir[0]) {
        snprintf(ld_buf, sizeof(ld_buf), "LD_LIBRARY_PATH=%s:/usr/lib", prov->lib_dir);
        dev_env[1] = ld_buf;
    }
    opts.envp = dev_env;
#endif

    pid_t pid = proc_spawn_opts(prov->exec_path, argv, PROC_SPAWN_QUIET, &opts);
    if (pid < 0) {
        close(lfd);
        unlink(sock_path);
        return -1;
    }

    int cfd = -1;
    uint64_t deadline = dsp_monotonic_ms() + DSP_START_TIMEOUT_MS;
    while (dsp_monotonic_ms() < deadline) {
        if (is_cancelled && is_cancelled(ctx)) break;
        struct pollfd pfd = { .fd = lfd, .events = POLLIN };
        int rc = poll(&pfd, 1, 50);
        if (rc > 0 && (pfd.revents & POLLIN)) {
            cfd = accept4(lfd, NULL, NULL, SOCK_CLOEXEC);
            break;
        }
        int st = 0;
        if (waitpid(pid, &st, WNOHANG) == pid) { pid = -1; break; }
    }
    close(lfd);
    unlink(sock_path);

    if (cfd < 0) {
        if (pid > 0) {
            kill(pid, SIGKILL);
            while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
        }
        return -1;
    }

    struct ucred cred;
    socklen_t clen = sizeof(cred);
    if (getsockopt(cfd, SOL_SOCKET, SO_PEERCRED, &cred, &clen) != 0 || cred.pid != pid) {
        close(cfd);
        kill(pid, SIGKILL);
        while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
        return -1;
    }

    ch->pid = pid;
    ch->ctrl_fd = cfd;
    dsp_ctrl_init(&ch->ctrl, cfd);

    char req[128];
    char *rx = malloc(DSP_CTRL_MAX_LINE);
    if (!rx) { dsp_ipc_stop_child(ch, 0); return -1; }
    snprintf(req, sizeof(req),
             "{\"id\":%lld,\"method\":\"dsp.hello\",\"params\":{\"protocol_version\":%d}}",
             ch->next_rpc_id++, DSP_PROTO_VERSION);
    int n = ctrl_rpc(ch, req, NULL, 0, rx, DSP_CTRL_MAX_LINE, DSP_CTRL_TIMEOUT_MS);
    if (n <= 0) {
        free(rx);
        dsp_ipc_stop_child(ch, 0);
        return -1;
    }

    JsonVal *arena = calloc(1024, sizeof(JsonVal));
    JsonVal *root = arena ? json_parse(rx, (size_t)n, arena, 1024) : NULL;
    *parsed_out = *prov;
    int rc = (root && dsp_registry_parse_hello(parsed_out, root) == 0) ? 0 : -1;
    free(arena);
    free(rx);
    if (rc != 0) dsp_ipc_stop_child(ch, 0);
    return rc;
}

DspDataSession *dsp_ipc_open_session(DspChildProc *ch, const DspProviderInfo *snap,
                                     int in_rate, int out_rate, int ratio, int channels,
                                     const char *route, uint64_t param_gen,
                                     DspProviderInfo *states_target, float *headroom_out) {
    if (!ch || ch->ctrl_fd < 0 || !snap) return NULL;
    DspPcmFormat fmt = (snap->format_mask & (1u << DSP_FMT_S32_LE)) ? DSP_FMT_S32_LE : DSP_FMT_F32_LE;
    uint32_t max_frames = snap->max_block_frames ? snap->max_block_frames : 2048u;
    if (max_frames > MUSICOS_DSP_MAX_FRAMES) max_frames = MUSICOS_DSP_MAX_FRAMES;

    uint32_t sid = ++ch->next_session_id;
    DspDataSession *sess = calloc(1, sizeof(*sess));
    if (!sess) return NULL;
    sess->data_fd = -1;
    sess->shm.fd = -1;

    int sv[2] = { -1, -1 };
    if (dsp_shm_create_unlinked(sid, (uint32_t)fmt, (uint32_t)in_rate, (uint32_t)out_rate,
                                (uint32_t)channels, max_frames, &sess->shm) != 0 ||
        socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, sv) != 0) {
        dsp_host_destroy_session(sess);
        return NULL;
    }

    char req[4096];
    JsonWriter w;
    json_init(&w, req, sizeof(req));
    json_obj_open(&w, NULL);
    json_int(&w, "id", ch->next_rpc_id++);
    json_str(&w, "method", "dsp.session_open");
    json_obj_open(&w, "params");
    json_int(&w, "session_id", (long long)sid);
    json_str(&w, "format", dsp_format_name(fmt));
    json_int(&w, "in_rate", in_rate);
    json_int(&w, "expected_out_rate", out_rate);
    json_int(&w, "channels", channels);
    json_str(&w, "route", route ? route : "wired");
    json_int(&w, "max_block_frames", (long long)max_frames);
    json_int(&w, "shm_bytes", (long long)MUSICOS_DSP_SHM_TOTAL_BYTES);
    dsp_config_write_effects_json(&w, snap);
    json_obj_close(&w);
    json_obj_close(&w);
    const char *doc = json_done(&w);

    char rx[4096];
    int send_fds[2] = { sess->shm.fd, sv[1] };
    int n = doc ? ctrl_rpc(ch, doc, send_fds, 2u, rx, sizeof(rx), DSP_CTRL_TIMEOUT_MS) : -EINVAL;
    close(sv[1]);
    if (n <= 0) {
        close(sv[0]);
        dsp_host_destroy_session(sess);
        return NULL;
    }

    JsonVal arena[256];
    JsonVal *root = json_parse(rx, (size_t)n, arena, 256);
    const JsonVal *ok = root ? json_get(root, "ok") : NULL;
    if (!root || !ok || ok->type != JSON_BOOL || !ok->bval) {
        close(sv[0]);
        dsp_host_destroy_session(sess);
        return NULL;
    }

    uint32_t rsp_out_rate = (uint32_t)json_int_or(json_get(root, "out_rate"), 0);
    uint32_t rsp_ratio = (uint32_t)json_int_or(json_get(root, "rate_ratio"), 0);
    uint32_t rsp_channels = (uint32_t)json_int_or(json_get(root, "out_channels"), 0);
    uint32_t rsp_fixed = (uint32_t)json_int_or(json_get(root, "fixed_block_frames"), 0);
    uint32_t rsp_lat = (uint32_t)json_int_or(json_get(root, "latency_frames"), 0);
    float headroom_db = (float)json_num_or(json_get(root, "headroom_db"), 0.0);
    char out_fmt_s[16] = { 0 };
    json_str_to(json_get(root, "out_format"), out_fmt_s, sizeof(out_fmt_s));

    if (rsp_out_rate != (uint32_t)out_rate || rsp_ratio != (uint32_t)ratio ||
        rsp_channels != (uint32_t)channels || dsp_format_parse(out_fmt_s) != fmt ||
        dsp_spec_validate((uint32_t)in_rate, rsp_out_rate, rsp_channels, fmt,
                          rsp_fixed, max_frames) != 0) {
        LOG_I("dsp", "session_open rejected: out_rate=%u expected=%d\n", rsp_out_rate, out_rate);
        close(sv[0]);
        dsp_host_destroy_session(sess);
        return NULL;
    }

    sess->session_id = sid;
    sess->format = fmt;
    sess->in_rate = (uint32_t)in_rate;
    sess->out_rate = rsp_out_rate;
    sess->rate_ratio = rsp_ratio;
    sess->channels = rsp_channels;
    sess->fixed_block_frames = rsp_fixed;
    sess->max_frames = max_frames;
    sess->supports_drain = snap->supports_drain;
    sess->headroom_linear = (headroom_db < -0.01f) ? powf(10.0f, headroom_db / 20.0f) : 1.0f;
    for (int i = 0; i < snap->effect_count; i++) {
        if (snap->effects[i].enabled && snap->effects[i].host_apply_headroom)
            sess->host_apply_headroom = 1;
    }
    sess->data_fd = sv[0];
    sess->param_gen = param_gen;
    sess->latency_frames = rsp_lat;

    ch->open_session_id = sid;
    if (states_target) dsp_registry_apply_effect_states(states_target, json_get(root, "effect_states"));
    if (headroom_out) *headroom_out = headroom_db;
    return sess;
}

int dsp_ipc_close_session(DspChildProc *ch, uint32_t session_id) {
    if (!ch || ch->ctrl_fd < 0 || session_id == 0u) return 0;
    char req[128], rx[256];
    snprintf(req, sizeof(req),
             "{\"id\":%lld,\"method\":\"dsp.session_close\",\"params\":{\"session_id\":%u}}",
             ch->next_rpc_id++, session_id);
    ch->open_session_id = 0u;
    return ctrl_rpc(ch, req, NULL, 0, rx, sizeof(rx), 250) > 0 ? 0 : -1;
}

int dsp_ipc_set_config(DspChildProc *ch, const DspProviderInfo *snap, uint64_t param_gen,
                       DspProviderInfo *states_target, int *needs_reopen_out) {
    if (needs_reopen_out) *needs_reopen_out = 0;
    if (!ch || ch->ctrl_fd < 0 || !snap) return -1;

    char req[4096], rx[4096];
    JsonWriter w;
    json_init(&w, req, sizeof(req));
    json_obj_open(&w, NULL);
    json_int(&w, "id", ch->next_rpc_id++);
    json_str(&w, "method", "dsp.set_config");
    json_obj_open(&w, "params");
    json_int(&w, "param_gen", (long long)param_gen);
    dsp_config_write_effects_json(&w, snap);
    json_obj_close(&w);
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (!doc) return -1;

    int n = ctrl_rpc(ch, doc, NULL, 0, rx, sizeof(rx), DSP_CTRL_TIMEOUT_MS);
    if (n <= 0) return -1;
    JsonVal arena[256];
    JsonVal *root = json_parse(rx, (size_t)n, arena, 256);
    if (!root) return -1;
    const JsonVal *nr = json_get(root, "needs_reopen");
    if (needs_reopen_out) *needs_reopen_out = (nr && nr->type == JSON_BOOL && nr->bval) ? 1 : 0;
    if (states_target) dsp_registry_apply_effect_states(states_target, json_get(root, "effect_states"));
    return 0;
}

#endif /* !MUSICOS_WASM */
