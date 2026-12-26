/* audio/volume_cal.c - see audio/volume_cal.h.
 *
 * One small text file per output route:
 *
 *   version=1
 *   points=121
 *   ref_step=40
 *   db=0.000000,0.512000,...
 *
 * The file lives next to volume.conf so it follows the same /opt3/musicOS/data
 * backup and reset rules.  It is deliberately human readable: the objective
 * sweep and the in-device calibration must be comparable when debugging.
 */
#define _GNU_SOURCE
#include "daemon/audio/volume_cal.h"

#include "shared/fsutil.h"
#include "shared/log.h"
#include "shared/pathcfg.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const k_route_name[VOLUME_CAL_ROUTE_COUNT] = {
    "@i18n:CAL_35_NORMAL",
    "@i18n:CAL_35_HIGH",
    "@i18n:CAL_44_NORMAL",
    "@i18n:CAL_44_HIGH",
};

static const char *const k_route_key[VOLUME_CAL_ROUTE_COUNT] = {
    "se_lg",
    "se_hg",
    "btl_50",
    "btl_100",
};

const char *volume_cal_route_name(VolumeCalRoute route) {
    if (route < 0 || route >= VOLUME_CAL_ROUTE_COUNT) return "@i18n:CAL_UNKNOWN";
    return k_route_name[route];
}

const char *volume_cal_route_key(VolumeCalRoute route) {
    if (route < 0 || route >= VOLUME_CAL_ROUTE_COUNT) return "unknown";
    return k_route_key[route];
}

/* The UI volume is now the DAC master-volume raw step: 0..120.  These helpers
 * stay for callers that still spell the value as "UI volume"; they are the
 * identity, with the range clamped. */
int volume_cal_ui_to_raw(int ui_volume) {
    if (ui_volume < 0) ui_volume = 0;
    if (ui_volume > VOLUME_CAL_POINTS - 1) ui_volume = VOLUME_CAL_POINTS - 1;
    return ui_volume;
}

int volume_cal_raw_to_ui(int raw_step) {
    return volume_cal_ui_to_raw(raw_step);
}

int volume_cal_master_pct(int raw_step) {
    int raw = volume_cal_ui_to_raw(raw_step);
    /* Round to nearest so a migrated volume lands on the Master percentage the
     * pre-ADR-0083 build wrote for the same DAC step (42 raw -> 35%). */
    return (raw * 100 + (VOLUME_CAL_POINTS - 1) / 2) / (VOLUME_CAL_POINTS - 1);
}

static int route_path(VolumeCalRoute route, char *out, size_t cap) {
    if (route < 0 || route >= VOLUME_CAL_ROUTE_COUNT) return -1;
    snprintf(out, cap, "%s/volume_cal_%s.conf", music_config_dir(),
             k_route_key[route]);
    return 0;
}

int volume_cal_curve_valid(const VolumeCalCurve *curve) {
    if (!curve || !curve->valid) return 0;
    if (curve->ref_step < 0 || curve->ref_step >= VOLUME_CAL_POINTS) return 0;
    for (int i = 0; i < VOLUME_CAL_POINTS; i++)
        if (!isfinite(curve->db[i])) return 0;
    return 1;
}

int volume_cal_build(const double *deltas, int count, int base_step,
                     int seg_step, VolumeCalCurve *out) {
    if (!deltas || !out || count <= 0 || seg_step <= 0 || base_step < 0)
        return -1;
    if (base_step + count * seg_step > 120) return -1;
    for (int i = 0; i < count; i++)
        if (!isfinite(deltas[i])) return -1;

    memset(out, 0, sizeof(*out));
    out->valid = 1;
    out->ref_step = base_step;
    out->db[base_step] = 0.0;

    /* Measured segments: the level rises by deltas[i] over seg_step steps. */
    for (int s = 0; s < count; s++) {
        int start = base_step + s * seg_step;
        double per_step = deltas[s] / (double)seg_step;
        if (deltas[s] < 0.0)
            LOG_I("volume_cal", "negative segment delta %.3f at step %d\n",
                  deltas[s], start);
        for (int j = 1; j <= seg_step; j++)
            out->db[start + j] = out->db[start] + per_step * (double)j;
    }

    /* Below the first measured anchor, assume the first segment's slope.
     * Above the last measured anchor, assume the last segment's slope.  The
     * in-device tool starts at step 40 (safer listening level); the objective
     * sweep can replace the extrapolated low end later. */
    if (base_step > 0) {
        double per_step = deltas[0] / (double)seg_step;
        for (int v = base_step - 1; v >= 0; v--)
            out->db[v] = out->db[v + 1] - per_step;
    }
    int last = base_step + count * seg_step;
    if (last < 120) {
        double per_step = deltas[count - 1] / (double)seg_step;
        for (int v = last + 1; v <= 120; v++)
            out->db[v] = out->db[v - 1] + per_step;
    }

    for (int v = 0; v <= 120; v++) {
        if (!isfinite(out->db[v])) {
            out->valid = 0;
            return -1;
        }
    }
    return 0;
}

