/* mf_events.h - typed event dispatch (ADR-0100 D4).
 *
 * The SDK parses every server event into one of the typed payloads below and
 * invokes the callback installed in MfConfig.on_event from inside mf_tick().
 * Page code never sees JsonVal, strstr or any raw protocol text.
 *
 * Borrowed pointers: the MfEvent passed to the callback, and every string
 * inside it, live only for that callback stack frame.  Copy anything you need
 * to keep (see ADR-0100 D2.3).
 *
 * Frozen: ADR-0100 Phase 2b (2026-12-13).  Phase 2a/2b exercised this
 * header from a headless CLI and a non-LVGL reference frontend; no
 * signature change was needed.  Changing it now requires a new ADR.
 */
#ifndef MUSICOS_FRONTEND_MF_EVENTS_H
#define MUSICOS_FRONTEND_MF_EVENTS_H

#include <stdbool.h>
#include <stdint.h>

#include "musicos_frontend/mf_types.h"
#include "musicos_frontend/mf_view.h"

typedef enum MfEventKind {
    MF_EV_NONE = 0,
    /* A complete view was published (initial hello or a resync commit). */
    MF_EV_VIEW_COMMITTED = 1,
    /* Sync state changed; u.sync carries the new state and reason. */
    MF_EV_SYNC_STATE = 2,
    /* Transport came up / went down. */
    MF_EV_CONNECTION = 3,
    MF_EV_PLAYBACK_STATE = 4,
    MF_EV_POSITION = 5,
    MF_EV_QUEUE_CHANGED = 6,
    MF_EV_VOLUME_CHANGED = 7,
    MF_EV_POWER_STATE = 8,
    /* The daemon asks the primary frontend to blank/unblank the panel.  The
     * SDK never answers this on its own: call mf_ack_screen() after the real
     * present_panel_off()/present_panel_on() completed (ADR-0100 non-goal). */
    MF_EV_SCREEN_TRANSITION = 9,
    /* Suspend/resume handshake: rebuild the presenter, then call
     * mf_ack_suspend_resume(). */
    MF_EV_SUSPEND_RESUME = 10,
    /* The daemon finished the handshake (acked=1) or gave up (acked=0). */
    MF_EV_SCREEN_APPLIED = 11,
    MF_EV_POWER_DIALOG = 12,
    MF_EV_BATTERY = 13,
    MF_EV_TOAST = 14,
    /* Terminal (or rejected) state of a previously submitted operation. */
    MF_EV_OP_RESULT = 15,
    MF_EV_LIBRARY_CHANGED = 16,
    /* Policy wake (power.wake): turn the panel back on, no ACK. */
    MF_EV_POWER_WAKE = 17,
    /* Async daemon job finished (op.finished event).  Distinct value: it used
     * to alias MF_EV_POWER_WAKE, which made a switch on the wake event read
     * the op_finished union member (found while wiring musicos-ctl --watch). */
    MF_EV_OP_FINISHED = 22,
    /* Decoded cover ready: either the answer to mf_artwork_resolve() or the
     * daemon's asynchronous artwork.ready push.  `path` is the cache file on
     * success and the requested source path on failure. */
    MF_EV_ARTWORK_READY = 18,
    /* Output route / mixer faders changed. */
    MF_EV_ROUTE_CHANGED = 19,
    /* Bluetooth adapter / peer state changed. */
    MF_EV_BT_CHANGED = 20,
    /* A peripheral domain was refreshed; read the payload from mf_view(). */
    MF_EV_EXT_STATUS = 21,
    /* Device confirmation modal requested by musicos-webd (ADR-0103). */
    MF_EV_WEB_CONFIRM = 23,
    /* Namespaced frontend custom preferences updated (RFC-0002). */
    MF_EV_FRONTEND_PREFS = 24
} MfEventKind;

/* Which peripheral domain MF_EV_EXT_STATUS refers to. */
typedef enum MfExtDomain {
    MF_EXT_STORAGE = 0,
    MF_EXT_BTSINK = 1,
    MF_EXT_USBDAC = 2,
    MF_EXT_EQ = 3,
    MF_EXT_DISPLAY = 4,
    MF_EXT_SETTINGS = 5,
    MF_EXT_LIBRARY = 6,
    MF_EXT_WIFI = 7,
    MF_EXT_REGION = 8,
    MF_EXT_AIRPLAY = 9,
    MF_EXT_WEB = 10,
    MF_EXT_OPT_USAGE = 11,
    MF_EXT_DSP = 12
} MfExtDomain;

