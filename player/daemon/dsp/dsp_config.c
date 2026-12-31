/* daemon/dsp/dsp_config.c - persistent dsp.json user intent & schema validation (RFC-0004). */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "daemon/dsp/dsp_internal.h"
#include "shared/fsutil.h"
#include "shared/log.h"
#include "shared/pathcfg.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DSP_CONFIG_MAX_BYTES 32768u

const char *dsp_state_name(DspRuntimeState st) {
    switch (st) {
    case DSP_STATE_OFF:      return "off";
    case DSP_STATE_STARTING: return "starting";
    case DSP_STATE_IDLE:     return "idle";
    case DSP_STATE_ACTIVE:   return "active";
    case DSP_STATE_BYPASSED: return "bypassed";
    case DSP_STATE_ERROR:    return "error";
    default:                 return "off";
    }
}

int dsp_route_opt_in_allowed(const DspExtraRoutes *r, const char *route) {
    if (!route || !route[0]) return 1;
    if (strcmp(route, "mix") == 0) return r && r->mix != 0;
    if (strcmp(route, "usbdac") == 0) return r && r->usbdac != 0;
    if (strcmp(route, "btsink") == 0) return r && r->btsink != 0;
    return 1;
}

const char *dsp_route_bypass_reason(const char *route) {
    if (route && strcmp(route, "mix") == 0) return "mix_mode";
    return "route_unsupported";
}

void dsp_config_build_spec_cache(int enabled, const DspExtraRoutes *extra,
                                 const DspProviderInfo *p, DspSpecCache *sc) {
    memset(sc, 0, sizeof(*sc));
    sc->enabled = enabled;
    if (extra) {
        if (extra->mix) sc->extra_route_mask |= DSP_ROUTE_MIX;
        if (extra->usbdac) sc->extra_route_mask |= DSP_ROUTE_USBDAC;
        if (extra->btsink) sc->extra_route_mask |= DSP_ROUTE_BTSINK;
    }
    if (!p || !p->probed) return;
    sc->has_provider = 1;
    sc->effect_count = p->effect_count;
    for (int i = 0; i < p->effect_count; i++) {
        sc->effects[i].enabled = p->effects[i].enabled;
        sc->effects[i].changes_output_rate = p->effects[i].changes_output_rate;
        sc->effects[i].route_mask = p->effects[i].route_mask;
        sc->effects[i].rate_count = p->effects[i].rate_count;
        memcpy(sc->effects[i].supported_rates, p->effects[i].supported_rates,
               sizeof(sc->effects[i].supported_rates));
        sc->effects[i].ratio_count = p->effects[i].ratio_count;
        memcpy(sc->effects[i].rate_ratios, p->effects[i].rate_ratios,
               sizeof(sc->effects[i].rate_ratios));
    }
}

static void config_path(char *out, size_t cap) {
    snprintf(out, cap, "%s/dsp.json", music_config_dir());
}

static DspSavedProvider *find_or_add_saved_provider(DspConfig *cfg, const char *pid) {
    for (int i = 0; i < cfg->saved_count; i++) {
        if (strcmp(cfg->saved[i].id, pid) == 0) return &cfg->saved[i];
    }
    if (cfg->saved_count >= DSP_MAX_PROVIDERS) return NULL;
    DspSavedProvider *sp = &cfg->saved[cfg->saved_count++];
    memset(sp, 0, sizeof(*sp));
    snprintf(sp->id, sizeof(sp->id), "%s", pid);
    return sp;
}

static DspSavedEffect *find_or_add_saved_effect(DspSavedProvider *sp, const char *eid) {
    for (int i = 0; i < sp->effect_count; i++) {
        if (strcmp(sp->effects[i].id, eid) == 0) return &sp->effects[i];
    }
    if (sp->effect_count >= DSP_MAX_EFFECTS) return NULL;
    DspSavedEffect *se = &sp->effects[sp->effect_count++];
    memset(se, 0, sizeof(*se));
    snprintf(se->id, sizeof(se->id), "%s", eid);
    return se;
}

