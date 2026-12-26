/* daemon/audio/out_airplay.c - AirPlay Sender PCM output backend (ADR-0102 D4/D5).
 *
 * Implements AudioOutputOps for exclusive AirPlay Sender output ("airplay:...").
 * Converts full-scale int32 stereo frames to interleaved S16_LE (applying
 * software channel DSP balance/mono) and sends bounded 352-frame packets over
 * AF_UNIX SOCK_SEQPACKET to musicos-airplayd.  Never opens ALSA hw:0,0.
 */
#define _GNU_SOURCE
#include "daemon/audio/output.h"
#include "daemon/audio/audio_settings.h"
#include "daemon/audio/channel_dsp.h"
#include "daemon/airplay/backend.h"
#include "shared/airplay_proto.h"
#include "shared/log.h"

#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

static int g_ap_fd = -1;
static uint32_t g_ap_seq = 0;
static long g_ap_xruns = 0;
static int g_ap_sim_mode = 0;
static uint64_t g_ap_next_us = 0;

static uint64_t ap_mono_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)ts.tv_nsec / 1000ULL;
}

static int ap_open(OutputSpec *spec) {
    if (!spec) return -1;
    if (!airplay_backend_is_connected()) return -1;

    spec->rate = 44100;
    spec->channels = 2;
    spec->bits = 16;

    const char *path = airplay_backend_pcm_sock();
    g_ap_seq = 0;
    g_ap_xruns = 0;
    g_ap_next_us = 0;

    if (!path || !path[0]) {
        /* Host/WASM sim backend: pace writes silently without a daemon socket. */
        g_ap_sim_mode = 1;
        g_ap_fd = -1;
        return 0;
    }

    g_ap_sim_mode = 0;
    int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) return -1;
    int sb = 262144;
    setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sb, sizeof(sb));

    struct sockaddr_un sa;
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", path);
    if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        LOG_I("airplay", "pcm socket connect %s failed: %s\n", path, strerror(errno));
        close(fd);
        return -1;
    }
    g_ap_fd = fd;
    return 0;
}

static void ap_close(int drain) {
    (void)drain;
    if (g_ap_fd >= 0) {
        close(g_ap_fd);
        g_ap_fd = -1;
    }
    g_ap_sim_mode = 0;
    g_ap_next_us = 0;
}

static int ap_prepare(void) { return 0; }
static int ap_start(void)   { return 0; }

static int ap_drop(void) {
    g_ap_next_us = 0;
    (void)airplay_backend_flush();
    return 0;
}

static int ap_pause(int enable) {
    if (enable) {
        g_ap_next_us = 0;
        (void)airplay_backend_flush();
    }
    return 0;
}

