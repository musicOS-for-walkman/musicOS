// SPDX-License-Identifier: MIT
/* dsp_reverb_test.c - E2E MIT protocol tests for musicos-dsp-reverb-host and
 * dsp_mock_provider (reverb tail, reset, freeze, 4x upsampling, 96k bypass,
 * needs_reopen, frozen-spec enforcement).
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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

static int g_pass = 0;

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

typedef struct {
    pid_t pid;
    int ctrl_fd;
    DspCtrlConn ctrl;
} ChildProvider;

static void spawn_provider(ChildProvider *cp, const char *bin, const char *tag) {
    char sock_path[96];
    snprintf(sock_path, sizeof(sock_path), "/tmp/musicos-dsp-test-%d-%s.sock",
             (int)getpid(), tag);
    unlink(sock_path);

    int lfd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    CHECK(lfd >= 0);
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", sock_path);
    CHECK(bind(lfd, (struct sockaddr *)&sa, sizeof(sa)) == 0);
    CHECK(listen(lfd, 1) == 0);

    pid_t pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) {
        close(lfd);
        execl(bin, bin, "--ctrl-sock", sock_path, (char *)NULL);
        _exit(127);
    }

    struct pollfd pfd = { .fd = lfd, .events = POLLIN };
    CHECK(poll(&pfd, 1, DSP_START_TIMEOUT_MS) == 1);
    int cfd = accept(lfd, NULL, NULL);
    close(lfd);
    unlink(sock_path);
    CHECK(cfd >= 0);

    cp->pid = pid;
    cp->ctrl_fd = cfd;
    dsp_ctrl_init(&cp->ctrl, cfd);
}

static void shutdown_provider(ChildProvider *cp) {
    const char *shut = "{\"id\":99,\"method\":\"dsp.shutdown\",\"params\":{}}";
    char rx[1024];
    CHECK(dsp_ctrl_send_line(cp->ctrl_fd, shut, strlen(shut), NULL, 0, 1000) == 0);
    CHECK(dsp_ctrl_recv_line(&cp->ctrl, rx, sizeof(rx), NULL, 0, NULL, 1000) > 0);
    close(cp->ctrl_fd);
    int st = 0;
    CHECK(waitpid(cp->pid, &st, 0) == cp->pid);
    CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0);
}

static void test_reverb_provider_e2e(void) {
    ChildProvider cp;
    spawn_provider(&cp, "./musicos-dsp-reverb-host", "reverb");

    char rx[8192];
    JsonVal arena[512];

    const char *hello = "{\"id\":1,\"method\":\"dsp.hello\",\"params\":{\"protocol_version\":1}}";
    CHECK(dsp_ctrl_send_line(cp.ctrl_fd, hello, strlen(hello), NULL, 0, 1000) == 0);
    int n = dsp_ctrl_recv_line(&cp.ctrl, rx, sizeof(rx), NULL, 0, NULL, 1000);
    CHECK(n > 0);
    JsonVal *j = json_parse(rx, (size_t)n, arena, 512);
    CHECK(j && json_get(j, "ok") && json_get(j, "ok")->bval == 1);
    char pid_str[32] = { 0 };
    CHECK(json_str_to(json_get(j, "provider_id"), pid_str, sizeof(pid_str)));
    CHECK(strcmp(pid_str, "reverb") == 0);

    /* Open 48 kHz S32_LE session. */
    DspShmRegion shm;
    int sv[2];
    CHECK(dsp_shm_create_unlinked(1u, DSP_FMT_S32_LE, 48000u, 48000u, 2u, 2048u, &shm) == 0);
    CHECK(socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, sv) == 0);

    const char *open_msg =
        "{\"id\":2,\"method\":\"dsp.session_open\",\"params\":{"
        "\"session_id\":1,\"format\":\"s32le\",\"in_rate\":48000,"
        "\"expected_out_rate\":48000,\"channels\":2,\"route\":\"wired\","
        "\"max_block_frames\":2048,\"shm_bytes\":65600,"
        "\"effects\":[{\"id\":\"reverb\",\"enabled\":true,\"params\":"
        "{\"preset\":\"hall\",\"wet_pct\":50,\"pre_delay_ms\":0}}]}}";
    int fds[2] = { shm.fd, sv[1] };
    CHECK(dsp_ctrl_send_line(cp.ctrl_fd, open_msg, strlen(open_msg), fds, 2u, 1000) == 0);
    close(sv[1]);
    n = dsp_ctrl_recv_line(&cp.ctrl, rx, sizeof(rx), NULL, 0, NULL, 1000);
    CHECK(n > 0);
    j = json_parse(rx, (size_t)n, arena, 512);
    CHECK(j && json_get(j, "ok") && json_get(j, "ok")->bval == 1);
    CHECK(json_int_or(json_get(j, "out_rate"), 0) == 48000);

    /* Feed an impulse in block 1, then silence in blocks 2..8: must produce non-zero tail. */
    int32_t *in = (int32_t *)dsp_shm_in_buf(&shm);
    const int32_t *out = (const int32_t *)dsp_shm_out_buf(&shm);
    memset(in, 0, 512u * 2u * sizeof(int32_t));
    in[0] = 1000000000;
    in[1] = 1000000000;

    DspBlockReq req = { .session_id = 1u, .seq = 1u, .frames = 512u, .flags = 0u, .param_gen = 1u };
    DspBlockRsp rsp;
    CHECK(dsp_doorbell_send_req(sv[0], &req) == 0);
    CHECK(dsp_doorbell_recv_rsp(sv[0], &rsp, 500) == 0);
    CHECK(dsp_rsp_validate(&req, &rsp, 1u, 2048u) == 0);

    memset(in, 0, 512u * 2u * sizeof(int32_t));
    int64_t tail_energy = 0;
    for (uint32_t b = 2u; b <= 8u; b++) {
        req.seq = b;
        CHECK(dsp_doorbell_send_req(sv[0], &req) == 0);
        CHECK(dsp_doorbell_recv_rsp(sv[0], &rsp, 500) == 0);
        CHECK(dsp_rsp_validate(&req, &rsp, 1u, 2048u) == 0);
        for (size_t i = 0; i < 512u * 2u; i++) tail_energy += llabs((long long)out[i]);
    }
    CHECK(tail_energy > 1000000LL);

    /* RESET flag clears delay lines: silence in -> zero out. */
    req.seq = 9u;
    req.flags = DSP_BLOCK_FLAG_RESET;
    CHECK(dsp_doorbell_send_req(sv[0], &req) == 0);
    CHECK(dsp_doorbell_recv_rsp(sv[0], &rsp, 500) == 0);
    CHECK(dsp_rsp_validate(&req, &rsp, 1u, 2048u) == 0);
    int64_t post_reset_energy = 0;
    for (size_t i = 0; i < 512u * 2u; i++) post_reset_energy += llabs((long long)out[i]);
    CHECK(post_reset_energy == 0);

    /* Close session and shut down cleanly. */
    const char *cl = "{\"id\":3,\"method\":\"dsp.session_close\",\"params\":{\"session_id\":1}}";
    CHECK(dsp_ctrl_send_line(cp.ctrl_fd, cl, strlen(cl), NULL, 0, 1000) == 0);
    CHECK(dsp_ctrl_recv_line(&cp.ctrl, rx, sizeof(rx), NULL, 0, NULL, 1000) > 0);
    dsp_shm_unmap(&shm);
    close(sv[0]);
    shutdown_provider(&cp);
    g_pass++;
}