void dsp_config_load(DspConfig *cfg) {
    if (!cfg) return;
    memset(cfg, 0, sizeof(*cfg));
    char path[384];
    config_path(path, sizeof(path));

    char *buf = malloc(DSP_CONFIG_MAX_BYTES);
    if (!buf) return;
    int n = fsutil_read_text(path, buf, DSP_CONFIG_MAX_BYTES);
    if (n <= 0) {
        free(buf);
        return;
    }

    JsonVal *arena = calloc(1024, sizeof(JsonVal));
    if (!arena) {
        free(buf);
        return;
    }
    JsonVal *root = json_parse(buf, (size_t)n, arena, 1024);
    if (!root || root->type != JSON_OBJ) {
        free(arena);
        free(buf);
        return;
    }

    const JsonVal *en = json_get(root, "enabled");
    if (en && en->type == JSON_BOOL) cfg->enabled = en->bval ? 1 : 0;
    else if (en && en->type == JSON_NUM) cfg->enabled = (en->num != 0.0) ? 1 : 0;
    (void)json_str_to(json_get(root, "selected_provider"),
                      cfg->selected_provider, sizeof(cfg->selected_provider));

    const JsonVal *rts = json_get(root, "routes");
    if (rts && rts->type == JSON_OBJ) {
        const JsonVal *mv = json_get(rts, "mix");
        const JsonVal *uv = json_get(rts, "usbdac");
        const JsonVal *bv = json_get(rts, "btsink");
        if (mv && (mv->type == JSON_BOOL || mv->type == JSON_NUM))
            cfg->extra_routes.mix = (mv->type == JSON_BOOL ? mv->bval : mv->num != 0.0) ? 1 : 0;
        if (uv && (uv->type == JSON_BOOL || uv->type == JSON_NUM))
            cfg->extra_routes.usbdac = (uv->type == JSON_BOOL ? uv->bval : uv->num != 0.0) ? 1 : 0;
        if (bv && (bv->type == JSON_BOOL || bv->type == JSON_NUM))
            cfg->extra_routes.btsink = (bv->type == JSON_BOOL ? bv->bval : bv->num != 0.0) ? 1 : 0;
    }

    const JsonVal *provs = json_get(root, "providers");
    if (provs && provs->type == JSON_OBJ) {
        for (const JsonVal *pv = provs->child; pv; pv = pv->next) {
            if (pv->type != JSON_OBJ || !pv->key || pv->key_len == 0 || pv->key_len >= 33)
                continue;
            char pid[33];
            memcpy(pid, pv->key, pv->key_len);
            pid[pv->key_len] = '\0';
            if (!dsp_id_valid(pid)) continue;
            DspSavedProvider *sp = find_or_add_saved_provider(cfg, pid);
            if (!sp) continue;

            const JsonVal *effs = json_get(pv, "effects");
            if (!effs || effs->type != JSON_OBJ) continue;
            for (const JsonVal *ev = effs->child; ev; ev = ev->next) {
                if (ev->type != JSON_OBJ || !ev->key || ev->key_len == 0 || ev->key_len >= 33)
                    continue;
                char eid[33];
                memcpy(eid, ev->key, ev->key_len);
                eid[ev->key_len] = '\0';
                if (!dsp_id_valid(eid)) continue;
                DspSavedEffect *se = find_or_add_saved_effect(sp, eid);
                if (!se) continue;

                const JsonVal *een = json_get(ev, "enabled");
                if (een && (een->type == JSON_BOOL || een->type == JSON_NUM)) {
                    se->has_enabled = 1;
                    se->enabled = (een->type == JSON_BOOL) ? (een->bval ? 1 : 0) : (een->num != 0.0 ? 1 : 0);
                }
                const JsonVal *pms = json_get(ev, "params");
                if (!pms || pms->type != JSON_OBJ) continue;
                for (const JsonVal *kv = pms->child; kv && se->param_count < DSP_MAX_PARAMS; kv = kv->next) {
                    if (!kv->key || kv->key_len == 0 || kv->key_len >= 49) continue;
                    char key[49];
                    memcpy(key, kv->key, kv->key_len);
                    key[kv->key_len] = '\0';
                    if (!dsp_key_valid(key)) continue;
                    int idx = se->param_count++;
                    snprintf(se->params[idx].key, sizeof(se->params[idx].key), "%s", key);
                    if (kv->type == JSON_STR) {
                        se->params[idx].is_str = 1;
                        (void)json_str_to(kv, se->params[idx].str, sizeof(se->params[idx].str));
                    } else if (kv->type == JSON_BOOL) {
                        se->params[idx].is_str = 0;
                        se->params[idx].num = kv->bval ? 1.0 : 0.0;
                    } else if (kv->type == JSON_NUM) {
                        se->params[idx].is_str = 0;
                        se->params[idx].num = kv->num;
                    }
                }
            }
        }
    }

    free(arena);
    free(buf);
}

