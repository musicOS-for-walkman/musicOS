// SPDX-License-Identifier: MIT
/* dsp_proto_test.c - unit tests for MIT DSP wire protocol & SHM data plane (RFC-0004). */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <wire/dsp_proto.h>
#include <wire/dsp_shm.h>

#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static int g_pass = 0;

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

static int count_dev_shm_dsp_entries(unsigned pid) {
    DIR *d = opendir("/dev/shm");
    if (!d) return 0;
    char prefix[64];
    snprintf(prefix, sizeof(prefix), "musicos-dsp-%u-", pid);
    size_t plen = strlen(prefix);
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (strncmp(e->d_name, prefix, plen) == 0) n++;
    }
    closedir(d);
    return n;
}

static void test_sizes_and_header_validation(void) {
    CHECK(sizeof(MusicosDspShmHeader) == 64u);
    CHECK(sizeof(DspBlockReq) == 24u);
    CHECK(sizeof(DspBlockRsp) == 24u);
    CHECK(MUSICOS_DSP_HDR_BYTES == 64u);
    CHECK(MUSICOS_DSP_BUF_BYTES == 32768u);
    CHECK(MUSICOS_DSP_SHM_TOTAL_BYTES == 65600u);

    MusicosDspShmHeader hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic = MUSICOS_DSP_SHM_MAGIC;
    hdr.version = MUSICOS_DSP_SHM_VERSION;
    hdr.session_id = 7u;
    hdr.format = DSP_FMT_S32_LE;
    hdr.in_rate = 44100u;
    hdr.out_rate = 176400u;
    hdr.channels = 2u;
    hdr.max_frames = 2048u;
    hdr.in_offset = 64u;
    hdr.out_offset = 64u + MUSICOS_DSP_BUF_BYTES;
    CHECK(dsp_shm_validate_header(&hdr, MUSICOS_DSP_SHM_TOTAL_BYTES) == 0);

    /* Bad magic */
    MusicosDspShmHeader bad = hdr;
    bad.magic = 0x12345678u;
    CHECK(dsp_shm_validate_header(&bad, MUSICOS_DSP_SHM_TOTAL_BYTES) != 0);

    /* Bad version */
    bad = hdr;
    bad.version = 2u;
    CHECK(dsp_shm_validate_header(&bad, MUSICOS_DSP_SHM_TOTAL_BYTES) != 0);

    /* Non-integer or unsupported ratio (3x) */
    bad = hdr;
    bad.out_rate = 44100u * 3u;
    CHECK(dsp_shm_validate_header(&bad, MUSICOS_DSP_SHM_TOTAL_BYTES) != 0);

    /* Output rate > 192 kHz */
    bad = hdr;
    bad.in_rate = 96000u;
    bad.out_rate = 384000u;
    CHECK(dsp_shm_validate_header(&bad, MUSICOS_DSP_SHM_TOTAL_BYTES) != 0);

    /* Overlapping in/out buffers */
    bad = hdr;
    bad.out_offset = 64u + 1024u;
    CHECK(dsp_shm_validate_header(&bad, MUSICOS_DSP_SHM_TOTAL_BYTES) != 0);

    /* Unaligned offset */
    bad = hdr;
    bad.in_offset = 68u;
    CHECK(dsp_shm_validate_header(&bad, MUSICOS_DSP_SHM_TOTAL_BYTES) != 0);

    /* Out of mapped bounds */
    CHECK(dsp_shm_validate_header(&hdr, 1024u) != 0);
    g_pass++;
}