typedef enum MfVolumeSource {
    MF_VOLUME_SOURCE_UNKNOWN = 0,
    MF_VOLUME_SOURCE_KEY = 1,
    MF_VOLUME_SOURCE_AVRCP = 2,
    MF_VOLUME_SOURCE_CLIENT = 3
} MfVolumeSource;

typedef struct MfEventViewCommitted {
    MfDirtyFlags dirty;
} MfEventViewCommitted;

typedef struct MfEventSync {
    MfSyncState state;
    MfSyncReason reason;
} MfEventSync;

typedef struct MfEventConnection {
    bool connected;
} MfEventConnection;

typedef struct MfEventPlayback {
    MfPlaybackView playback;
} MfEventPlayback;

typedef struct MfEventPosition {
    int64_t position_ms;
    int64_t duration_ms;
} MfEventPosition;

typedef struct MfEventQueue {
    MfQueueView queue;
} MfEventQueue;

typedef struct MfEventVolume {
    int32_t value;
    MfVolumeSource source;
} MfEventVolume;

typedef struct MfEventPower {
    MfPowerView power;
} MfEventPower;

typedef struct MfEventScreen {
    bool on;
    bool resume;                 /* power.wake carried resume:1 */
    uint32_t ack_id;             /* 0 for a policy wake that needs no ACK */
    int32_t timeout_ms;
    char name[32];               /* wire event name, e.g. "power.screen_off" */
} MfEventScreen;

typedef struct MfEventSuspend {
    uint32_t ack_id;
    char name[32];
} MfEventSuspend;

typedef struct MfEventScreenApplied {
    char event[32];
    uint32_t ack_id;
    bool acked;
} MfEventScreenApplied;

typedef struct MfEventDialog {
    bool open;
} MfEventDialog;

typedef struct MfEventBattery {
    bool present;
    int32_t capacity;
    int32_t voltage_mv;
    bool charging;
} MfEventBattery;

typedef struct MfEventToast {
    char text[MF_MAX_TOAST];
    int32_t level;
} MfEventToast;

typedef struct MfEventOpResult {
    MfOpId op_id;
    MfOpState state;
    int32_t error_code;
    char error_name[32];
    char message[MF_MAX_MESSAGE];
} MfEventOpResult;

typedef struct MfEventLibrary {
    MfLibrarySummaryView library;
} MfEventLibrary;

typedef struct MfEventOpFinished {
    char op_id[MF_MAX_TRACK_UID];
    bool ok;
} MfEventOpFinished;

typedef struct MfEventArtwork {
    char path[MF_MAX_PATH];        /* cache file, or the source path on failure */
    char source_path[MF_MAX_PATH]; /* the path passed to mf_artwork_resolve() */
    int32_t side;
    int32_t width;
    int32_t height;
    bool ready;                    /* false: the daemon has no cover / failed */
} MfEventArtwork;

typedef struct MfEventRoute {
    MfRouteView route;
} MfEventRoute;

typedef struct MfEventBt {
    MfBtView bt;
} MfEventBt;

typedef struct MfEventExt {
    MfExtDomain domain;
    MfDirtyFlags dirty;
} MfEventExt;

typedef struct MfEventWake {
    bool resume;
} MfEventWake;

typedef struct MfEventWebConfirm {
    char confirm_id[48];
    char kind[16];
    char name[64];
    char scopes[64];
    char code[16];
    char source[64];
    int32_t ttl_s;
} MfEventWebConfirm;

typedef struct MfEventFrontendPrefs {
    char ns[32];
} MfEventFrontendPrefs;

typedef union MfEventData {
    MfEventViewCommitted view_committed;
    MfEventSync sync;
    MfEventConnection connection;
    MfEventPlayback playback;
    MfEventPosition position;
    MfEventQueue queue;
    MfEventVolume volume;
    MfEventPower power;
    MfEventScreen screen;
    MfEventWake wake;
    MfEventSuspend suspend;
    MfEventScreenApplied screen_applied;
    MfEventDialog dialog;
    MfEventBattery battery;
    MfEventToast toast;
    MfEventOpResult op_result;
    MfEventLibrary library;
    MfEventOpFinished op_finished;
    MfEventArtwork artwork;
    MfEventRoute route;
    MfEventBt bt;
    MfEventExt ext;
    MfEventWebConfirm web_confirm;
    MfEventFrontendPrefs frontend_prefs;
} MfEventData;

typedef struct MfEvent {
    MfEventKind kind;
    uint32_t seq;
    MfEventData u;
} MfEvent;

/* Called only from inside mf_tick() (and from mf_open() while the initial
 * hello is applied).  `ev` and all its strings are borrowed for this frame. */
typedef void (*MfEventFn)(void *user_ctx, const MfEvent *ev);

#endif /* MUSICOS_FRONTEND_MF_EVENTS_H */
