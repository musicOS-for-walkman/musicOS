// SPDX-License-Identifier: MIT
/* dsp_bench.c - compare in-process reverb_core vs. external musicos-dsp-reverb
 * SHM + SOCK_SEQPACKET doorbell round-trip latency across sample rates.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "../dsp/reverb/reverb_core.h"

#include <wire/dsp_proto.h>
#include <wire/dsp_shm.h>
#include <wire/json.h>

#include <errno.h>
#include <math.h>
#include <poll.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static int cmp_u64(const void *a, const void *b) {
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}

static void fill_sine(int32_t *pcm, uint32_t frames, uint32_t rate) {
    for (uint32_t i = 0; i < frames; i++) {
        double v = 0.4 * sin(2.0 * 3.14159265358979323846 * 440.0 * (double)i / (double)rate);
        int32_t s = (int32_t)llround(v * 2147483647.0);
        pcm[i * 2u] = s;
        pcm[i * 2u + 1u] = -s;
    }
}

static void report_stats(const char *label, uint32_t rate, uint32_t frames,
                         uint64_t *samples_ns, int n) {
    qsort(samples_ns, (size_t)n, sizeof(uint64_t), cmp_u64);
    double med = (double)samples_ns[n / 2] / 1000.0;
    double p99 = (double)samples_ns[(n * 99) / 100] / 1000.0;
    double mx = (double)samples_ns[n - 1] / 1000.0;
    double block_ms = (double)frames * 1000.0 / (double)rate;
    printf("%-14s %6u Hz (%4u f / %5.2f ms): median=%7.1f us  p99=%7.1f us  max=%7.1f us\n",
           label, rate, frames, block_ms, med, p99, mx);
}

static int bench_ipc(const char *bin, uint32_t rate, uint32_t frames,
                     int bypass, int iters, const char *label) {
    char sock_path[96];
    snprintf(sock_path, sizeof(sock_path), "/tmp/musicos-dsp-bench-%d-%u.sock",
             (int)getpid(), rate);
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

    pid_t pid = -1;
    char *argv[] = { (char *)bin, (char *)"--ctrl-sock", sock_path, NULL };
    if (posix_spawn(&pid, bin, NULL, NULL, argv, NULL) != 0) {
        close(lfd);
        unlink(sock_path);
        return -1;
    }

    struct pollfd pfd = { .fd = lfd, .events = POLLIN };
    if (poll(&pfd, 1, DSP_START_TIMEOUT_MS) <= 0) {
        close(lfd); unlink(sock_path); waitpid(pid, NULL, 0); return -1;
    }
    int cfd = accept(lfd, NULL, NULL);
    close(lfd);
    unlink(sock_path);
    if (cfd < 0) { waitpid(pid, NULL, 0); return -1; }

    DspCtrlConn ctrl;
    dsp_ctrl_init(&ctrl, cfd);
    char rx[8192];

    const char *hello = "{\"id\":1,\"method\":\"dsp.hello\",\"params\":{\"protocol_version\":1}}";
    dsp_ctrl_send_line(cfd, hello, strlen(hello), NULL, 0, 1000);
    dsp_ctrl_recv_line(&ctrl, rx, sizeof(rx), NULL, 0, NULL, 1000);

    DspShmRegion shm;
    int data_sv[2];
    if (dsp_shm_create_unlinked(1u, DSP_FMT_S32_LE, rate, rate, 2u, 2048u, &shm) != 0 ||
        socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, data_sv) != 0) {
        close(cfd); waitpid(pid, NULL, 0); return -1;
    }

    char open_msg[512];
    snprintf(open_msg, sizeof(open_msg),
             "{\"id\":2,\"method\":\"dsp.session_open\",\"params\":{"
             "\"session_id\":1,\"format\":\"s32le\",\"in_rate\":%u,"
             "\"expected_out_rate\":%u,\"channels\":2,\"route\":\"wired\","
             "\"max_block_frames\":2048,\"shm_bytes\":%u,"
             "\"effects\":[{\"id\":\"reverb\",\"enabled\":%s}]}}",
             rate, rate, (unsigned)MUSICOS_DSP_SHM_TOTAL_BYTES,
             bypass ? "false" : "true");
    int fds[2] = { shm.fd, data_sv[1] };
    dsp_ctrl_send_line(cfd, open_msg, strlen(open_msg), fds, 2u, 1000);
    close(data_sv[1]);
    dsp_ctrl_recv_line(&ctrl, rx, sizeof(rx), NULL, 0, NULL, 1000);

    int32_t *in_pcm = (int32_t *)dsp_shm_in_buf(&shm);
    fill_sine(in_pcm, frames, rate);

    uint64_t *times = calloc((size_t)iters, sizeof(uint64_t));
    for (int i = -10; i < iters; i++) {
        DspBlockReq req = { .session_id = 1u, .seq = (uint32_t)(i + 11),
                            .frames = frames,
                            .flags = bypass ? DSP_BLOCK_FLAG_BYPASS : 0u,
                            .param_gen = 0u };
        DspBlockRsp rsp;
        uint64_t t0 = now_ns();
        dsp_doorbell_send_req(data_sv[0], &req);
        dsp_doorbell_recv_rsp(data_sv[0], &rsp, DSP_BLOCK_WATCHDOG_MS);
        uint64_t dt = now_ns() - t0;
        if (i >= 0) times[i] = dt;
    }
    report_stats(label, rate, frames, times, iters);
    free(times);

    const char *shut = "{\"id\":3,\"method\":\"dsp.shutdown\",\"params\":{}}";
    dsp_ctrl_send_line(cfd, shut, strlen(shut), NULL, 0, 1000);
    dsp_ctrl_recv_line(&ctrl, rx, sizeof(rx), NULL, 0, NULL, 1000);

    dsp_shm_unmap(&shm);
    close(data_sv[0]);
    close(cfd);
    waitpid(pid, NULL, 0);
    return 0;
}

int main(int argc, char **argv) {
    const char *bin = (argc > 1) ? argv[1] : "./musicos-dsp-reverb-host";
    const int iters = (argc > 2) ? atoi(argv[2]) : 200;
    static const struct { uint32_t rate; uint32_t frames; } cases[] = {
        {  44100u,  441u },
        {  48000u,  480u },
        {  96000u,  960u },
        { 192000u, 1920u },
    };

    ReverbState *st = calloc(1, sizeof(*st));
    int32_t *in_buf = calloc(2048u * 2u, sizeof(int32_t));
    int32_t *out_buf = calloc(2048u * 2u, sizeof(int32_t));
    uint64_t *times = calloc((size_t)iters, sizeof(uint64_t));

    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        uint32_t rate = cases[c].rate;
        uint32_t frames = cases[c].frames;
        reverb_init(st, rate, NULL);
        fill_sine(in_buf, frames, rate);
        for (int i = -10; i < iters; i++) {
            uint64_t t0 = now_ns();
            reverb_process_s32(st, in_buf, out_buf, frames);
            uint64_t dt = now_ns() - t0;
            if (i >= 0) times[i] = dt;
        }
        report_stats("inproc-reverb", rate, frames, times, iters);
        bench_ipc(bin, rate, frames, 1, iters, "ipc-bypass");
        bench_ipc(bin, rate, frames, 0, iters, "ipc-reverb");
    }

    free(times);
    free(out_buf);
    free(in_buf);
    free(st);
    return 0;
}