static void test_unlinked_shm_and_scm_rights(void) {
    DspShmRegion host_shm;
    CHECK(dsp_shm_create_unlinked(42u, DSP_FMT_S32_LE, 44100u, 176400u, 2u, 2048u,
                                  &host_shm) == 0);
    CHECK(host_shm.fd >= 0);
    CHECK(host_shm.map != NULL);
    /* Must already be unlinked from /dev/shm immediately upon creation. */
    CHECK(count_dev_shm_dsp_entries((unsigned)getpid()) == 0);

    int ctrl_sv[2] = { -1, -1 };
    int data_sv[2] = { -1, -1 };
    CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ctrl_sv) == 0);
    CHECK(socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, data_sv) == 0);

    /* Send session_open NDJSON with [shm_fd, data_sv[1]] via SCM_RIGHTS. */
    const char *msg = "{\"id\":2,\"method\":\"dsp.session_open\",\"params\":{\"session_id\":42}}";
    int send_fds[2] = { host_shm.fd, data_sv[1] };
    CHECK(dsp_ctrl_send_line(ctrl_sv[0], msg, strlen(msg), send_fds, 2u, 500) == 0);
    close(data_sv[1]);
    data_sv[1] = -1;

    /* Peer receives control line + fds. */
    DspCtrlConn peer_ctrl;
    dsp_ctrl_init(&peer_ctrl, ctrl_sv[1]);
    char rx_line[512];
    int rx_fds[4] = { -1, -1, -1, -1 };
    size_t rx_nfds = 0;
    int rlen = dsp_ctrl_recv_line(&peer_ctrl, rx_line, sizeof(rx_line),
                                  rx_fds, 4u, &rx_nfds, 500);
    CHECK(rlen == (int)strlen(msg));
    CHECK(strcmp(rx_line, msg) == 0);
    CHECK(rx_nfds == 2u);
    CHECK(rx_fds[0] >= 0 && rx_fds[1] >= 0);

    /* Peer maps SHM fd and verifies header + shared memory visibility. */
    DspShmRegion peer_shm;
    CHECK(dsp_shm_map_fd(rx_fds[0], MUSICOS_DSP_SHM_TOTAL_BYTES, &peer_shm) == 0);
    const MusicosDspShmHeader *phdr = dsp_shm_header(&peer_shm);
    CHECK(phdr->session_id == 42u);
    CHECK(phdr->in_rate == 44100u && phdr->out_rate == 176400u);

    int32_t *host_in = (int32_t *)dsp_shm_in_buf(&host_shm);
    const int32_t *peer_in = (const int32_t *)dsp_shm_in_buf(&peer_shm);
    int32_t *peer_out = (int32_t *)dsp_shm_out_buf(&peer_shm);
    const int32_t *host_out = (const int32_t *)dsp_shm_out_buf(&host_shm);

    for (int i = 0; i < 16; i++) host_in[i] = 1000 * (i + 1);
    for (int i = 0; i < 16; i++) CHECK(peer_in[i] == 1000 * (i + 1));

    /* Doorbell round-trip over SOCK_SEQPACKET (4x upsampling: 512 -> 2048). */
    DspBlockReq req = { .session_id = 42u, .seq = 1u, .frames = 512u,
                        .flags = DSP_BLOCK_FLAG_RESET, .param_gen = 9u };
    CHECK(dsp_doorbell_send_req(data_sv[0], &req) == 0);

    DspBlockReq rx_req;
    memset(&rx_req, 0, sizeof(rx_req));
    CHECK(dsp_doorbell_recv_req(rx_fds[1], &rx_req, 500) == 0);
    CHECK(rx_req.session_id == 42u && rx_req.seq == 1u &&
          rx_req.frames == 512u && rx_req.flags == DSP_BLOCK_FLAG_RESET &&
          rx_req.param_gen == 9u);

    peer_out[0] = 0x11223344;
    peer_out[1] = -0x11223344;

    DspBlockRsp rsp = { .session_id = 42u, .seq = 1u, .out_frames = 2048u,
                        .latency_frames = 128u, .status = 0, .flags = 0u };
    CHECK(dsp_doorbell_send_rsp(rx_fds[1], &rsp) == 0);

    DspBlockRsp rx_rsp;
    memset(&rx_rsp, 0, sizeof(rx_rsp));
    CHECK(dsp_doorbell_recv_rsp(data_sv[0], &rx_rsp, 500) == 0);
    CHECK(dsp_rsp_validate(&req, &rx_rsp, 4u, 2048u) == 0);
    CHECK(host_out[0] == 0x11223344 && host_out[1] == -0x11223344);

    /* Timeout test when peer does not reply. */
    uint64_t t0 = dsp_monotonic_ms();
    CHECK(dsp_doorbell_recv_rsp(data_sv[0], &rx_rsp, 25) == -ETIMEDOUT);
    uint64_t dt = dsp_monotonic_ms() - t0;
    CHECK(dt >= 15u && dt < 250u);

    /* Peer crash / close triggers immediate -EPIPE without waiting out timeout. */
    close(rx_fds[1]);
    t0 = dsp_monotonic_ms();
    CHECK(dsp_doorbell_recv_rsp(data_sv[0], &rx_rsp, 500) == -EPIPE);
    CHECK(dsp_monotonic_ms() - t0 < 100u);

    dsp_shm_unmap(&peer_shm);
    dsp_shm_unmap(&host_shm);
    dsp_ctrl_close_pending_fds(&peer_ctrl);
    close(data_sv[0]);
    close(ctrl_sv[0]);
    close(ctrl_sv[1]);
    g_pass++;
}

