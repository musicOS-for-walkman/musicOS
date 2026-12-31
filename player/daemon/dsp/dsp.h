/* daemon/dsp/dsp.h - musicosd generic out-of-process DSP host & supervisor (RFC-0004).
 *
 * Threading & ownership invariants:
 *   - Control API (dsp_set_*, dsp_get_snapshot) runs on the daemon main loop
 *     within the <= 25 ms budget and NEVER blocks on child startup or IPC.
 *   - Supervisor thread exclusively owns provider child spawning, control-plane
 *     NDJSON RPC, SHM/socketpair creation, session reaping, and crash backoff.
 *     It NEVER acquires g_eng.mu.
 *   - Audio writer_thread calls dsp_host_*() with zero heap allocations, zero
 *     JSON parsing, and zero disk I/O.  On any single 50 ms watchdog timeout,
 *     POLLHUP, or frozen-spec violation, dsp_host immediately retires the
 *     session (never reusing its SHM) and switches to dry/libswresample fallback.
 */
#ifndef PLAYER_DAEMON_DSP_H
#define PLAYER_DAEMON_DSP_H

#include "shared/wire/dsp_proto.h"

#include <stddef.h>
#include <stdint.h>

typedef enum {
    DSP_STATE_OFF = 0,
    DSP_STATE_STARTING,
    DSP_STATE_IDLE,
    DSP_STATE_ACTIVE,
    DSP_STATE_BYPASSED,
    DSP_STATE_ERROR
} DspRuntimeState;

typedef enum {
    DSP_PARAM_BOOL = 0,
    DSP_PARAM_INT,
    DSP_PARAM_FLOAT,
    DSP_PARAM_ENUM
} DspParamType;

typedef struct {
    char key[49];
    char title[64];
    char unit[16];
    char group[32];
    DspParamType type;
    double min_val;
    double max_val;
    double step_val;
    double default_num;
    char default_str[32];
    int enum_count;
    char enum_values[DSP_MAX_ENUM][32];
    char enum_labels[DSP_MAX_ENUM][48];
    /* Current configured value */
    double val_num;
    char val_str[32];
} DspParamItem;

typedef struct {
    uint32_t rate;
    uint32_t ratio;
} DspRateRatioEntry;

typedef struct {
    uint32_t rate;
    uint32_t frames;
} DspBlockRateEntry;

typedef struct {
    char id[33];
    char title[64];
    char description[128];
    char group[32];
    int default_enabled;
    int enabled;
    int changes_output_rate;
    float headroom_db;
    int host_apply_headroom;
    int rate_count;
    uint32_t supported_rates[12];
    unsigned route_mask; /* bit 0=wired, 1=bt, 2=airplay, 3=sim */
    int ratio_count;
    DspRateRatioEntry rate_ratios[8];
    int param_count;
    DspParamItem params[DSP_MAX_PARAMS];
    /* Runtime effective status */
    char effective_state[16]; /* "active", "off", "bypassed" */
    char bypass_reason[32];
} DspEffectItem;

typedef struct {
    char id[33];
    char name[64];
    char version[32];
    char vendor[64];
    char exec_path[512];
    char lib_dir[512];
    int is_addon;
    int abi_standalone;
    int probed;
    /* Capabilities from dsp.hello */
    unsigned format_mask; /* bit 1=s32le, 2=f32le, 3=s16le */
    int fixed_mode;
    uint32_t min_block_frames;
    uint32_t max_block_frames;
    uint32_t preferred_block_frames;
    int block_rate_count;
    DspBlockRateEntry block_by_rate[12];
    int supports_drain;
    int realtime_safe_params;
    int effect_count;
    DspEffectItem effects[DSP_MAX_EFFECTS];
} DspProviderInfo;

typedef struct {
    int mix;
    int usbdac;
    int btsink;
} DspExtraRoutes;