int volume_cal_load(VolumeCalRoute route, VolumeCalCurve *out) {
    if (!out) return -1;
    memset(out, 0, sizeof(*out));

    char path[512];
    if (route_path(route, path, sizeof(path)) != 0) return -1;
    char text[8192];
    if (fsutil_read_text(path, text, sizeof(text)) < 0) return -1;

    int version = 0, points = 0, ref = VOLUME_CAL_ANCHOR_BASE;
    int have_db = 0, n = 0;
    double db[VOLUME_CAL_POINTS];

    char *p = text;
    while (*p) {
        char *nl = strchr(p, '\n');
        if (!nl) nl = p + strlen(p);
        char keep = *nl;
        *nl = 0;

        char *key = NULL, *val = NULL;
        if (fsutil_split_kv(p, &key, &val) == 0) {
            if (!strcmp(key, "version")) {
                version = atoi(val);
            } else if (!strcmp(key, "points")) {
                points = atoi(val);
            } else if (!strcmp(key, "ref_step")) {
                ref = atoi(val);
            } else if (!strcmp(key, "db")) {
                char *q = val;
                while (*q && n < VOLUME_CAL_POINTS) {
                    char *end = NULL;
                    double d = strtod(q, &end);
                    if (end == q) break;
                    db[n++] = d;
                    q = end;
                    while (*q == ',' || *q == ' ' || *q == '\t') q++;
                }
                have_db = 1;
            }
        }

        if (!keep) break;
        p = nl + 1;
    }

    if (version != 1 || points != VOLUME_CAL_POINTS || !have_db ||
        n != VOLUME_CAL_POINTS)
        return -1;
    if (ref < 0 || ref >= VOLUME_CAL_POINTS) return -1;

    out->valid = 1;
    out->ref_step = ref;
    for (int i = 0; i < VOLUME_CAL_POINTS; i++) {
        if (!isfinite(db[i])) {
            memset(out, 0, sizeof(*out));
            return -1;
        }
        out->db[i] = db[i];
    }
    return 0;
}

int volume_cal_save(VolumeCalRoute route, const VolumeCalCurve *curve) {
    if (!volume_cal_curve_valid(curve)) return -1;

    char path[512];
    if (route_path(route, path, sizeof(path)) != 0) return -1;

    char buf[4096];
    int off = snprintf(buf, sizeof(buf),
                       "version=1\npoints=%d\nref_step=%d\ndb=",
                       VOLUME_CAL_POINTS, curve->ref_step);
    if (off < 0 || (size_t)off >= sizeof(buf)) return -1;
    for (int i = 0; i < VOLUME_CAL_POINTS; i++) {
        int w = snprintf(buf + off, sizeof(buf) - (size_t)off, "%s%.6f",
                         i ? "," : "", curve->db[i]);
        if (w < 0 || (size_t)w >= sizeof(buf) - (size_t)off) return -1;
        off += w;
    }
    int w = snprintf(buf + off, sizeof(buf) - (size_t)off, "\n");
    if (w < 0 || (size_t)w >= sizeof(buf) - (size_t)off) return -1;
    off += w;

    (void)fsutil_mkdir_p(music_config_dir());
    if (fsutil_write_atomic(path, buf, (size_t)off) != 0) {
        LOG_I("volume_cal", "cannot save %s\n", path);
        return -1;
    }
    LOG_I("volume_cal", "saved %s (%d points, ref=%d)\n", path,
          VOLUME_CAL_POINTS, curve->ref_step);
    return 0;
}

int volume_cal_saved_count(void) {
    int n = 0;
    for (int r = 0; r < VOLUME_CAL_ROUTE_COUNT; r++) {
        VolumeCalCurve c;
        if (volume_cal_load((VolumeCalRoute)r, &c) == 0) n++;
    }
    return n;
}

int volume_cal_trim_steps(VolumeCalRoute route, int raw_step, double gain_db,
                          int *out_steps) {
    if (!out_steps || !isfinite(gain_db) || gain_db > 0.0) return -1;

    VolumeCalCurve c;
    if (volume_cal_load(route, &c) != 0) return -1;
    if (raw_step < 0) raw_step = 0;
    if (raw_step > VOLUME_CAL_POINTS - 1) raw_step = VOLUME_CAL_POINTS - 1;

    /* db[] rises with the raw DAC step.  Find the step whose level is closest
     * to the requested attenuation below the current raw step. */
    double target = c.db[raw_step] + gain_db;
    int best = 0;
    double best_diff = 1e30;
    for (int v = 0; v <= raw_step; v++) {
        double diff = fabs(c.db[v] - target);
        if (diff < best_diff) {
            best_diff = diff;
            best = v;
        }
    }
    *out_steps = raw_step - best;
    return 0;
}

int volume_cal_trim_steps_ui(VolumeCalRoute route, int ui_volume, double gain_db,
                             int *out_steps) {
    return volume_cal_trim_steps(route, volume_cal_ui_to_raw(ui_volume),
                                 gain_db, out_steps);
}