static void test_mock_upsample_bypass_and_needs_reopen(void) {
    ChildProvider cp;
    spawn_provider(&cp, "./dsp_mock_provider", "mock");

    char rx[8192];
    JsonVal arena[512];

    const char *hello = "{\"id\":1,\"method\":\"dsp.hello\",\"params\":{\"protocol_version\":1}}";
    CHECK(dsp_ctrl_send_line(cp.ctrl_fd, hello, strlen(hello), NULL, 0, 1000) == 0);
    int n = dsp_ctrl_recv_line(&cp.ctrl, rx, sizeof(rx), NULL, 0, NULL, 1000);
    CHECK(n > 0);
    JsonVal *j = json_parse(rx, (size_t)n, arena, 512);
    CHECK(j && json_get(j, "ok")->bval == 1);

    /* 1. Open 44.1 kHz wired -> 4x upsampling (176.4 kHz, fixed 512 -> 2048). */
    DspShmRegion shm;
    int sv[2];
    CHECK(dsp_shm_create_unlinked(10u, DSP_FMT_S32_LE, 44100u, 176400u, 2u, 2048u, &shm) == 0);
    CHECK(socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, sv) == 0);
    const char *open44 =
        "{\"id\":2,\"method\":\"dsp.session_open\",\"params\":{"
        "\"session_id\":10,\"format\":\"s32le\",\"in_rate\":44100,"
        "\"expected_out_rate\":176400,\"channels\":2,\"route\":\"wired\","
        "\"max_block_frames\":2048,\"shm_bytes\":65600}}";
    int fds[2] = { shm.fd, sv[1] };
    CHECK(dsp_ctrl_send_line(cp.ctrl_fd, open44, strlen(open44), fds, 2u, 1000) == 0);
    close(sv[1]);
    n = dsp_ctrl_recv_line(&cp.ctrl, rx, sizeof(rx), NULL, 0, NULL, 1000);
    CHECK(n > 0);
    j = json_parse(rx, (size_t)n, arena, 512);
    CHECK(j && json_get(j, "ok") && json_get(j, "ok")->bval == 1);
    CHECK(json_int_or(json_get(j, "out_rate"), 0) == 176400);
    CHECK(json_int_or(json_get(j, "rate_ratio"), 0) == 4);
    CHECK(json_int_or(json_get(j, "fixed_block_frames"), 0) == 512);

    DspBlockReq req = { .session_id = 10u, .seq = 1u, .frames = 512u, .flags = 0u, .param_gen = 0u };
    DspBlockRsp rsp;
    CHECK(dsp_doorbell_send_req(sv[0], &req) == 0);
    CHECK(dsp_doorbell_recv_rsp(sv[0], &rsp, 500) == 0);
    CHECK(dsp_rsp_validate(&req, &rsp, 4u, 2048u) == 0);
    CHECK(rsp.out_frames == 2048u);

    /* 2. Disable upsampler via set_config: must return needs_reopen=true without mutating live session! */
    const char *cfg =
        "{\"id\":3,\"method\":\"dsp.set_config\",\"params\":{\"param_gen\":2,"
        "\"effects\":[{\"id\":\"upsampler\",\"enabled\":false}]}}";
    CHECK(dsp_ctrl_send_line(cp.ctrl_fd, cfg, strlen(cfg), NULL, 0, 1000) == 0);
    n = dsp_ctrl_recv_line(&cp.ctrl, rx, sizeof(rx), NULL, 0, NULL, 1000);
    CHECK(n > 0);
    j = json_parse(rx, (size_t)n, arena, 512);
    CHECK(j && json_get(j, "ok") && json_get(j, "ok")->bval == 1);
    CHECK(json_get(j, "needs_reopen")->bval == 1);
    CHECK(json_int_or(json_get(j, "next_out_rate"), 0) == 44100);

    /* Frozen contract still holds on the live session until host closes it! */
    req.seq = 2u;
    CHECK(dsp_doorbell_send_req(sv[0], &req) == 0);
    CHECK(dsp_doorbell_recv_rsp(sv[0], &rsp, 500) == 0);
    CHECK(dsp_rsp_validate(&req, &rsp, 4u, 2048u) == 0);
    CHECK(rsp.out_frames == 2048u);

    dsp_shm_unmap(&shm);
    close(sv[0]);

    /* 3. Open 96 kHz wired with upsampler re-enabled: upsampler must be bypassed (unsupported_format), post active! */
    CHECK(dsp_shm_create_unlinked(11u, DSP_FMT_S32_LE, 96000u, 96000u, 2u, 2048u, &shm) == 0);
    CHECK(socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, sv) == 0);
    const char *open96 =
        "{\"id\":4,\"method\":\"dsp.session_open\",\"params\":{"
        "\"session_id\":11,\"format\":\"s32le\",\"in_rate\":96000,"
        "\"expected_out_rate\":96000,\"channels\":2,\"route\":\"wired\","
        "\"max_block_frames\":2048,\"shm_bytes\":65600,"
        "\"effects\":[{\"id\":\"upsampler\",\"enabled\":true},{\"id\":\"post\",\"enabled\":true}]}}";
    fds[0] = shm.fd; fds[1] = sv[1];
    CHECK(dsp_ctrl_send_line(cp.ctrl_fd, open96, strlen(open96), fds, 2u, 1000) == 0);
    close(sv[1]);
    n = dsp_ctrl_recv_line(&cp.ctrl, rx, sizeof(rx), NULL, 0, NULL, 1000);
    CHECK(n > 0);
    j = json_parse(rx, (size_t)n, arena, 512);
    CHECK(j && json_get(j, "ok") && json_get(j, "ok")->bval == 1);
    CHECK(json_int_or(json_get(j, "out_rate"), 0) == 96000);
    CHECK(json_int_or(json_get(j, "rate_ratio"), 0) == 1);
    CHECK(json_int_or(json_get(j, "fixed_block_frames"), 0) == 1024);
    const JsonVal *states = json_get(j, "effect_states");
    CHECK(states && states->type == JSON_ARR && states->child && states->child->next);
    char s1[32] = { 0 }, r1[32] = { 0 }, s2[32] = { 0 };
    CHECK(json_str_to(json_get(states->child, "effective_state"), s1, sizeof(s1)));
    CHECK(json_str_to(json_get(states->child, "bypass_reason"), r1, sizeof(r1)));
    CHECK(json_str_to(json_get(states->child->next, "effective_state"), s2, sizeof(s2)));
    CHECK(strcmp(s1, "bypassed") == 0 && strcmp(r1, "unsupported_format") == 0);
    CHECK(strcmp(s2, "active") == 0);

    dsp_shm_unmap(&shm);
    close(sv[0]);
    shutdown_provider(&cp);
    g_pass++;
}

int main(void) {
    test_reverb_provider_e2e();
    test_mock_upsample_bypass_and_needs_reopen();
    printf("dsp_reverb_test: %d/%d PASS\n", g_pass, g_pass);
    return 0;
}
