/* airplayd/sender_setup.c - AirPlay 2 client identity detection & SETUP bplist builders. */
#define _GNU_SOURCE
#include "airplayd/sender_internal.h"
#include "airplayd/bplist.h"

#include <stdio.h>
#include <string.h>

void airplay_detect_client_identity(const char *release_path,
                                    char *name_out, size_t name_cap,
                                    char *model_out, size_t model_cap) {
    const char *name = "musicOS";
    const char *model = "musicOS";
    if (release_path && release_path[0]) {
        FILE *f = fopen(release_path, "re");
        if (f) {
            char line[160];
            while (fgets(line, sizeof(line), f)) {
                if (strncmp(line, "board=", 6) == 0) {
                    if (strstr(line, "WM1A")) {
                        name = "musicOS - WM1A";
                        model = "NW-WM1A";
                        break;
                    }
                    if (strstr(line, "ZX300")) {
                        name = "musicOS - ZX300A";
                        model = "NW-ZX300A";
                        break;
                    }
                } else if (strncmp(line, "device=", 7) == 0) {
                    if (strstr(line + 7, "wm1a")) {
                        name = "musicOS - WM1A";
                        model = "NW-WM1A";
                    } else if (strstr(line + 7, "zx300")) {
                        name = "musicOS - ZX300A";
                        model = "NW-ZX300A";
                    }
                }
            }
            fclose(f);
        }
    }
    if (name_out && name_cap > 0) snprintf(name_out, name_cap, "%s", name);
    if (model_out && model_cap > 0) snprintf(model_out, model_cap, "%s", model);
}

int airplay_build_setup_phase1(const AirplaySender *s,
                               uint8_t **out_bytes, size_t *out_len) {
    if (!s || !out_bytes || !out_len) return -1;
    const char *name = s->client_name[0] ? s->client_name : "musicOS";
    const char *model = s->client_model[0] ? s->client_model : "musicOS";

    BpNode *p1 = bp_dict();
    if (!p1) return -1;
    bp_dict_set(p1, "deviceID", bp_str(s->client_dev_id));
    bp_dict_set(p1, "macAddress", bp_str(s->client_dev_id));
    bp_dict_set(p1, "name", bp_str(name));
    bp_dict_set(p1, "model", bp_str(model));
    bp_dict_set(p1, "osName", bp_str("musicOS"));
    bp_dict_set(p1, "sourceVersion", bp_str("745.83"));
    bp_dict_set(p1, "sessionUUID", bp_str(s->session_uuid));
    bp_dict_set(p1, "timingPort", bp_uint(s->local_timing_port));
    bp_dict_set(p1, "timingProtocol", bp_str("NTP"));

    int rc = bp_encode(p1, out_bytes, out_len);
    bp_free(p1);
    return rc;
}

int airplay_build_setup_phase2(const AirplaySender *s,
                               uint8_t **out_bytes, size_t *out_len) {
    if (!s || !out_bytes || !out_len) return -1;
    uint8_t cookie[24];
    airplay_alac_cookie(cookie, AP_SPF, AP_RATE);

    BpNode *st = bp_dict();
    if (!st) return -1;
    bp_dict_set(st, "type", bp_uint(96));
    bp_dict_set(st, "audioFormat", bp_uint(0x40000));
    bp_dict_set(st, "audioMode", bp_str("default"));
    bp_dict_set(st, "sr", bp_uint(AP_RATE));
    bp_dict_set(st, "ct", bp_uint(2));
    bp_dict_set(st, "controlPort", bp_uint(s->local_ctrl_port));
    bp_dict_set(st, "isMedia", bp_bool(1));
    bp_dict_set(st, "latencyMin", bp_uint(11025));
    bp_dict_set(st, "latencyMax", bp_uint(88200));
    bp_dict_set(st, "shk", bp_data(s->shk, 32));
    bp_dict_set(st, "asc", bp_data(cookie, 24));
    bp_dict_set(st, "spf", bp_uint(AP_SPF));
    bp_dict_set(st, "supportsDynamicStreamID", bp_bool(0));
    bp_dict_set(st, "streamConnectionID", bp_uint(s->stream_conn_id));

    BpNode *streams = bp_array();
    BpNode *p2 = bp_dict();
    if (!streams || !p2) {
        bp_free(st);
        bp_free(streams);
        bp_free(p2);
        return -1;
    }
    bp_array_add(streams, st);
    bp_dict_set(p2, "streams", streams);

    int rc = bp_encode(p2, out_bytes, out_len);
    bp_free(p2);
    return rc;
}
