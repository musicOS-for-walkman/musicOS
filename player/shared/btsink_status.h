/* btsink/status.h - the receiver's status snapshot, without any LVGL.
 *
 * ADR-0098 Phase 1: the A2DP-sink backend lives in libmusicos_core.a, so the
 * snapshot it produces cannot be declared in a header that includes LVGL.
 * The page (btsink/btsink.h) and the backend (btsink/backend.h) both include
 * this file instead.
 */
#ifndef PLAYER_BTSINK_STATUS_H
#define PLAYER_BTSINK_STATUS_H

#include <stdint.h>

typedef enum {
    BT_SINK_IDLE = 0,
    BT_SINK_WAITING,
    BT_SINK_CONNECTING,
    BT_SINK_STREAMING,
    BT_SINK_DISCONNECTED,
    BT_SINK_ERROR
} BtSinkState;

#define BT_SINK_MAX_PEERS 8

typedef struct {
    char name[64];
    char address[18];
    int connected;
} BtSinkPeer;

/* Snapshot supplied by the mode owner once per tick.  Fields that the backend
 * does not know stay zero and the page shows a neutral placeholder instead of
 * inventing a rate or a codec. */
typedef struct {
    BtSinkState state;

    char device[64];        /* connected peer name */
    char address[18];
    char codec[16];         /* "SBC", "AAC", ... */
    /* AVRCP metadata of the remote player (the phone/PC), when it exposes a
     * remote player to BlueZ.  Empty strings / zero when unavailable. */
    char title[96];
    char artist[96];
    char album[96];
    char play_status[16];   /* "playing", "paused", "stopped", ... */
    int position_ms;
    int duration_ms;
    int sample_rate;        /* Hz */
    int channels;
    int buffer_ms;          /* jitter/ALSA buffer */
    int delay_ms;           /* end-to-end estimate from BlueALSA */
    int dropped;            /* lost RTP packets / gaps */
    int xrun;               /* local playback underruns */
    int uptime_s;           /* seconds since the peer connected */
    int data_mb;            /* transferred during this session */
    int level;              /* 0..100 activity for the meter */
    int playing;            /* phone is actually sending audio right now */

    char error[96];

    char adapter_name[64];  /* local discoverable name */
    int discoverable;
    /* 1 when this build has the sink transport; 0 for the UI-only build. */
    int transport_ready;
    /* 1 when bluealsa was started with the a2dp-sink profile. 0 means no
     * phone can connect at all, so the waiting page warns instead of waiting
     * forever.  bluealsa_present distinguishes "daemon not running" from
     * "running without the sink profile". */
    int endpoint_ready;
    int bluealsa_present;

    int peer_count;
    BtSinkPeer peers[BT_SINK_MAX_PEERS];
} BtSinkStatus;

#endif /* PLAYER_BTSINK_STATUS_H */
