/* core/rpc_route.c - output routing and mixer faders over the control plane.
 *
 * Split from rpc_methods.c (A10 line ceiling): the frontend's volume popup and
 * route sheet read this, and the daemon owns both the route and the mixer.
 */
#define _GNU_SOURCE
#include "daemon/rpc/rpc_internal.h"

#include <limits.h>
#include <string.h>
#include <unistd.h>

#include "daemon/audio/audio.h"
#include "daemon/audio/audio_settings.h"
#include "daemon/audio/mix.h"
#include "daemon/core/route.h"

static void fail(const char **code, const char **msg, const char *c,
                 const char *m) {
    if (code) *code = c;
    if (msg) *msg = m;
}

int rpc_m_route_get(RpcServer *srv, RpcClient *c, const JsonVal *params,
                       JsonWriter *out, const char **code, const char **msg) {
    (void)c; (void)params; (void)code; (void)msg;
    json_obj_open(out, NULL);
    json_str(out, "pcm", audio_pcm_device());
    json_str(out, "bt_output", srv->core->bt_output);
    json_int(out, "headphone", srv->core->headphone);
    json_int(out, "external", audio_external_output_active());
    json_int(out, "sink_mode", audio_sink_mode());
    /* The volume popup shows both faders; the daemon owns the mixer state. */
    json_obj_open(out, "mix");
    json_int(out, "local", audio_mix_fader(MIX_SRC_LOCAL));
    json_int(out, "external", audio_mix_fader(MIX_SRC_EXTERNAL));
    json_obj_close(out);
    /* The volume popup's mixer section: active flag and the externally visible
     * PCM format.  Read-only projections (ADR-0100 Phase 3d). */
    json_int(out, "mix_active", audio_mix_active());
    json_int(out, "mix_bits", audio_settings_mix_bits());
    json_int(out, "mix_rate", audio_settings_mix_rate());
    json_obj_close(out);
    return 0;
}


/* Mix faders: the volume popup drives per-source gains; the daemon owns the
 * mixer, so the frontend only names the source and the Q20 gain. */
int rpc_m_route_set_mix(RpcServer *srv, RpcClient *c, const JsonVal *params,
                           JsonWriter *out, const char **code,
                           const char **msg) {
    (void)c;
    long long source = json_int_or(params ? json_get(params, "source") : NULL, -1);
    long long gain = json_int_or(params ? json_get(params, "gain_q20") : NULL,
                                 LLONG_MIN);
    if (source < 0 || source >= (long long)MIX_SRC_COUNT || gain == LLONG_MIN) {
        fail(code, msg, "BAD_PARAMS", "source and gain_q20 are required");
        return -1;
    }
    core_set_mix_fader(srv->core, (int)source, (int)gain);
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_int(out, "source", source);
    json_int(out, "gain_q20", gain);
    json_obj_close(out);
    return 0;
}


int rpc_m_audio_set_mix(RpcServer *srv, RpcClient *c, const JsonVal *params,
                        JsonWriter *out, const char **code,
                        const char **msg) {
    (void)srv; (void)c;
    const JsonVal *v = params ? json_get(params, "on") : NULL;
    if (!v) {
        fail(code, msg, "BAD_PARAMS", "on is required");
        return -1;
    }
    int on = (int)json_int_or(v, 1);
    if (audio_settings_mix_write(on) != 0) {
        fail(code, msg, "IO_ERROR", "cannot save audio.conf");
        return -1;
    }
    json_obj_open(out, NULL);
    json_bool(out, "on", on);
    json_obj_close(out);
    return 0;
}

/* The sound-settings page edits the mixer format; the daemon owns the mixer,
 * so the writes go here (audio_settings_*_write reopens the device). */
int rpc_m_audio_set_mix_format(RpcServer *srv, RpcClient *c,
                               const JsonVal *params, JsonWriter *out,
                               const char **code, const char **msg) {
    (void)srv; (void)c;
    int rc = 0;
    const JsonVal *bits = params ? json_get(params, "bits") : NULL;
    const JsonVal *rate = params ? json_get(params, "rate") : NULL;
    if (!bits && !rate) {
        fail(code, msg, "BAD_PARAMS", "bits or rate is required");
        return -1;
    }
    if (bits) {
        if (bits->type != JSON_NUM) {
            fail(code, msg, "BAD_PARAMS", "bits must be a number");
            return -1;
        }
        if (audio_settings_mix_bits_write((int)bits->num) != 0) rc = -1;
    }
    if (rate) {
        if (rate->type != JSON_NUM) {
            fail(code, msg, "BAD_PARAMS", "rate must be a number");
            return -1;
        }
        if (audio_settings_mix_rate_write((int)rate->num) != 0) rc = -1;
    }
    if (rc != 0) {
        fail(code, msg, "IO_ERROR", "mixer format rejected");
        return -1;
    }
    json_obj_open(out, NULL);
    json_int(out, "bits", audio_settings_mix_bits());
    json_int(out, "rate", audio_settings_mix_rate());
    json_obj_close(out);
    return 0;
}

const RpcMethod rpc_route_methods[] = {
    { "route.get", rpc_m_route_get },
    { "route.set_mix", rpc_m_route_set_mix },
    { "audio.set_mix_format", rpc_m_audio_set_mix_format },
    { NULL, NULL },
};
