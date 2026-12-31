/* SPDX-License-Identifier: MIT */
/* mf_dsp.h - generic external audio DSP provider view & commands (RFC-0004).
 *
 * Pure ISO C99 public header (zero JsonVal, daemon, ALSA, FFmpeg, or LVGL
 * dependencies).  All exported symbols are `mf_`-prefixed (A11/A12).
 */
#ifndef MUSICOS_FRONTEND_MF_DSP_H
#define MUSICOS_FRONTEND_MF_DSP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "musicos_frontend/mf_types.h"

#define MF_DSP_MAX_PROVIDERS 8
#define MF_DSP_MAX_EFFECTS   8
#define MF_DSP_MAX_PARAMS    16
#define MF_DSP_MAX_ENUM      8

typedef enum MfDspParamType {
    MF_DSP_PARAM_BOOL = 0,
    MF_DSP_PARAM_INT = 1,
    MF_DSP_PARAM_FLOAT = 2,
    MF_DSP_PARAM_ENUM = 3
} MfDspParamType;

typedef struct MfDspParamDesc {
    char key[49];
    char title[64];
    char unit[16];
    char group[32];
    MfDspParamType type;
    double min_val;
    double max_val;
    double step_val;
    double default_num;
    char default_str[32];
    int32_t enum_count;
    char enum_values[MF_DSP_MAX_ENUM][32];
    char enum_labels[MF_DSP_MAX_ENUM][48];
    double val_num;
    char val_str[32];
} MfDspParamDesc;

typedef struct MfDspEffectView {
    char id[33];
    char title[64];
    char description[128];
    char group[32];
    bool enabled;
    bool default_enabled;
    bool changes_output_rate;
    char effective_state[16]; /* "active", "off", "bypassed" */
    char bypass_reason[32];   /* "", "unsupported_format", "route_unsupported", ... */
    double headroom_db;
    int32_t param_count;
    MfDspParamDesc params[MF_DSP_MAX_PARAMS];
} MfDspEffectView;

typedef struct MfDspProviderView {
    char id[33];
    char name[64];
    char version[32];
    char vendor[64];
    bool is_addon;
    bool probed;
    int32_t effect_count;
    MfDspEffectView effects[MF_DSP_MAX_EFFECTS];
} MfDspProviderView;

typedef struct MfDspRoutes {
    bool mix;
    bool usbdac;
    bool btsink;
} MfDspRoutes;

typedef struct MfDspAddonView {
    char pending[16];     /* "none", "install", "remove" */
    char provider_id[33];
    char file[64];
    int64_t size;
    bool busy;
    char result[16];      /* "none", "installed", "removed", "discarded", "failed" */
    int32_t result_seq;
    char error[128];
} MfDspAddonView;

typedef struct MfDspView {
    bool present;
    bool available;
    bool enabled;
    char selected_provider[33];
    char active_provider[33];
    char state[16];           /* "off", "starting", "idle", "active", "bypassed", "error" */
    char bypass_reason[32];
    uint32_t latency_frames;
    double latency_ms;
    int32_t in_rate;
    int32_t out_rate;
    int32_t stream_channels;
    double headroom_db;
    char error[128];
    int32_t provider_count;
    MfDspProviderView providers[MF_DSP_MAX_PROVIDERS];
    MfDspRoutes routes;
    MfDspAddonView addon;
} MfDspView;

typedef struct MfDspParamSet {
    const char *key;
    MfDspParamType type;
    bool bval;
    int32_t ival;
    double fval;
    const char *sval;
} MfDspParamSet;

/* Borrowed pointer to the last received DSP snapshot (NULL before first reply). */
const MfDspView *mf_dsp_view(const MfClient *mf);

/* Request fresh `dsp.get` snapshot (delivers MF_EV_EXT_STATUS / MF_EXT_DSP). */
MfError mf_dsp_refresh(MfClient *mf);

/* Toggle master DSP enable (`dsp.set_enabled`). */
MfError mf_cmd_dsp_set_enabled(MfClient *mf, bool enabled, MfOpId *op_out);

/* Select active provider (`dsp.select`). */
MfError mf_cmd_dsp_select(MfClient *mf, const char *provider_id,
                          MfOpId *op_out);

/* Update one effect's enable flag and/or typed parameter map (`dsp.set_effect`). */
MfError mf_cmd_dsp_set_effect(MfClient *mf, const char *provider_id,
                              const char *effect_id, bool has_enabled,
                              bool enabled, const MfDspParamSet *params,
                              int param_count, MfOpId *op_out);

/* Reset one effect (when effect_id != NULL) or whole provider (`dsp.reset`). */
MfError mf_cmd_dsp_reset(MfClient *mf, const char *provider_id,
                         const char *effect_id, MfOpId *op_out);

/* Update optional extra-route DSP opt-in flags (`dsp.set_routes`).
 * Pass <0 to leave a route unchanged, 0 to disable, >0 to enable. */
MfError mf_cmd_dsp_set_routes(MfClient *mf, int mix, int usbdac, int btsink,
                              MfOpId *op_out);

/* Confirm or cancel+delete a pending DSP add-on drop-in (`dsp.addon_decide`).
 * Restricted to `primary` / `controller` roles. */
MfError mf_cmd_dsp_addon_decide(MfClient *mf, const char *provider_id,
                                const char *action, bool confirm,
                                MfOpId *op_out);

/* Directly uninstall an installed third-party DSP add-on (`dsp.addon_remove`).
 * Restricted to `primary` / `controller` roles. */
MfError mf_cmd_dsp_addon_remove(MfClient *mf, const char *provider_id,
                                MfOpId *op_out);

#endif /* MUSICOS_FRONTEND_MF_DSP_H */