void dsp_config_save_now(const DspConfig *cfg) {
    if (!cfg) return;
    char *buf = malloc(DSP_CONFIG_MAX_BYTES);
    if (!buf) return;

    JsonWriter w;
    json_init(&w, buf, DSP_CONFIG_MAX_BYTES);
    json_obj_open(&w, NULL);
    json_bool(&w, "enabled", cfg->enabled ? 1 : 0);
    json_str(&w, "selected_provider", cfg->selected_provider);
    json_obj_open(&w, "routes");
    json_bool(&w, "mix", cfg->extra_routes.mix ? 1 : 0);
    json_bool(&w, "usbdac", cfg->extra_routes.usbdac ? 1 : 0);
    json_bool(&w, "btsink", cfg->extra_routes.btsink ? 1 : 0);
    json_obj_close(&w);
    json_obj_open(&w, "providers");
    for (int i = 0; i < cfg->saved_count; i++) {
        const DspSavedProvider *sp = &cfg->saved[i];
        json_obj_open(&w, sp->id);
        json_obj_open(&w, "effects");
        for (int j = 0; j < sp->effect_count; j++) {
            const DspSavedEffect *se = &sp->effects[j];
            json_obj_open(&w, se->id);
            if (se->has_enabled) json_bool(&w, "enabled", se->enabled ? 1 : 0);
            json_obj_open(&w, "params");
            for (int k = 0; k < se->param_count; k++) {
                if (se->params[k].is_str)
                    json_str(&w, se->params[k].key, se->params[k].str);
                else
                    json_num(&w, se->params[k].key, se->params[k].num);
            }
            json_obj_close(&w);
            json_obj_close(&w);
        }
        json_obj_close(&w);
        json_obj_close(&w);
    }
    json_obj_close(&w);
    json_obj_close(&w);

    const char *doc = json_done(&w);
    if (doc) {
        char path[384];
        config_path(path, sizeof(path));
        if (fsutil_write_atomic(path, doc, strlen(doc)) != 0)
            LOG_I("dsp", "save %s failed: %s\n", path, strerror(errno));
    }
    free(buf);
}

static int enum_contains(const DspParamItem *pm, const char *val) {
    for (int i = 0; i < pm->enum_count; i++) {
        if (strcmp(pm->enum_values[i], val) == 0) return 1;
    }
    return 0;
}

void dsp_config_apply_to_provider(const DspConfig *cfg, DspProviderInfo *p) {
    if (!cfg || !p) return;
    const DspSavedProvider *sp = NULL;
    for (int i = 0; i < cfg->saved_count; i++) {
        if (strcmp(cfg->saved[i].id, p->id) == 0) { sp = &cfg->saved[i]; break; }
    }
    if (!sp) return;

    for (int i = 0; i < p->effect_count; i++) {
        DspEffectItem *ei = &p->effects[i];
        const DspSavedEffect *se = NULL;
        for (int j = 0; j < sp->effect_count; j++) {
            if (strcmp(sp->effects[j].id, ei->id) == 0) { se = &sp->effects[j]; break; }
        }
        if (!se) continue;
        if (se->has_enabled) ei->enabled = se->enabled ? 1 : 0;
        for (int k = 0; k < se->param_count; k++) {
            for (int m = 0; m < ei->param_count; m++) {
                DspParamItem *pm = &ei->params[m];
                if (strcmp(pm->key, se->params[k].key) != 0) continue;
                if (pm->type == DSP_PARAM_ENUM && se->params[k].is_str) {
                    if (enum_contains(pm, se->params[k].str))
                        snprintf(pm->val_str, sizeof(pm->val_str), "%s", se->params[k].str);
                } else if (pm->type == DSP_PARAM_BOOL && !se->params[k].is_str) {
                    pm->val_num = (se->params[k].num != 0.0) ? 1.0 : 0.0;
                } else if ((pm->type == DSP_PARAM_INT || pm->type == DSP_PARAM_FLOAT) &&
                           !se->params[k].is_str) {
                    double v = se->params[k].num;
                    if (v < pm->min_val) v = pm->min_val;
                    if (v > pm->max_val) v = pm->max_val;
                    pm->val_num = (pm->type == DSP_PARAM_INT) ? (double)llround(v) : v;
                }
            }
        }
    }
}

void dsp_config_capture_provider(DspConfig *cfg, const DspProviderInfo *p) {
    if (!cfg || !p || !p->id[0]) return;
    DspSavedProvider *sp = find_or_add_saved_provider(cfg, p->id);
    if (!sp) return;
    sp->effect_count = 0;
    for (int i = 0; i < p->effect_count && sp->effect_count < DSP_MAX_EFFECTS; i++) {
        const DspEffectItem *ei = &p->effects[i];
        DspSavedEffect *se = &sp->effects[sp->effect_count++];
        memset(se, 0, sizeof(*se));
        snprintf(se->id, sizeof(se->id), "%s", ei->id);
        se->has_enabled = 1;
        se->enabled = ei->enabled ? 1 : 0;
        for (int m = 0; m < ei->param_count && se->param_count < DSP_MAX_PARAMS; m++) {
            const DspParamItem *pm = &ei->params[m];
            int idx = se->param_count++;
            snprintf(se->params[idx].key, sizeof(se->params[idx].key), "%s", pm->key);
            if (pm->type == DSP_PARAM_ENUM) {
                se->params[idx].is_str = 1;
                snprintf(se->params[idx].str, sizeof(se->params[idx].str), "%s", pm->val_str);
            } else {
                se->params[idx].is_str = 0;
                se->params[idx].num = pm->val_num;
            }
        }
    }
}

