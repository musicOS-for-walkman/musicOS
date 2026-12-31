/* daemon/dsp/dsp_internal.h - private structs & helpers shared inside daemon/dsp/. */
#ifndef PLAYER_DAEMON_DSP_INTERNAL_H
#define PLAYER_DAEMON_DSP_INTERNAL_H

#include "daemon/dsp/dsp.h"
#include "shared/wire/dsp_shm.h"
#include "shared/wire/json.h"

#include <pthread.h>

#define DSP_ROUTE_WIRED   (1u << 0)
#define DSP_ROUTE_BT      (1u << 1)
#define DSP_ROUTE_AIRPLAY (1u << 2)
#define DSP_ROUTE_SIM     (1u << 3)
#define DSP_ROUTE_MIX     (1u << 4)
#define DSP_ROUTE_USBDAC  (1u << 5)
#define DSP_ROUTE_BTSINK  (1u << 6)
#define DSP_ROUTE_ALL     (DSP_ROUTE_WIRED | DSP_ROUTE_BT | DSP_ROUTE_AIRPLAY | \
                           DSP_ROUTE_SIM | DSP_ROUTE_MIX | DSP_ROUTE_USBDAC | DSP_ROUTE_BTSINK)

#define DSP_RETIRED_MAX   16
#define DSP_UID_GID       3021

/* Immutable data-plane session handle handed from supervisor -> writer_thread.
 * Once writer_thread detects ANY timeout, POLLHUP, provider error, or
 * frozen-spec violation, it sets retired=1 and moves the session into the
 * retired queue so its SHM is NEVER written to again. */
typedef struct {
    uint32_t session_id;
    DspPcmFormat format;
    uint32_t in_rate;
    uint32_t out_rate;
    uint32_t rate_ratio;
    uint32_t channels;
    uint32_t fixed_block_frames;
    uint32_t max_frames;
    int supports_drain;
    int host_apply_headroom;
    float headroom_linear;
    int data_fd;
    DspShmRegion shm;
    uint32_t seq;
    uint64_t param_gen;
    uint32_t latency_frames;
    int retired;
} DspDataSession;

/* Compact lock-protected capability cache read by audio.c at stream open
 * without blocking on supervisor IPC. */
typedef struct {
    int enabled;
    int has_provider;
    unsigned extra_route_mask; /* opt-in bits: DSP_ROUTE_MIX / USBDAC / BTSINK */
    int effect_count;
    struct {
        int enabled;
        int changes_output_rate;
        unsigned route_mask;
        int rate_count;
        uint32_t supported_rates[12];
        int ratio_count;
        DspRateRatioEntry rate_ratios[8];
    } effects[DSP_MAX_EFFECTS];
} DspSpecCache;

/* Saved user intent for one effect (survives provider absence/restart). */
typedef struct {
    char id[33];
    int has_enabled;
    int enabled;
    int param_count;
    struct {
        char key[49];
        int is_str;
        double num;
        char str[32];
    } params[DSP_MAX_PARAMS];
} DspSavedEffect;

typedef struct {
    char id[33];
    int effect_count;
    DspSavedEffect effects[DSP_MAX_EFFECTS];
} DspSavedProvider;

typedef struct {
    int enabled;
    char selected_provider[33];
    DspExtraRoutes extra_routes;
    int saved_count;
    DspSavedProvider saved[DSP_MAX_PROVIDERS];
} DspConfig;

/* Supervisor command bitmask (coalesced under g_dsp_state_mu). */
#define DSP_CMD_RECONCILE   (1u << 0) /* enable/disable/select/warm */
#define DSP_CMD_STREAM_OPEN (1u << 1)
#define DSP_CMD_STREAM_CLOSE (1u << 2)
#define DSP_CMD_SET_CONFIG  (1u << 3)
#define DSP_CMD_FAULT       (1u << 4)
#define DSP_CMD_SUSPEND     (1u << 5)
#define DSP_CMD_SHUTDOWN    (1u << 6)

/* ---- dsp_registry.c ---- */
unsigned dsp_route_bit(const char *route);
int dsp_registry_discover(DspProviderInfo *out, int max_providers);
int dsp_registry_parse_hello(DspProviderInfo *p, const JsonVal *root);
void dsp_registry_apply_effect_states(DspProviderInfo *p, const JsonVal *states_arr);

/* ---- dsp_config.c ---- */
void dsp_config_load(DspConfig *cfg);
void dsp_config_save_now(const DspConfig *cfg);
void dsp_config_apply_to_provider(const DspConfig *cfg, DspProviderInfo *p);
void dsp_config_capture_provider(DspConfig *cfg, const DspProviderInfo *p);
int dsp_config_apply_effect_json(DspProviderInfo *p, const char *effect_id,
                                 int has_enabled, int enabled,
                                 const char *params_json);
void dsp_config_reset_provider_defaults(DspProviderInfo *p, const char *effect_id);
void dsp_config_write_effects_json(JsonWriter *w, const DspProviderInfo *p);
void dsp_config_build_spec_cache(int enabled, const DspExtraRoutes *extra,
                                 const DspProviderInfo *p, DspSpecCache *sc);
int dsp_route_opt_in_allowed(const DspExtraRoutes *r, const char *route);
const char *dsp_route_bypass_reason(const char *route);

/* ---- dsp_host.c <-> dsp_supervisor.c bridge ---- */
void dsp_host_reset_globals(void);
void dsp_host_update_spec_cache(const DspSpecCache *cache);
void dsp_host_publish_session(DspDataSession *sess);
DspDataSession *dsp_host_take_active_session(void);
int dsp_host_pop_retired_sessions(DspDataSession **out, int max_out);
void dsp_host_destroy_session(DspDataSession *s);

/* ---- dsp_ipc.c (child process & control-plane RPC, supervisor thread only) ---- */
typedef struct {
    pid_t pid;
    int ctrl_fd;
    DspCtrlConn ctrl;
    long long next_rpc_id;
    uint32_t next_session_id;
    uint32_t open_session_id;
} DspChildProc;

void dsp_ipc_init(DspChildProc *ch);
void dsp_ipc_stop_child(DspChildProc *ch, int graceful);
int dsp_ipc_spawn_and_hello(DspChildProc *ch, const DspProviderInfo *prov,
                            int (*is_cancelled)(void *ctx), void *ctx,
                            DspProviderInfo *parsed_out);
DspDataSession *dsp_ipc_open_session(DspChildProc *ch, const DspProviderInfo *snap,
                                     int in_rate, int out_rate, int ratio, int channels,
                                     const char *route, uint64_t param_gen,
                                     DspProviderInfo *states_target, float *headroom_out);
int dsp_ipc_close_session(DspChildProc *ch, uint32_t session_id);
int dsp_ipc_set_config(DspChildProc *ch, const DspProviderInfo *snap, uint64_t param_gen,
                       DspProviderInfo *states_target, int *needs_reopen_out);

/* Called by dsp_host.c from writer_thread to wake supervisor asynchronously. */
void dsp_supervisor_notify_stream_open(int src_rate, int out_rate, int rate_ratio,
                                       int channels, const char *route);
void dsp_supervisor_notify_stream_close(void);
void dsp_supervisor_notify_fault(uint32_t session_id, const char *reason);

#endif /* PLAYER_DAEMON_DSP_INTERNAL_H */