static ssize_t ap_write(const int32_t *buf, size_t frames) {
    if (!buf || frames == 0) return 0;
    if (!airplay_backend_is_connected()) return -1;

    if (g_ap_sim_mode) {
        uint64_t now = ap_mono_us();
        if (g_ap_next_us == 0 || now > g_ap_next_us + 100000ULL) g_ap_next_us = now;
        else if (g_ap_next_us > now) usleep((useconds_t)(g_ap_next_us - now));
        g_ap_next_us += (uint64_t)frames * 1000000ULL / 44100ULL;
        return (ssize_t)frames;
    }

    if (g_ap_fd < 0) return -1;

    int bal = audio_settings_balance();
    int mono = audio_settings_mono();
    uint32_t gen = airplay_backend_generation();

    size_t sent = 0;
    uint8_t pkt[sizeof(AirplayPcmHeader) + AIRPLAY_PCM_MAX_BYTES];
    while (sent < frames) {
        size_t chunk = frames - sent;
        if (chunk > 352) chunk = 352;

        AirplayPcmHeader hdr;
        hdr.version = AIRPLAY_PCM_PROTO_VER;
        hdr.role = AIRPLAY_ROLE_SENDER;
        hdr.format = AIRPLAY_FMT_S16_LE;
        hdr.generation = gen;
        hdr.seq = ++g_ap_seq;
        hdr.sample_rate = 44100;
        hdr.channels = 2;
        hdr.frames = (uint16_t)chunk;
        hdr.mono_us = ap_mono_us();
        memcpy(pkt, &hdr, sizeof(hdr));

        int16_t *dst = (int16_t *)(pkt + sizeof(hdr));
        const int32_t *src = buf + sent * 2;
        for (size_t i = 0; i < chunk * 2; i++) {
            dst[i] = (int16_t)(src[i] >> 16);
        }
        audio_channel_process_s16(dst, chunk, 2, mono, bal);

        size_t plen = sizeof(hdr) + chunk * 4;
        /* Bounded wall-clock wait: on Linux 3.10 AF_UNIX SOCK_SEQPACKET,
         * poll(POLLOUT) can return immediately when sk_wmem_alloc < sk_sndbuf
         * even though a full-sized datagram still returns EAGAIN, so sleep
         * briefly on zero-wait wakeups instead of spinning out retries. */
        int ok = 0;
        int last_err = 0;
        uint64_t t0 = ap_mono_us();
        uint64_t deadline = t0 + 3000000ULL;
        while (1) {
            ssize_t n = send(g_ap_fd, pkt, plen, MSG_NOSIGNAL);
            if (n == (ssize_t)plen) { ok = 1; break; }
            last_err = errno;
            if (n < 0 && (last_err == EAGAIN || last_err == EWOULDBLOCK)) {
                uint64_t now = ap_mono_us();
                if (now >= deadline || !airplay_backend_is_connected()) break;
                struct pollfd pfd = { .fd = g_ap_fd, .events = POLLOUT };
                int pr = poll(&pfd, 1, 20);
                if (pr < 0 && errno != EINTR) { last_err = errno; break; }
                if (!airplay_backend_is_connected()) break;
                if (pr > 0 && (ap_mono_us() - now) < 2000ULL) usleep(4000);
                continue;
            }
            if (n < 0 && last_err == EINTR) continue;
            break;
        }
        if (!ok) {
            g_ap_xruns++;
            LOG_I("airplay", "pcm write failed: errno=%d (%s) waited=%ums conn=%d\n",
                  last_err, strerror(last_err),
                  (unsigned)((ap_mono_us() - t0) / 1000ULL),
                  airplay_backend_is_connected());
            return -1;
        }
        sent += chunk;
    }
    return (ssize_t)sent;
}

static long ap_delay_frames(void) {
    /* AirPlay 2 realtime latencyMin ~ 11025 frames (250 ms) */
    return 11025;
}

static int  ap_device_settable(void) { return g_ap_fd < 0 && !g_ap_sim_mode; }
static int  ap_volume_table_ready(void) { return -1; }
static void ap_hw_volume_set(int volume, int trim_steps) { (void)volume; (void)trim_steps; }
static void ap_hw_volume_raw_set(int raw) { (void)raw; }
static void ap_mixer_prepare(int is_bt) { (void)is_bt; }
static void ap_refresh_mixer(void) {}
static long ap_xruns(void) { return g_ap_xruns; }

const AudioOutputOps audio_out_airplay_ops = {
    .open = ap_open,
    .close = ap_close,
    .prepare = ap_prepare,
    .start = ap_start,
    .drop = ap_drop,
    .pause = ap_pause,
    .write = ap_write,
    .delay_frames = ap_delay_frames,
    .device_settable = ap_device_settable,
    .volume_table_ready = ap_volume_table_ready,
    .hw_volume_set = ap_hw_volume_set,
    .hw_volume_raw_set = ap_hw_volume_raw_set,
    .mixer_prepare = ap_mixer_prepare,
    .refresh_mixer = ap_refresh_mixer,
    .xruns = ap_xruns,
};
