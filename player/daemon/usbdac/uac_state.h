/* uac_state.h - the USB DAC backend's shared state and internal API.
 *
 * usbdac_backend.c was 1560 lines doing five jobs: logging/sysfs helpers,
 * gadget switching, the detached adb-recovery guard, the PCM bridge and the
 * worker loop.  It is now split so each job can be reviewed on its own:
 *
 *   uac_gadget.c    logging, small file helpers, USB gadget switch + restore
 *   uac_guard.c     the detached guard that restores adb-only if we die
 *   uac_stream.c    PCM setup/open, capture->playback bridge, scope buffer
 *   uac_events.c    netlink UAC2 events
 *   usbdac_backend.c  periodic state, worker loop, public API
 *
 * Everything is one module with one state object (`g`); this header is
 * private to it and must not be included from outside player/usbdac_*.
 */
#ifndef PLAYER_UAC_STATE_H
#define PLAYER_UAC_STATE_H

#include "shared/platform.h"
#include "shared/usbdac_status.h"

#include <pthread.h>
#include <stdint.h>

#ifndef MUSICOS_HOST
#include <alsa/asoundlib.h>
#endif

#define USB_DIR             "/sys/class/android_usb/android0"
#define UAC_CARD            4
#define UAC_CARD_SYSFS      "/sys/class/sound/card4"
#define UAC_NODE            "/dev/snd/pcmC4D0c"
#define UAC_NODE_SYSFS      "/sys/class/sound/pcmC4D0c/dev"
#define UAC_CAPTURE_DEV     "hw:4,0"
#define UAC_PLAYBACK_DEV    "hw:0,0"
#define UAC_GUARD           "/tmp/usbdac-guard.sh"
#define UAC_MARKER          "/tmp/usbdac.active"
#define UAC_HEARTBEAT       "/tmp/usbdac.heartbeat"
#define UAC_GUARD_FEED      "/tmp/usbdac.guard.feed"
#define UAC_GUARD_PID       "/tmp/usbdac-guard.pid"
#define UAC_LOG_PATH        "/opt3/musicOS/data/usbdac.log"
#define UAC_CONF_PATH       "/opt3/musicOS/data/usbdac.conf"
#define UAC_LOG_MAX         (256 * 1024)
#define UAC_PENDING_FRAMES  8192
#define UAC_SCOPE_FRAMES    8192
#define UAC_READ_FRAMES     4096
#define UAC_STREAM_PERIOD   40000   /* us, max period */
#define UAC_BUFFER_DEFAULT_MS 80
#define UAC_BUFFER_MIN_MS   10
#define UAC_BUFFER_MAX_MS   160
#define UAC_FADE_MS         200
#define NETLINK_UAC2        24

typedef struct {
    pthread_mutex_t mu;
    UsbDacStatus st;

    int active;
    int worker;
    int buffer_ms;
    int reopen_req;
    int stop;
    int reconnect;
    pthread_t tid;
    int thread_started;
    int wake[2];
    pid_t guard_pid;
    int mode_lock;      /* /run/musicos/usb-mode.lock fd, -1 when none */

    /* Non-RT maintenance thread probes; the RT loop only reads these. */
    int usb_charging;
    int usb_configured;
    int usb_speed_cached;
    int usb_card_present;

    /* Worker-only. */
    snd_pcm_t *cap;
    snd_pcm_t *play;
    int netlink;
    int streaming;
    int play_prepared;
    int rate;
    int host_bits;
    int channels;
    int latency_ms;
    /* Current playback route.  USB DAC prefers a connected A2DP peer and
     * falls back to the internal DAC when none is connected. */
    char play_dev[128];
    int play_bt;
    double next_route_check;
    double bt_retry_until;
    int cap_buf_frames;
    int play_buf_frames;
    int pending_frames;
    int pending_off;
    int prefill_frames;
    int32_t pending[UAC_PENDING_FRAMES * 2];
    int32_t capbuf[UAC_READ_FRAMES * 2];
    int32_t scope[UAC_SCOPE_FRAMES * 2];
    int scope_w;
    int scope_count;
    int scope_rate;
    uint64_t stream_frames;
    uint64_t session_bytes;
    uint64_t last_frames;
    double stream_t0;
    double last_stats;
    double last_data;
    double next_periodic;
    double last_log;
    double last_heartbeat;
    double connected_t0;
    int host_seen;
    int fade_pos;
    int fade_total;
    int xrun;
    int level;
} Backend;

extern Backend g;

/* ---- uac_gadget.c --------------------------------------------------- */
void uac_log(const char *fmt, ...);
int read_text(const char *path, char *buf, size_t n);
int write_text(const char *path, const char *value);
/* Create/truncate a regular runtime file (marker, heartbeat, pidfile) with
 * O_CREAT.  write_text() is intentionally sysfs-only: it must not create
 * nodes, and using it for /tmp files made the USB DAC guard silently fail. */
int write_runtime_text(const char *path, const char *value);
int path_exists(const char *path);
double now_s(void);
int stop_requested(void);
int take_reconnect(void);
void wake_worker(void);
int process_running(const char *name);
void ensure_adbd(void);
int usb_read_attr(const char *attr, char *buf, size_t n);
int usb_write_attr(const char *attr, const char *value);
int usb_switch_uac(void);
int usb_restore_adb(void);
int read_host_configured(void);
int read_usb_speed(void);
int read_charging(void);
int uac_card_present(void);
int ensure_uac_node(void);
int wait_uac_card(int timeout_ms);


/* ---- uac_guard.c ---------------------------------------------------- */
void guard_ensure(void);
void guard_stop(void);
void guard_reap(void);
int guard_heartbeat_start(void);
void guard_heartbeat_stop(void);

/* ---- uac_stream.c --------------------------------------------------- */
int pcm_setup(snd_pcm_t *pcm, unsigned rate, int buffer_ms,
              int *buf_frames, char *err, size_t errn);
int open_capture(unsigned rate, int buffer_ms, char *err, size_t errn);
int open_playback(const char *dev, unsigned rate, int buffer_ms,
                  char *err, size_t errn);
void close_playback(void);
void route_check(void);
void close_stream(void);
void stream_error(const char *msg);
void enter_stream(int rate, int bits);
void scope_reset(void);
void scope_push(const int32_t *frames, int count);
int capture_append(void);
int playback_write_pending(void);
int pump_stream(void);

/* ---- uac_events.c --------------------------------------------------- */
int netlink_open(void);
void netlink_close(void);
void handle_uac_event(const char *action, const char *format,
                      int freq, int bits);
void netlink_drain(void);

/* ---- usbdac_backend.c ----------------------------------------------- */
void activation_ready(void);
void host_check(void);
void update_stats(void);
int do_reconnect(void);
int take_reopen(void);
int poll_once(void);

#endif /* PLAYER_UAC_STATE_H */
