/* daemon/airplay/backend.h - AirPlay 2 Sender daemon controller (ADR-0102).
 *
 * Supervises the standalone `musicos-airplayd` process over AF_UNIX NDJSON
 * control IPC.  Frontends never talk to `musicos-airplayd` directly; they
 * observe AirplaySnapshot via rpc_airplay.c and submit non-blocking commands.
 * Audio PCM flows from daemon/audio/out_airplay.c to musicos-airplayd over a
 * dedicated AF_UNIX SOCK_SEQPACKET socket with generation tags.
 */
#ifndef PLAYER_AIRPLAY_BACKEND_H
#define PLAYER_AIRPLAY_BACKEND_H

#include <stddef.h>
#include <stdint.h>

#define AIRPLAY_ID_LEN       32
#define AIRPLAY_NAME_LEN     96
#define AIRPLAY_IP_LEN       48
#define AIRPLAY_MODEL_LEN    48
#define AIRPLAY_MAX_PEERS    16

typedef enum {
    AIRPLAY_STATE_OFF = 0,
    AIRPLAY_STATE_STARTING,
    AIRPLAY_STATE_READY,
    AIRPLAY_STATE_SCANNING,
    AIRPLAY_STATE_CONNECTING,
    AIRPLAY_STATE_CONNECTED,
    AIRPLAY_STATE_ERROR,
} AirplayState;

typedef struct {
    char id[AIRPLAY_ID_LEN];
    char name[AIRPLAY_NAME_LEN];
    char ip[AIRPLAY_IP_LEN];
    uint16_t port;
    char model[AIRPLAY_MODEL_LEN];
    int acl;
    int requires_pw;
    int is_airplay2;
    int connected;
    int saved;
} AirplayPeer;

typedef struct {
    int available;       /* 1 if musicos-airplayd binary (or sim) is usable */
    AirplayState state;
    int enabled;         /* user switch: 0 = off, 1 = on */
    int scanning;
    int connecting;
    int connected;
    int streaming;
    char current_id[AIRPLAY_ID_LEN];
    char current_name[AIRPLAY_NAME_LEN];
    char current_ip[AIRPLAY_IP_LEN];
    uint16_t current_port;
    char codec[16];      /* "ALAC" */
    int sample_rate;     /* 44100 */
    int volume;          /* 0..120 */
    int device_count;
    AirplayPeer devices[AIRPLAY_MAX_PEERS];
    char error[160];
} AirplaySnapshot;

const char *airplay_state_name(AirplayState st);

int  airplay_backend_start(void);
void airplay_backend_shutdown(void);
void airplay_backend_snapshot(AirplaySnapshot *out);

/* Non-blocking control commands (queued to worker thread). */
int  airplay_backend_set_enabled(int on);
int  airplay_backend_request_scan(void);
int  airplay_backend_request_connect(const char *id, const char *pin);
int  airplay_backend_request_disconnect(void);
int  airplay_backend_set_volume(int volume_0_120);

/* Synchronous flush called from audio writer on pause/seek/drop; bumps
 * generation so stale SEQPACKET PCM chunks are discarded by airplayd. */
int  airplay_backend_flush(void);

/* Power integration (ADR-0102 D9): suspend cleanly tears down active session
 * and stops airplayd before mem sleep. */
void airplay_backend_suspend(void);

/* Data-plane coordination for daemon/audio/out_airplay.c. */
uint32_t    airplay_backend_generation(void);
const char *airplay_backend_pcm_sock(void);
int         airplay_backend_is_connected(void);

#endif /* PLAYER_AIRPLAY_BACKEND_H */
