/* SPDX-License-Identifier: MIT */
/* sdk/src/mf_dsp.c - generic external DSP provider client state & commands (RFC-0004). */
#include "mf_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MF_DSP_REQ_CAP 8192

static void copy_str(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static bool json_bool_or(const JsonVal *v, bool def) {
    if (!v) return def;
    if (v->type == JSON_BOOL) return v->bval != 0;
    if (v->type == JSON_NUM) return v->num != 0.0;
    return def;
}

static void parse_param(const JsonVal *obj, MfDspParamDesc *pm) {
    memset(pm, 0, sizeof(*pm));
    if (!obj || obj->type != JSON_OBJ) return;
    mf__json_str(json_get(obj, "key"), pm->key, sizeof(pm->key));
    mf__json_str(json_get(obj, "title"), pm->title, sizeof(pm->title));
    mf__json_str(json_get(obj, "unit"), pm->unit, sizeof(pm->unit));
    mf__json_str(json_get(obj, "group"), pm->group, sizeof(pm->group));

    char t[16] = "";
    mf__json_str(json_get(obj, "type"), t, sizeof(t));
    if (!strcmp(t, "bool")) pm->type = MF_DSP_PARAM_BOOL;
    else if (!strcmp(t, "int")) pm->type = MF_DSP_PARAM_INT;
    else if (!strcmp(t, "float")) pm->type = MF_DSP_PARAM_FLOAT;
    else if (!strcmp(t, "enum")) pm->type = MF_DSP_PARAM_ENUM;
    else pm->type = MF_DSP_PARAM_INT;

    pm->min_val = json_num_or(json_get(obj, "min"), 0.0);
    pm->max_val = json_num_or(json_get(obj, "max"), 100.0);
    pm->step_val = json_num_or(json_get(obj, "step"), 1.0);

    const JsonVal *def = json_get(obj, "default");
    const JsonVal *val = json_get(obj, "value");
    if (pm->type == MF_DSP_PARAM_BOOL) {
        pm->default_num = json_bool_or(def, false) ? 1.0 : 0.0;
        pm->val_num = json_bool_or(val, pm->default_num != 0.0) ? 1.0 : 0.0;
    } else if (pm->type == MF_DSP_PARAM_INT || pm->type == MF_DSP_PARAM_FLOAT) {
        pm->default_num = json_num_or(def, pm->min_val);
        pm->val_num = json_num_or(val, pm->default_num);
    } else if (pm->type == MF_DSP_PARAM_ENUM) {
        mf__json_str(def, pm->default_str, sizeof(pm->default_str));
        if (!mf__json_str(val, pm->val_str, sizeof(pm->val_str)))
            copy_str(pm->val_str, sizeof(pm->val_str), pm->default_str);
        const JsonVal *vals = json_get(obj, "values");
        if (vals && vals->type == JSON_ARR) {
            for (const JsonVal *v = vals->child; v && pm->enum_count < MF_DSP_MAX_ENUM;
                 v = v->next) {
                if (mf__json_str(v, pm->enum_values[pm->enum_count],
                                 sizeof(pm->enum_values[0])))
                    pm->enum_count++;
            }
        }
        int li = 0;
        const JsonVal *labs = json_get(obj, "labels");
        if (labs && labs->type == JSON_ARR) {
            for (const JsonVal *l = labs->child; l && li < pm->enum_count;
                 l = l->next, li++) {
                mf__json_str(l, pm->enum_labels[li], sizeof(pm->enum_labels[0]));
            }
        }
        for (int i = li; i < pm->enum_count; i++)
            copy_str(pm->enum_labels[i], sizeof(pm->enum_labels[0]),
                     pm->enum_values[i]);
    }
}

static void parse_dsp_snapshot(const JsonVal *obj, MfDspView *out) {
    memset(out, 0, sizeof(*out));
    if (!obj || obj->type != JSON_OBJ) return;
    out->present = true;
    out->available = json_bool_or(json_get(obj, "available"), false);
    out->enabled = json_bool_or(json_get(obj, "enabled"), false);
    mf__json_str(json_get(obj, "selected_provider"), out->selected_provider,
                 sizeof(out->selected_provider));
    mf__json_str(json_get(obj, "active_provider"), out->active_provider,
                 sizeof(out->active_provider));
    mf__json_str(json_get(obj, "state"), out->state, sizeof(out->state));
    mf__json_str(json_get(obj, "bypass_reason"), out->bypass_reason,
                 sizeof(out->bypass_reason));
    out->latency_frames = (uint32_t)json_int_or(json_get(obj, "latency_frames"), 0);
    out->latency_ms = json_num_or(json_get(obj, "latency_ms"), 0.0);
    out->in_rate = (int32_t)json_int_or(json_get(obj, "in_rate"), 0);
    out->out_rate = (int32_t)json_int_or(json_get(obj, "out_rate"), 0);
    out->stream_channels = (int32_t)json_int_or(json_get(obj, "stream_channels"), 0);
    out->headroom_db = json_num_or(json_get(obj, "headroom_db"), 0.0);
    mf__json_str(json_get(obj, "error"), out->error, sizeof(out->error));

    const JsonVal *rt = json_get(obj, "routes");
    if (rt && rt->type == JSON_OBJ) {
        out->routes.mix = json_bool_or(json_get(rt, "mix"), false);
        out->routes.usbdac = json_bool_or(json_get(rt, "usbdac"), false);
        out->routes.btsink = json_bool_or(json_get(rt, "btsink"), false);
    }

    const JsonVal *ad = json_get(obj, "addon");
    if (ad && ad->type == JSON_OBJ) {
        mf__json_str(json_get(ad, "pending"), out->addon.pending,
                     sizeof(out->addon.pending));
        mf__json_str(json_get(ad, "provider_id"), out->addon.provider_id,
                     sizeof(out->addon.provider_id));
        mf__json_str(json_get(ad, "file"), out->addon.file,
                     sizeof(out->addon.file));
        out->addon.size = (int64_t)json_int_or(json_get(ad, "size"), 0);
        out->addon.busy = json_bool_or(json_get(ad, "busy"), false);
        mf__json_str(json_get(ad, "result"), out->addon.result,
                     sizeof(out->addon.result));
        out->addon.result_seq = (int32_t)json_int_or(json_get(ad, "result_seq"), 0);
        mf__json_str(json_get(ad, "error"), out->addon.error,
                     sizeof(out->addon.error));
    } else {
        copy_str(out->addon.pending, sizeof(out->addon.pending), "none");
        copy_str(out->addon.result, sizeof(out->addon.result), "none");
    }

    const JsonVal *provs = json_get(obj, "providers");
    if (!provs || provs->type != JSON_ARR) return;
    for (const JsonVal *pv = provs->child;
         pv && out->provider_count < MF_DSP_MAX_PROVIDERS; pv = pv->next) {
        if (pv->type != JSON_OBJ) continue;
        MfDspProviderView *p = &out->providers[out->provider_count++];
        mf__json_str(json_get(pv, "id"), p->id, sizeof(p->id));
        mf__json_str(json_get(pv, "name"), p->name, sizeof(p->name));
        mf__json_str(json_get(pv, "version"), p->version, sizeof(p->version));
        mf__json_str(json_get(pv, "vendor"), p->vendor, sizeof(p->vendor));
        p->is_addon = json_bool_or(json_get(pv, "is_addon"), false);
        p->probed = json_bool_or(json_get(pv, "probed"), false);

        const JsonVal *effs = json_get(pv, "effects");
        if (!effs || effs->type != JSON_ARR) continue;
        for (const JsonVal *ev = effs->child;
             ev && p->effect_count < MF_DSP_MAX_EFFECTS; ev = ev->next) {
            if (ev->type != JSON_OBJ) continue;
            MfDspEffectView *e = &p->effects[p->effect_count++];
            mf__json_str(json_get(ev, "id"), e->id, sizeof(e->id));
            mf__json_str(json_get(ev, "title"), e->title, sizeof(e->title));
            mf__json_str(json_get(ev, "description"), e->description,
                         sizeof(e->description));
            mf__json_str(json_get(ev, "group"), e->group, sizeof(e->group));
            e->enabled = json_bool_or(json_get(ev, "enabled"), false);
            e->default_enabled = json_bool_or(json_get(ev, "default_enabled"), false);
            e->changes_output_rate =
                json_bool_or(json_get(ev, "changes_output_rate"), false);
            mf__json_str(json_get(ev, "effective_state"), e->effective_state,
                         sizeof(e->effective_state));
            mf__json_str(json_get(ev, "bypass_reason"), e->bypass_reason,
                         sizeof(e->bypass_reason));
            e->headroom_db = json_num_or(json_get(ev, "headroom_db"), 0.0);

            const JsonVal *pms = json_get(ev, "params");
            if (!pms || pms->type != JSON_ARR) continue;
            for (const JsonVal *pm = pms->child;
                 pm && e->param_count < MF_DSP_MAX_PARAMS; pm = pm->next) {
                if (pm->type != JSON_OBJ) continue;
                parse_param(pm, &e->params[e->param_count]);
                if (e->params[e->param_count].key[0]) e->param_count++;
            }
        }
    }
}

static void store_and_emit(MfClient *mf, const JsonVal *obj) {
    if (!mf || !obj || obj->type != JSON_OBJ) return;
    if (!mf->dsp) {
        mf->dsp = (MfDspView *)calloc(1, sizeof(MfDspView));
        if (!mf->dsp) return;
    }
    parse_dsp_snapshot(obj, mf->dsp);
    mf->view.dirty |= MF_DIRTY_DSP;
    mf__emit_ext(mf, MF_EXT_DSP, MF_DIRTY_DSP);
}

void mf__handle_dsp_response(MfClient *mf, MfOpId op, const JsonVal *root,
                             const JsonVal *errv) {
    MfOpSlot *slot = op ? mf__op_find(mf, op) : NULL;
    if (errv) {
        char cname[32] = "INTERNAL", msg[MF_MAX_MESSAGE] = "";
        const JsonVal *e = json_get(root, "error");
        mf__json_str(json_get(e, "code"), cname, sizeof(cname));
        mf__json_str(json_get(e, "message"), msg, sizeof(msg));
        MfError code = mf_error_from_code(cname);
        if (slot) {
            MfOpState st = code == MF_ERR_STALE ? MF_OP_STALE : MF_OP_REJECTED;
            mf__op_set(mf, slot, st, code, cname, msg);
        }
        mf__seterr(mf, code, msg);
        if (code == MF_ERR_STALE && slot)
            mf__enter_resync(mf, MF_SYNC_REASON_STALE,
                             "daemon rejected a stale commit point");
        return;
    }
    if (slot) mf__op_set(mf, slot, MF_OP_APPLIED, MF_OK, NULL, NULL);
    const JsonVal *res = json_get(root, "result");
    if (res && res->type == JSON_OBJ) store_and_emit(mf, res);
}

void mf__apply_dsp_event(MfClient *mf, const JsonVal *data) {
    store_and_emit(mf, data);
}

void mf__dsp_free(MfClient *mf) {
    if (!mf) return;
    free(mf->dsp);
    mf->dsp = NULL;
}

const MfDspView *mf_dsp_view(const MfClient *mf) {
    return mf ? mf->dsp : NULL;
}

MfError mf_dsp_refresh(MfClient *mf) {
    if (!mf) return MF_ERR_INVALID_ARG;
    if (!mf->tp_open) return MF_ERR_NOT_CONNECTED;
    return mf__enqueue_read_kind(mf, MF_REQ_DSP, 0, "dsp.get", "{}");
}

MfError mf_cmd_dsp_set_enabled(MfClient *mf, bool enabled, MfOpId *op_out) {
    if (op_out) *op_out = 0;
    if (!mf) return MF_ERR_INVALID_ARG;
    char body[64];
    JsonWriter w;
    json_init(&w, body, sizeof(body));
    json_obj_open(&w, NULL);
    json_bool(&w, "enabled", enabled ? 1 : 0);
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (!doc) return MF_ERR_PROTOCOL;
    return mf__command_kind(mf, MF_REQ_DSP, "dsp.set_enabled", doc, strlen(doc),
                            op_out);
}

MfError mf_cmd_dsp_select(MfClient *mf, const char *provider_id,
                          MfOpId *op_out) {
    if (op_out) *op_out = 0;
    if (!mf || !provider_id || !provider_id[0]) return MF_ERR_INVALID_ARG;
    char body[128];
    JsonWriter w;
    json_init(&w, body, sizeof(body));
    json_obj_open(&w, NULL);
    json_str(&w, "provider_id", provider_id);
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (!doc) return MF_ERR_PROTOCOL;
    return mf__command_kind(mf, MF_REQ_DSP, "dsp.select", doc, strlen(doc),
                            op_out);
}

MfError mf_cmd_dsp_set_effect(MfClient *mf, const char *provider_id,
                              const char *effect_id, bool has_enabled,
                              bool enabled, const MfDspParamSet *params,
                              int param_count, MfOpId *op_out) {
    if (op_out) *op_out = 0;
    if (!mf || !effect_id || !effect_id[0] || param_count < 0 ||
        param_count > MF_DSP_MAX_PARAMS || (param_count > 0 && !params))
        return MF_ERR_INVALID_ARG;
    if (!has_enabled && param_count == 0) return MF_ERR_INVALID_ARG;

    char *buf = (char *)malloc(MF_DSP_REQ_CAP);
    if (!buf) return MF_ERR_NOMEM;
    JsonWriter w;
    json_init(&w, buf, MF_DSP_REQ_CAP);
    json_obj_open(&w, NULL);
    if (provider_id && provider_id[0]) json_str(&w, "provider_id", provider_id);
    json_str(&w, "effect_id", effect_id);
    if (has_enabled) json_bool(&w, "enabled", enabled ? 1 : 0);
    if (param_count > 0) {
        json_obj_open(&w, "params");
        for (int i = 0; i < param_count; i++) {
            const MfDspParamSet *p = &params[i];
            if (!p->key || !p->key[0]) { free(buf); return MF_ERR_INVALID_ARG; }
            switch (p->type) {
            case MF_DSP_PARAM_BOOL:
                json_bool(&w, p->key, p->bval ? 1 : 0);
                break;
            case MF_DSP_PARAM_INT:
                json_int(&w, p->key, p->ival);
                break;
            case MF_DSP_PARAM_FLOAT:
                json_num(&w, p->key, p->fval);
                break;
            case MF_DSP_PARAM_ENUM:
                json_str(&w, p->key, p->sval ? p->sval : "");
                break;
            }
        }
        json_obj_close(&w);
    }
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (!doc) { free(buf); return MF_ERR_OVERLOAD; }
    MfError rc = mf__command_kind(mf, MF_REQ_DSP, "dsp.set_effect", doc,
                                  strlen(doc), op_out);
    free(buf);
    return rc;
}

MfError mf_cmd_dsp_reset(MfClient *mf, const char *provider_id,
                         const char *effect_id, MfOpId *op_out) {
    if (op_out) *op_out = 0;
    if (!mf) return MF_ERR_INVALID_ARG;
    char body[192];
    JsonWriter w;
    json_init(&w, body, sizeof(body));
    json_obj_open(&w, NULL);
    if (provider_id && provider_id[0]) json_str(&w, "provider_id", provider_id);
    if (effect_id && effect_id[0]) json_str(&w, "effect_id", effect_id);
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (!doc) return MF_ERR_PROTOCOL;
    return mf__command_kind(mf, MF_REQ_DSP, "dsp.reset", doc, strlen(doc),
                            op_out);
}

MfError mf_cmd_dsp_set_routes(MfClient *mf, int mix, int usbdac, int btsink,
                              MfOpId *op_out) {
    if (op_out) *op_out = 0;
    if (!mf || (mix < 0 && usbdac < 0 && btsink < 0)) return MF_ERR_INVALID_ARG;
    char body[128];
    JsonWriter w;
    json_init(&w, body, sizeof(body));
    json_obj_open(&w, NULL);
    if (mix >= 0) json_bool(&w, "mix", mix ? 1 : 0);
    if (usbdac >= 0) json_bool(&w, "usbdac", usbdac ? 1 : 0);
    if (btsink >= 0) json_bool(&w, "btsink", btsink ? 1 : 0);
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (!doc) return MF_ERR_PROTOCOL;
    return mf__command_kind(mf, MF_REQ_DSP, "dsp.set_routes", doc,
                            strlen(doc), op_out);
}

MfError mf_cmd_dsp_addon_decide(MfClient *mf, const char *provider_id,
                                const char *action, bool confirm,
                                MfOpId *op_out) {
    if (op_out) *op_out = 0;
    if (!mf || !provider_id || !provider_id[0] || !action || !action[0])
        return MF_ERR_INVALID_ARG;
    char body[192];
    JsonWriter w;
    json_init(&w, body, sizeof(body));
    json_obj_open(&w, NULL);
    json_str(&w, "provider_id", provider_id);
    json_str(&w, "action", action);
    json_bool(&w, "confirm", confirm ? 1 : 0);
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (!doc) return MF_ERR_PROTOCOL;
    return mf__command_kind(mf, MF_REQ_DSP, "dsp.addon_decide", doc,
                            strlen(doc), op_out);
}

MfError mf_cmd_dsp_addon_remove(MfClient *mf, const char *provider_id,
                                MfOpId *op_out) {
    if (op_out) *op_out = 0;
    if (!mf || !provider_id || !provider_id[0])
        return MF_ERR_INVALID_ARG;
    char body[128];
    JsonWriter w;
    json_init(&w, body, sizeof(body));
    json_obj_open(&w, NULL);
    json_str(&w, "provider_id", provider_id);
    json_obj_close(&w);
    const char *doc = json_done(&w);
    if (!doc) return MF_ERR_PROTOCOL;
    return mf__command_kind(mf, MF_REQ_DSP, "dsp.addon_remove", doc,
                            strlen(doc), op_out);
}
