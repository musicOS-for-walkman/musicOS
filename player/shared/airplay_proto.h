/* shared/airplay_proto.h - musicosd <-> musicos-airplayd IPC contract (ADR-0102 D4).
 *
 * Control plane: AF_UNIX SOCK_STREAM NDJSON lines on /run/musicos/airplayd.ctrl.sock
 * Data plane:    AF_UNIX SOCK_SEQPACKET bounded PCM chunks on /run/musicos/airplayd.pcm.sock
 *
 * One AirplayPcmHeader precedes interleaved little-endian S16 PCM frames in each
 * SEQPACKET datagram.  Generation mismatches are dropped immediately by the
 * consumer after reconnect, seek, flush, or role switch.
 */
#ifndef PLAYER_SHARED_AIRPLAY_PROTO_H
#define PLAYER_SHARED_AIRPLAY_PROTO_H

#include <stdint.h>

#define AIRPLAY_PCM_PROTO_VER   1
#define AIRPLAY_ROLE_NONE       0
#define AIRPLAY_ROLE_SENDER     1
#define AIRPLAY_ROLE_RECEIVER   2

#define AIRPLAY_FMT_S16_LE      1

/* 352 frames @ 44.1 kHz stereo S16 = 1408 bytes (~8 ms); allow up to 1024 frames. */
#define AIRPLAY_PCM_MAX_FRAMES  1024
#define AIRPLAY_PCM_MAX_BYTES   (AIRPLAY_PCM_MAX_FRAMES * 2 * 2)

typedef struct {
    uint16_t version;       /* AIRPLAY_PCM_PROTO_VER */
    uint8_t  role;          /* AIRPLAY_ROLE_SENDER / RECEIVER */
    uint8_t  format;        /* AIRPLAY_FMT_S16_LE */
    uint32_t generation;    /* increments on every connect / flush / role switch */
    uint32_t seq;           /* monotonic packet counter within generation */
    uint32_t sample_rate;   /* e.g. 44100 */
    uint16_t channels;      /* 2 */
    uint16_t frames;        /* PCM frame count following this header */
    uint64_t mono_us;       /* CLOCK_MONOTONIC timestamp in microseconds */
} AirplayPcmHeader;

#define AIRPLAY_CTRL_SOCK_DEFAULT "/run/musicos/airplayd.ctrl.sock"
#define AIRPLAY_PCM_SOCK_DEFAULT  "/run/musicos/airplayd.pcm.sock"

#endif /* PLAYER_SHARED_AIRPLAY_PROTO_H */