static void test_rsp_validation_and_frozen_spec(void) {
    DspBlockReq req = { .session_id = 3u, .seq = 10u, .frames = 512u, .flags = 0u, .param_gen = 1u };
    DspBlockRsp rsp = { .session_id = 3u, .seq = 10u, .out_frames = 2048u,
                        .latency_frames = 64u, .status = 0, .flags = 0u };
    CHECK(dsp_rsp_validate(&req, &rsp, 4u, 2048u) == 0);

    /* Wrong out_frames (frozen-spec violation) */
    DspBlockRsp bad = rsp;
    bad.out_frames = 1024u;
    CHECK(dsp_rsp_validate(&req, &bad, 4u, 2048u) != 0);

    /* Exceeds max_frames */
    CHECK(dsp_rsp_validate(&req, &rsp, 4u, 1024u) != 0);

    /* Wrong session_id */
    bad = rsp;
    bad.session_id = 4u;
    CHECK(dsp_rsp_validate(&req, &bad, 4u, 2048u) != 0);

    /* Wrong seq */
    bad = rsp;
    bad.seq = 9u;
    CHECK(dsp_rsp_validate(&req, &bad, 4u, 2048u) != 0);

    /* Provider error status */
    bad = rsp;
    bad.status = -5;
    CHECK(dsp_rsp_validate(&req, &bad, 4u, 2048u) != 0);

    /* Spec validation */
    CHECK(dsp_spec_validate(44100u, 176400u, 2u, DSP_FMT_S32_LE, 512u, 2048u) == 0);
    CHECK(dsp_spec_validate(48000u, 192000u, 2u, DSP_FMT_F32_LE, 512u, 2048u) == 0);
    CHECK(dsp_spec_validate(96000u, 96000u, 2u, DSP_FMT_S32_LE, 0u, 2048u) == 0);
    CHECK(dsp_spec_validate(44100u, 176400u, 2u, DSP_FMT_S32_LE, 1024u, 2048u) != 0); /* 1024*4 > 2048 */
    CHECK(dsp_spec_validate(44100u, 48000u, 2u, DSP_FMT_S32_LE, 0u, 2048u) != 0);     /* non-integer */
    CHECK(dsp_spec_validate(44100u, 44100u, 1u, DSP_FMT_S32_LE, 0u, 2048u) != 0);     /* stereo only in v1 */
    g_pass++;
}

static void test_pcm_conversions_and_nan_sanitization(void) {
    /* S32 <-> F32 round-trip + headroom */
    int32_t in_s32[4] = { 0, 1073741824, -1073741824, INT32_MAX };
    float wire_f32[4];
    int32_t out_s32[4];
    int clipped = 0;

    dsp_pcm_s32_to_wire(in_s32, wire_f32, 2u, 2u, DSP_FMT_F32_LE, 1.0f);
    CHECK(fabsf(wire_f32[0]) < 1e-6f);
    CHECK(fabsf(wire_f32[1] - 0.5f) < 1e-6f);
    CHECK(fabsf(wire_f32[2] + 0.5f) < 1e-6f);
    dsp_pcm_wire_to_s32(wire_f32, out_s32, 2u, 2u, DSP_FMT_F32_LE, &clipped);
    CHECK(clipped == 0);
    CHECK(out_s32[0] == 0);
    CHECK(llabs((long long)out_s32[1] - 1073741824LL) <= 256);
    CHECK(llabs((long long)out_s32[2] + 1073741824LL) <= 256);

    /* NaN, +Inf, -Inf, +2.5f, -3.0f sanitization & clamping */
    float hostile[6] = { NAN, INFINITY, -INFINITY, 2.5f, -3.0f, 0.25f };
    int32_t safe[6];
    clipped = 0;
    dsp_pcm_wire_to_s32(hostile, safe, 3u, 2u, DSP_FMT_F32_LE, &clipped);
    CHECK(clipped == 1);
    CHECK(safe[0] == 0);
    CHECK(safe[1] == 0);
    CHECK(safe[2] == 0);
    CHECK(safe[3] == INT32_MAX);
    CHECK(safe[4] == INT32_MIN);
    CHECK(llabs((long long)safe[5] - 536870912LL) <= 256);

    /* S32 <-> S16 */
    int16_t wire_s16[4];
    dsp_pcm_s32_to_wire(in_s32, wire_s16, 2u, 2u, DSP_FMT_S16_LE, 0.5f);
    CHECK(wire_s16[1] == 8192);
    CHECK(wire_s16[2] == -8192);
    dsp_pcm_wire_to_s32(wire_s16, out_s32, 2u, 2u, DSP_FMT_S16_LE, NULL);
    CHECK(out_s32[1] == (8192 << 16));
    CHECK(out_s32[2] == (-8192 * 65536));
    g_pass++;
}