int dsp_config_apply_effect_json(DspProviderInfo *p, const char *effect_id,
                                 int has_enabled, int enabled,
                                 const char *params_json) {
    if (!p || !effect_id) return -EINVAL;
    DspEffectItem *ei = NULL;
    for (int i = 0; i < p->effect_count; i++) {
        if (strcmp(p->effects[i].id, effect_id) == 0) { ei = &p->effects[i]; break; }
    }
    if (!ei) return -ENOENT;

    /* Validate params_json atomically before mutating state. */
    DspEffectItem copy = *ei;
    if (has_enabled) copy.enabled = enabled ? 1 : 0;

    if (params_json && params_json[0]) {
        JsonVal arena[128];
        JsonVal *obj = json_parse(params_json, strlen(params_json), arena, 128);
        if (!obj || obj->type != JSON_OBJ) return -EINVAL;
        for (const JsonVal *kv = obj->child; kv; kv = kv->next) {
            if (!kv->key || kv->key_len == 0 || kv->key_len >= 49) return -EINVAL;
            char key[49];
            memcpy(key, kv->key, kv->key_len);
            key[kv->key_len] = '\0';
            DspParamItem *pm = NULL;
            for (int m = 0; m < copy.param_count; m++) {
                if (strcmp(copy.params[m].key, key) == 0) { pm = &copy.params[m]; break; }
            }
            if (!pm) return -EINVAL;
            if (pm->type == DSP_PARAM_BOOL) {
                if (kv->type == JSON_BOOL) pm->val_num = kv->bval ? 1.0 : 0.0;
                else if (kv->type == JSON_NUM) pm->val_num = (kv->num != 0.0) ? 1.0 : 0.0;
                else return -EINVAL;
            } else if (pm->type == DSP_PARAM_INT || pm->type == DSP_PARAM_FLOAT) {
                if (kv->type != JSON_NUM || !isfinite(kv->num)) return -EINVAL;
                if (kv->num < pm->min_val || kv->num > pm->max_val) return -EINVAL;
                pm->val_num = (pm->type == DSP_PARAM_INT) ? (double)llround(kv->num) : kv->num;
            } else if (pm->type == DSP_PARAM_ENUM) {
                char s[32] = { 0 };
                if (kv->type != JSON_STR || !json_str_to(kv, s, sizeof(s)) || !enum_contains(pm, s))
                    return -EINVAL;
                snprintf(pm->val_str, sizeof(pm->val_str), "%s", s);
            }
        }
    }

    *ei = copy;
    return 0;
}

void dsp_config_reset_provider_defaults(DspProviderInfo *p, const char *effect_id) {
    if (!p) return;
    for (int i = 0; i < p->effect_count; i++) {
        DspEffectItem *ei = &p->effects[i];
        if (effect_id && effect_id[0] && strcmp(ei->id, effect_id) != 0) continue;
        ei->enabled = ei->default_enabled;
        for (int m = 0; m < ei->param_count; m++) {
            DspParamItem *pm = &ei->params[m];
            pm->val_num = pm->default_num;
            snprintf(pm->val_str, sizeof(pm->val_str), "%s", pm->default_str);
        }
    }
}

void dsp_config_write_effects_json(JsonWriter *w, const DspProviderInfo *p) {
    json_arr_open(w, "effects");
    if (p) {
        for (int i = 0; i < p->effect_count; i++) {
            const DspEffectItem *ei = &p->effects[i];
            json_obj_open(w, NULL);
            json_str(w, "id", ei->id);
            json_bool(w, "enabled", ei->enabled ? 1 : 0);
            json_obj_open(w, "params");
            for (int m = 0; m < ei->param_count; m++) {
                const DspParamItem *pm = &ei->params[m];
                if (pm->type == DSP_PARAM_BOOL)
                    json_bool(w, pm->key, pm->val_num != 0.0 ? 1 : 0);
                else if (pm->type == DSP_PARAM_INT)
                    json_int(w, pm->key, (long long)llround(pm->val_num));
                else if (pm->type == DSP_PARAM_FLOAT)
                    json_num(w, pm->key, pm->val_num);
                else if (pm->type == DSP_PARAM_ENUM)
                    json_str(w, pm->key, pm->val_str);
            }
            json_obj_close(w);
            json_obj_close(w);
        }
    }
    json_arr_close(w);
}
