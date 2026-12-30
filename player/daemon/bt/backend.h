#ifndef PLAYER_BT_BACKEND_H
#define PLAYER_BT_BACKEND_H

/* Player-side Bluetooth source control/status scaffold (ADR-0023).
 *
 * The backend owns the BlueZ system-bus connection and a NoInputNoOutput
 * pairing agent in a worker thread.  Commands are blocking for the first CLI
 * bring-up milestone; the UI integration will submit them from a non-UI
 * thread and read snapshots.  Audio is not opened here: the caller uses
 * bt_snapshot.current_address with audio_set_pcm_device(). */

#include <stddef.h>

#define BT_ADDR_LEN 18
#define BT_NAME_LEN 64
#define BT_MAX_DEVICES 64

typedef enum {
    BT_STATE_OFF = 0,
    BT_STATE_INIT,
    BT_STATE_READY,
    BT_STATE_SCANNING,
    BT_STATE_PAIRING,
    BT_STATE_CONNECTING,
    BT_STATE_CONNECTED,
    BT_STATE_ERROR,
} BtState;

typedef struct {
    char address[BT_ADDR_LEN];
    char name[BT_NAME_LEN];
    int paired;
    int connected;
    int a2dp_sink;   /* peer exposes A2DP Sink UUID 0x110b (headphones/speakers) */
    int a2dp_source; /* peer exposes A2DP Source UUID 0x110a (phones/PCs) */
    int rssi;
} BtDevice;

typedef struct {
    BtState state;
    int powered;
    int pairable;
    int discoverable;
    int discovering;
    char adapter[BT_ADDR_LEN];
    char adapter_name[BT_NAME_LEN];
    char current[BT_ADDR_LEN];   /* connected/selected device, "" if none */
    char source_addr[BT_ADDR_LEN]; /* peer that owns the a2dpsrc PCM, "" if none */
    int source_connected;        /* a2dpsrc transport exists (playback PCM) */
    char codec[16];              /* BlueALSA selected A2DP codec */
    char available_codecs[64];   /* comma-separated peer-supported codecs */
    int sample_rate;
    int delay_ms;
    int volume;                  /* BlueALSA PCM level 0..127 when valid */
    int volume_valid;            /* Volume property was present */

    /* A2DP sink transport (receiver).  Filled from the BlueALSA PCM1 object at
     * /a2dpsnk/source when a phone/PC has configured that profile. */
    int sink_connected;
    int sink_running;            /* transport is streaming (phone is playing) */
    char sink_addr[BT_ADDR_LEN];
    char sink_codec[16];
    int sink_rate;
    int sink_delay_ms;
    int sink_volume;             /* remote AVRCP volume 0..127 when valid */
    int sink_volume_valid;
    int sink_soft_volume;        /* BlueALSA scales the sink PCM itself */
    int sink_soft_volume_valid;
    /* AVRCP metadata of the remote player (phone/PC) while it acts as TG.
     * Filled from org.bluez.MediaPlayer1 if BlueZ exposed a remote player. */
    char sink_title[96];
    char sink_artist[96];
    char sink_album[96];
    char sink_player_status[16];
    int sink_position_ms;
    int sink_duration_ms;
    int device_count;
    BtDevice devices[BT_MAX_DEVICES];
    char error[160];
} BtSnapshot;

const char *bt_state_name(BtState state);
int  bt_backend_init(void);
/* Start initialization on a helper thread; safe to call from the UI. */
int  bt_backend_start(void);
void bt_backend_shutdown(void);
/* Refresh adapter/device properties from BlueZ (blocking). */
int  bt_backend_refresh(void);
/* Copy the latest snapshot; safe from any thread. */
void bt_backend_snapshot(BtSnapshot *out);
/* Set the connected A2DP PCM volume (0..120) through BlueALSA's D-Bus API.
 * The setter is queued to a small worker so volume-key autorepeat never
 * blocks the UI; returns 0 when queued, -1 when BT is not connected. */
int  bt_backend_set_volume(int volume);
/* Receiver mode: the sink PCM carries the phone's AVRCP level.  Writing it
 * pushes the local level back to the phone, so one volume slider drives both
 * ends instead of the two fighting over the DAC.  Queued like the above. */
int  bt_backend_sink_set_volume(int volume);
/* Same target, but `level` is the AVRCP 0..127 value (no axis conversion). */
int  bt_backend_sink_set_avrcp_level(int level);
/* Receiver mode: force SoftVolume=false on the live sink PCM so bluealsa
 * stops scaling the decoded samples; the DAC table owns the level. */
int  bt_backend_sink_soft_volume_off(void);
/* Blocking commands for the headless milestone. */
int  bt_backend_scan(int seconds);
int  bt_backend_pair(const char *address);
int  bt_backend_connect(const char *address);
int  bt_backend_disconnect(void);

/* Non-blocking commands for the UI.  Return 0 when queued, -1 when the
 * backend is not ready or another command is still running.  Progress and
 * results are observed through bt_backend_snapshot(). */
int  bt_backend_request_refresh(void);
int  bt_backend_request_scan(int seconds);
/* Stop the scan started by bt_backend_request_scan().  The scan command owns
 * the worker for its whole window, so this sets a cancel flag instead of
 * queueing StopDiscovery; 0 when a scan was active, -1 otherwise. */
int  bt_backend_request_scan_stop(void);
int  bt_backend_request_pair(const char *address);
int  bt_backend_request_connect(const char *address);
int  bt_backend_request_disconnect(void);
/* Disconnect a specific peer.  Receiver mode needs this because the phone
 * connected to us as an A2DP sink is not the source peer selected in the
 * snapshot; NULL/"" keeps the "disconnect the current peer" behaviour. */
int  bt_backend_request_disconnect_addr(const char *address);
/* Adapter power and bond removal.  Queued; observe through the snapshot. */
int  bt_backend_set_powered(int on);
/* Sink mode: the adapter must stay discoverable so a phone/PC can find us. */
int  bt_backend_set_discoverable(int on);
int  bt_backend_forget(const char *address);
/* Request a runtime A2DP source codec switch ("auto"/"LDAC"/"AAC"/"SBC") on
 * the currently connected peer via BlueALSA.  Returns 0 when applied, -1 when
 * no source PCM is connected or BlueALSA rejected the codec. */
int  bt_backend_set_codec(const char *codec);

#endif