static void test_ids_keys_and_multiline_ctrl(void) {
    CHECK(dsp_id_valid("reverb") == 1);
    CHECK(dsp_id_valid("my_dsp-1") == 1);
    CHECK(dsp_id_valid("") == 0);
    CHECK(dsp_id_valid("Reverb") == 0);
    CHECK(dsp_id_valid("../bad") == 0);
    CHECK(dsp_id_valid("-bad") == 0);
    CHECK(dsp_id_valid("a12345678901234567890123456789012") == 0); /* 33 chars */

    CHECK(dsp_key_valid("room_size") == 1);
    CHECK(dsp_key_valid("Eq.Band-1") == 1);
    CHECK(dsp_key_valid("") == 0);
    CHECK(dsp_key_valid(".hidden") == 0);
    CHECK(dsp_key_valid("bad key") == 0);

    CHECK(strcmp(dsp_format_name(DSP_FMT_S32_LE), "s32le") == 0);
    CHECK(dsp_format_parse("s32le") == DSP_FMT_S32_LE);
    CHECK(dsp_format_parse("f32le") == DSP_FMT_F32_LE);
    CHECK(dsp_format_parse("s16le") == DSP_FMT_S16_LE);
    CHECK(dsp_format_parse("nope") == (DspPcmFormat)0);
    CHECK(dsp_route_valid("wired") == 1);
    CHECK(dsp_route_valid("bt") == 1);
    CHECK(dsp_route_valid("airplay") == 1);
    CHECK(dsp_route_valid("sim") == 1);
    CHECK(dsp_route_valid("mix") == 1);
    CHECK(dsp_route_valid("usbdac") == 1);
    CHECK(dsp_route_valid("btsink") == 1);
    CHECK(dsp_route_valid("unknown_route") == 0);

    /* Multi-line buffered NDJSON + oversized line rejection */
    int sv[2] = { -1, -1 };
    CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv) == 0);
    const char *two = "{\"id\":1}\n{\"id\":2}\r\n";
    CHECK(send(sv[0], two, strlen(two), MSG_NOSIGNAL) == (ssize_t)strlen(two));

    DspCtrlConn c;
    dsp_ctrl_init(&c, sv[1]);
    char line[32];
    CHECK(dsp_ctrl_recv_line(&c, line, sizeof(line), NULL, 0, NULL, 200) == 8);
    CHECK(strcmp(line, "{\"id\":1}") == 0);
    CHECK(dsp_ctrl_recv_line(&c, line, sizeof(line), NULL, 0, NULL, 200) == 8);
    CHECK(strcmp(line, "{\"id\":2}") == 0);

    /* Line exceeding caller buffer returns -EMSGSIZE and preserves stream sync */
    const char *long_and_next = "{\"long\":\"0123456789abcdef0123456789abcdef\"}\n{\"ok\":true}\n";
    CHECK(send(sv[0], long_and_next, strlen(long_and_next), MSG_NOSIGNAL) ==
          (ssize_t)strlen(long_and_next));
    CHECK(dsp_ctrl_recv_line(&c, line, sizeof(line), NULL, 0, NULL, 200) == -EMSGSIZE);
    CHECK(dsp_ctrl_recv_line(&c, line, sizeof(line), NULL, 0, NULL, 200) == 11);
    CHECK(strcmp(line, "{\"ok\":true}") == 0);

    close(sv[0]);
    close(sv[1]);
    g_pass++;
}

int main(void) {
    test_sizes_and_header_validation();
    test_unlinked_shm_and_scm_rights();
    test_rsp_validation_and_frozen_spec();
    test_pcm_conversions_and_nan_sanitization();
    test_ids_keys_and_multiline_ctrl();
    printf("dsp_proto_test: %d/%d PASS\n", g_pass, g_pass);
    return 0;
}