typedef struct {
    int available;
    int enabled;
    char selected_provider[33];
    char active_provider[33];
    DspRuntimeState state;
    char bypass_reason[32];
    uint32_t latency_frames;
    int in_rate;
    int out_rate;
    int stream_channels;
    float headroom_db;
    char error[128];
    int provider_count;
    DspProviderInfo providers[DSP_MAX_PROVIDERS];
    DspExtraRoutes extra_routes;
} DspSnapshot;

/* ---- Supervisor lifecycle (daemon.c / daemon_poll.c / daemon_power.c) ---- */

void dsp_supervisor_start(void);
void dsp_supervisor_shutdown(void);
void dsp_supervisor_suspend(void);
void dsp_supervisor_tick(void);
void dsp_supervisor_reload_providers(const char *changed_id);

/* Consumes and returns 1 when a config change requires reopening the active
 * audio stream (e.g. needs_reopen: true or rate-changing toggle). */
int dsp_supervisor_take_reopen_needed(void);
/* Consumes and returns 1 when DSP state changed (for future dsp.changed). */
int dsp_supervisor_take_dirty(void);

/* ---- Control-plane API (non-blocking, <= 25 ms) ---- */

void dsp_get_snapshot(DspSnapshot *out);
const char *dsp_state_name(DspRuntimeState st);
int dsp_set_enabled(int enabled);
int dsp_select_provider(const char *provider_id);
int dsp_set_effect(const char *provider_id, const char *effect_id,
                   int has_enabled, int enabled, const char *params_json);
int dsp_reset_provider(const char *provider_id, const char *effect_id);
int dsp_set_extra_routes(int has_mix, int mix, int has_usbdac, int usbdac,
                         int has_btsink, int btsink);
void dsp_config_flush(void);

/* ---- Audio-engine RT API (audio.c / decoder.c / writer.c) ---- */

/* Lock-free in-memory lookup of expected overall rate_ratio and 32-bit
 * promotion at stream open. Never blocks on IPC. */
void dsp_host_query_output_spec(int src_rate, int channels, const char *route,
                                int *out_rate, int *rate_ratio,
                                int *promote_32bit);

void dsp_host_stream_open(int src_rate, int out_rate, int rate_ratio,
                          int channels, const char *route);
void dsp_host_stream_close(void);
void dsp_host_stream_close_route(const char *route);
int  dsp_host_route_active(const char *route);
void dsp_host_on_discontinuity(void);

size_t dsp_host_pending_in_frames(void);
long dsp_host_provider_latency_frames(void);

/* Process in_frames @ src_rate -> *out_frames_out @ out_rate (<= out_cap).
 * Returns 0 on success (including seamless dry/resampler fallback). */
int dsp_host_process(const int32_t *in, size_t in_frames,
                     int32_t *out, size_t out_cap, size_t *out_frames_out);

/* Flush pending fixed-block tail (zero-padded and trimmed to exact
 * pending_in * rate_ratio) plus bounded EOF drain if supported. */
int dsp_host_eof_flush(int32_t *out, size_t out_cap, size_t *out_frames_out);

/* Diagnostics for unit/integration tests. */
uint32_t dsp_host_active_session_id(void);
unsigned dsp_host_fault_count(void);
int dsp_host_in_fallback(void);

/* ---- Phase 3b optional extra-route bridges (dsp_routes.c) ---- */
void dsp_routes_register_mix(void);
void dsp_routes_unregister_mix(void);
void dsp_route_usbdac_open(int rate);
void dsp_route_usbdac_close(void);
void dsp_route_usbdac_discontinuity(void);
size_t dsp_route_usbdac_process(int32_t *pcm, size_t frames, size_t cap);
void dsp_route_btsink_open(int rate);
void dsp_route_btsink_close(void);
void dsp_route_btsink_discontinuity(void);
size_t dsp_route_btsink_process_s16(int16_t *pcm, size_t frames, size_t cap);

#endif /* PLAYER_DAEMON_DSP_H */
