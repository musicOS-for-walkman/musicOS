/* core/rpc_usbdac.c - USB DAC mode over the control plane.
 *
 * The daemon owns the gadget: a frontend can query the status page and toggle
 * the mode, but never touches configfs or the UAC streams.  On the desktop
 * build usbdac/sim.c answers, so the page is developed against the same API.
 */
#define _GNU_SOURCE
#include "daemon/rpc/rpc_internal.h"

#include <stdio.h>
#include <string.h>

#include "daemon/usbdac/backend.h"
#include "shared/usbdac_status.h"

static void fail(const char **code, const char **msg, const char *c,
                 const char *m) {
    if (code) *code = c;
    if (msg) *msg = m;
}

static const char *dac_state_name(UsbDacState st) {
    switch (st) {
    case USB_DAC_OFF: return "off";
    case USB_DAC_CONNECTING: return "connecting";
    case USB_DAC_READY: return "ready";
    case USB_DAC_STREAMING: return "streaming";
    case USB_DAC_DISCONNECTED: return "disconnected";
    case USB_DAC_ERROR: return "error";
    default: return "unknown";
    }
}

static void write_status(JsonWriter *out, const UsbDacStatus *s) {
    json_obj_open(out, NULL);
    json_bool(out, "available", usbdac_backend_available() != 0);
    json_str(out, "state", dac_state_name(s->state));
    json_str(out, "host", s->host);
    json_int(out, "usb_speed", s->usb_speed);
    json_int(out, "uptime_s", s->uptime_s);
    json_int(out, "charging", s->charging);
    json_int(out, "rate", s->rate);
    json_int(out, "bits", s->bits);
    json_int(out, "channels", s->channels);
    json_str(out, "format", s->format);
    json_int(out, "buffer_ms", s->buffer_ms);
    json_int(out, "latency_ms", s->latency_ms);
    json_int(out, "level", s->level);
    json_int(out, "xrun", s->xrun);
    json_int(out, "data_mb", s->data_mb);
    json_str(out, "alt", s->alt);
    json_str(out, "endpoint", s->endpoint);
    json_str(out, "host_detail", s->host_detail);
    json_str(out, "error", s->error);
    json_obj_close(out);
}

static int m_usbdac_get(RpcServer *srv, RpcClient *c, const JsonVal *params,
                        JsonWriter *out, const char **code,
                        const char **msg) {
    (void)srv; (void)c; (void)params; (void)code; (void)msg;
    UsbDacStatus st;
    memset(&st, 0, sizeof(st));
    usbdac_backend_get_status(&st);
    write_status(out, &st);
    return 0;
}

static int m_usbdac_scope(RpcServer *srv, RpcClient *c, const JsonVal *params,
                          JsonWriter *out, const char **code,
                          const char **msg) {
    (void)srv; (void)c; (void)code; (void)msg;
    int max_frames = (int)json_int_or(params ? json_get(params, "frames") : NULL,
                                      512);
    if (max_frames < 64) max_frames = 64;
    if (max_frames > 2048) max_frames = 2048;
    int32_t frames[2048 * 2];
    int rate = 0, channels = 0;
    int n = usbdac_backend_read_scope(frames, max_frames, &rate, &channels);
    if (n < 0) n = 0;
    json_obj_open(out, NULL);
    json_int(out, "rate", rate);
    json_int(out, "channels", channels ? channels : 2);
    json_arr_open(out, "frames");
    for (int i = 0; i < n; i++) {
        json_int(out, NULL, frames[i * 2]);
        json_int(out, NULL, frames[i * 2 + 1]);
    }
    json_arr_close(out);
    json_obj_close(out);
    return 0;
}

static int m_usbdac_set_buffer(RpcServer *srv, RpcClient *c,
                               const JsonVal *params, JsonWriter *out,
                               const char **code, const char **msg) {
    (void)srv; (void)c;
    int ms = (int)json_int_or(params ? json_get(params, "ms") : NULL, -1);
    if (ms < 1 || ms > 500) {
        if (code) *code = "BAD_PARAMS";
        if (msg) *msg = "ms must be 1..500";
        return -1;
    }
    int got = usbdac_backend_set_buffer_ms(ms);
    if (got < 0) {
        if (code) *code = "IO_ERROR";
        if (msg) *msg = "cannot change the USB DAC buffer";
        return -1;
    }
    json_obj_open(out, NULL);
    json_int(out, "buffer_ms", got);
    json_obj_close(out);
    return 0;
}

static int m_usbdac_set(RpcServer *srv, RpcClient *c, const JsonVal *params,
                        JsonWriter *out, const char **code,
                        const char **msg) {
    (void)c;
    const JsonVal *v = params ? json_get(params, "on") : NULL;
    if (!v) {
        fail(code, msg, "BAD_PARAMS", "on is required");
        return -1;
    }
    int on = (int)json_int_or(v, 1);
    UsbDacStatus st;
    /* The backend reports 0 = already in that state, 1 = switched; only a
     * negative return is a failure. */
    /* The daemon owns the PCM: it stops local playback and hands the DAC over
     * (or gives it back) around the backend call. */
    int rc;
    if (on) {
        rc = srv->ud_enter ? srv->ud_enter(srv->ud_ctx)
                           : usbdac_backend_activate();
    } else {
        rc = srv->ud_leave ? srv->ud_leave(srv->ud_ctx)
                           : usbdac_backend_deactivate();
    }
    usbdac_backend_get_status(&st);
    write_status(out, &st);
    return rc < 0 ? -1 : 0;
}

const RpcMethod rpc_usbdac_methods[] = {
    { "usbdac.get", m_usbdac_get },
    { "usbdac.scope", m_usbdac_scope },
    { "usbdac.set", m_usbdac_set },
    { "usbdac.set_buffer", m_usbdac_set_buffer },
    { NULL, NULL },
};
