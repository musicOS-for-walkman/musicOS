/* daemon/dsp/dsp_registry.c - provider discovery, add-on validation & hello parser (RFC-0004). */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "daemon/dsp/dsp_internal.h"
#include "shared/fsutil.h"
#include "shared/log.h"

#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

unsigned dsp_route_bit(const char *route) {
    if (!route) return 0u;
    if (strcmp(route, "wired") == 0) return DSP_ROUTE_WIRED;
    if (strcmp(route, "bt") == 0) return DSP_ROUTE_BT;
    if (strcmp(route, "airplay") == 0) return DSP_ROUTE_AIRPLAY;
    if (strcmp(route, "sim") == 0) return DSP_ROUTE_SIM;
    if (strcmp(route, "mix") == 0) return DSP_ROUTE_MIX;
    if (strcmp(route, "usbdac") == 0) return DSP_ROUTE_USBDAC;
    if (strcmp(route, "btsink") == 0) return DSP_ROUTE_BTSINK;
    return 0u;
}

static int validate_exec_file(const char *path, int allow_symlink) {
    struct stat st;
    int rc = allow_symlink ? stat(path, &st) : lstat(path, &st);
    if (rc != 0) return -1;
    if (!S_ISREG(st.st_mode)) return -1;
    if ((st.st_mode & 0111) == 0) return -1;
    if ((st.st_mode & S_IWOTH) != 0) return -1;
    return 0;
}

static int read_buildroot_version(char *out, size_t cap) {
    const char *path = getenv("MUSICOS_RELEASE_FILE");
    if (!path || !path[0]) path = "/etc/musicos-release";
    FILE *fp = fopen(path, "r");
    if (!fp) return -1;
    char line[256];
    int found = 0;
    while (fgets(line, sizeof(line), fp)) {
        char *k = NULL, *v = NULL;
        if (fsutil_split_kv(line, &k, &v) != 0) continue;
        if ((strcmp(k, "buildroot") == 0 || strcmp(k, "BUILDROOT_VERSION") == 0) && v[0]) {
            snprintf(out, cap, "%s", v);
            found = 1;
            break;
        }
    }
    fclose(fp);
    return found ? 0 : -1;
}

static int load_builtin_manifest(const char *json_path, DspProviderInfo *out) {
    char buf[4096];
    int n = fsutil_read_text(json_path, buf, sizeof(buf));
    if (n <= 0) return -1;
    JsonVal arena[128];
    JsonVal *root = json_parse(buf, (size_t)n, arena, 128);
    if (!root || root->type != JSON_OBJ) return -1;

    DspProviderInfo p;
    memset(&p, 0, sizeof(p));
    if (!json_str_to(json_get(root, "id"), p.id, sizeof(p.id)) || !dsp_id_valid(p.id))
        return -1;
    if (!json_str_to(json_get(root, "exec"), p.exec_path, sizeof(p.exec_path)) ||
        p.exec_path[0] != '/')
        return -1;
    if (validate_exec_file(p.exec_path, 0) != 0) {
        LOG_I("dsp", "skip builtin %s: invalid exec %s\n", p.id, p.exec_path);
        return -1;
    }
    if (!json_str_to(json_get(root, "name"), p.name, sizeof(p.name)))
        snprintf(p.name, sizeof(p.name), "%s", p.id);
    (void)json_str_to(json_get(root, "version"), p.version, sizeof(p.version));
    (void)json_str_to(json_get(root, "vendor"), p.vendor, sizeof(p.vendor));
    p.format_mask = (1u << DSP_FMT_S32_LE);
    p.max_block_frames = 2048u;
    *out = p;
    return 0;
}

static int load_addon_provider(const char *addon_dir, const char *dir_name,
                               DspProviderInfo *out) {
    if (!dsp_id_valid(dir_name)) return -1;
    char man_path[512];
    snprintf(man_path, sizeof(man_path), "%s/manifest.env", addon_dir);
    FILE *fp = fopen(man_path, "r");
    if (!fp) return -1;

    int schema = 0;
    char kind[32] = { 0 }, pid[48] = { 0 }, abi[32] = "buildroot", br_ver[64] = { 0 };
    char line[256];
    while (fgets(line, sizeof(line), fp)) {
        char *k = NULL, *v = NULL;
        if (fsutil_split_kv(line, &k, &v) != 0) continue;
        if (strcmp(k, "ADDON_SCHEMA") == 0) schema = atoi(v);
        else if (strcmp(k, "ADDON_KIND") == 0) snprintf(kind, sizeof(kind), "%s", v);
        else if (strcmp(k, "PROVIDER_ID") == 0) snprintf(pid, sizeof(pid), "%s", v);
        else if (strcmp(k, "ABI_MODE") == 0) snprintf(abi, sizeof(abi), "%s", v);
        else if (strcmp(k, "BUILDROOT_VERSION") == 0) snprintf(br_ver, sizeof(br_ver), "%s", v);
    }
    fclose(fp);

    if (schema != 1 || strcmp(kind, "dsp") != 0 || strcmp(pid, dir_name) != 0) {
        LOG_I("dsp", "skip addon %s: invalid manifest.env\n", dir_name);
        return -1;
    }
    int standalone = 0;
    if (strcmp(abi, "standalone") == 0) {
        standalone = 1;
    } else if (strcmp(abi, "buildroot") == 0) {
        char sys_ver[64] = { 0 };
        if (read_buildroot_version(sys_ver, sizeof(sys_ver)) == 0 &&
            strcmp(sys_ver, br_ver) != 0) {
            LOG_I("dsp", "skip addon %s: BUILDROOT_VERSION mismatch (%s != %s)\n",
                  dir_name, br_ver, sys_ver);
            return -1;
        }
    } else {
        LOG_I("dsp", "skip addon %s: unknown ABI_MODE %s\n", dir_name, abi);
        return -1;
    }

    char pj_path[512], buf[4096];
    snprintf(pj_path, sizeof(pj_path), "%s/provider.json", addon_dir);
    int n = fsutil_read_text(pj_path, buf, sizeof(buf));
    if (n <= 0) return -1;
    JsonVal arena[128];
    JsonVal *root = json_parse(buf, (size_t)n, arena, 128);
    if (!root || root->type != JSON_OBJ) return -1;

    char rel_exec[256] = { 0 };
    if (!json_str_to(json_get(root, "exec"), rel_exec, sizeof(rel_exec)) ||
        rel_exec[0] == '/' || strstr(rel_exec, "..") != NULL)
        return -1;

    char raw_exec[600], canon_exec[512];
    snprintf(raw_exec, sizeof(raw_exec), "%s/%s", addon_dir, rel_exec);
    if (validate_exec_file(raw_exec, 0) != 0 ||
        !fsutil_path_within(raw_exec, addon_dir, canon_exec, sizeof(canon_exec))) {
        LOG_I("dsp", "skip addon %s: exec fails containment/lstat\n", dir_name);
        return -1;
    }

    DspProviderInfo p;
    memset(&p, 0, sizeof(p));
    snprintf(p.id, sizeof(p.id), "%s", dir_name);
    if (!json_str_to(json_get(root, "name"), p.name, sizeof(p.name)))
        snprintf(p.name, sizeof(p.name), "%s", p.id);
    (void)json_str_to(json_get(root, "version"), p.version, sizeof(p.version));
    (void)json_str_to(json_get(root, "vendor"), p.vendor, sizeof(p.vendor));
    snprintf(p.exec_path, sizeof(p.exec_path), "%s", canon_exec);
    p.is_addon = 1;
    p.abi_standalone = standalone;
    p.format_mask = (1u << DSP_FMT_S32_LE);
    p.max_block_frames = 2048u;

    char raw_lib[600], canon_lib[512];
    snprintf(raw_lib, sizeof(raw_lib), "%s/lib", addon_dir);
    struct stat lst;
    if (lstat(raw_lib, &lst) == 0 && S_ISDIR(lst.st_mode) &&
        fsutil_path_within(raw_lib, addon_dir, canon_lib, sizeof(canon_lib))) {
        snprintf(p.lib_dir, sizeof(p.lib_dir), "%s", canon_lib);
    }

    *out = p;
    return 0;
}

static int has_provider_id(const DspProviderInfo *arr, int count, const char *id) {
    for (int i = 0; i < count; i++) {
        if (strcmp(arr[i].id, id) == 0) return 1;
    }
    return 0;
}

int dsp_registry_discover(DspProviderInfo *out, int max_providers) {
    if (!out || max_providers <= 0) return 0;
    int count = 0;

    const char *builtin_dir = getenv("MUSICOS_DSP_DIR");
    if (!builtin_dir || !builtin_dir[0]) builtin_dir = "/etc/musicos/dsp.d";
    DIR *d = opendir(builtin_dir);
    if (d) {
        struct dirent *de;
        while (count < max_providers && (de = readdir(d)) != NULL) {
            size_t len = strlen(de->d_name);
            if (len < 6 || strcmp(de->d_name + len - 5, ".json") != 0) continue;
            char full[600];
            snprintf(full, sizeof(full), "%s/%s", builtin_dir, de->d_name);
            DspProviderInfo p;
            if (load_builtin_manifest(full, &p) == 0 && !has_provider_id(out, count, p.id))
                out[count++] = p;
        }
        closedir(d);
    }

    const char *addon_root = getenv("MUSICOS_DSP_ADDON_DIR");
    if (!addon_root || !addon_root[0]) addon_root = "/opt3/musicOS/addons/dsp";
    d = opendir(addon_root);
    if (d) {
        struct dirent *de;
        while (count < max_providers && (de = readdir(d)) != NULL) {
            if (de->d_name[0] == '.') continue;
            char sub[600];
            snprintf(sub, sizeof(sub), "%s/%s", addon_root, de->d_name);
            struct stat st;
            if (lstat(sub, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
            DspProviderInfo p;
            if (load_addon_provider(sub, de->d_name, &p) == 0 &&
                !has_provider_id(out, count, p.id))
                out[count++] = p;
        }
        closedir(d);
    }
    return count;
}

static void parse_param(const JsonVal *obj, DspParamItem *pm) {
    memset(pm, 0, sizeof(*pm));
    if (!json_str_to(json_get(obj, "key"), pm->key, sizeof(pm->key)) ||
        !dsp_key_valid(pm->key)) {
        pm->key[0] = '\0';
        return;
    }
    if (!json_str_to(json_get(obj, "title"), pm->title, sizeof(pm->title)))
        snprintf(pm->title, sizeof(pm->title), "%s", pm->key);
    (void)json_str_to(json_get(obj, "unit"), pm->unit, sizeof(pm->unit));
    (void)json_str_to(json_get(obj, "group"), pm->group, sizeof(pm->group));

    char t[16] = { 0 };
    (void)json_str_to(json_get(obj, "type"), t, sizeof(t));
    if (strcmp(t, "bool") == 0) pm->type = DSP_PARAM_BOOL;
    else if (strcmp(t, "int") == 0) pm->type = DSP_PARAM_INT;
    else if (strcmp(t, "float") == 0) pm->type = DSP_PARAM_FLOAT;
    else if (strcmp(t, "enum") == 0) pm->type = DSP_PARAM_ENUM;
    else { pm->key[0] = '\0'; return; }

    pm->min_val = json_num_or(json_get(obj, "min"), 0.0);
    pm->max_val = json_num_or(json_get(obj, "max"), 100.0);
    pm->step_val = json_num_or(json_get(obj, "step"), 1.0);
    const JsonVal *def = json_get(obj, "default");
    if (pm->type == DSP_PARAM_BOOL) {
        pm->default_num = (def && def->type == JSON_BOOL && def->bval) ? 1.0 :
                          (def && def->type == JSON_NUM && def->num != 0.0) ? 1.0 : 0.0;
        pm->val_num = pm->default_num;
    } else if (pm->type == DSP_PARAM_INT || pm->type == DSP_PARAM_FLOAT) {
        pm->default_num = json_num_or(def, pm->min_val);
        pm->val_num = pm->default_num;
    } else if (pm->type == DSP_PARAM_ENUM) {
        const JsonVal *vals = json_get(obj, "values");
        const JsonVal *labs = json_get(obj, "labels");
        if (vals && vals->type == JSON_ARR) {
            for (const JsonVal *v = vals->child; v && pm->enum_count < DSP_MAX_ENUM; v = v->next) {
                if (json_str_to(v, pm->enum_values[pm->enum_count],
                                sizeof(pm->enum_values[0])))
                    pm->enum_count++;
            }
        }
        int li = 0;
        if (labs && labs->type == JSON_ARR) {
            for (const JsonVal *l = labs->child; l && li < pm->enum_count; l = l->next, li++)
                (void)json_str_to(l, pm->enum_labels[li], sizeof(pm->enum_labels[0]));
        }
        for (int i = li; i < pm->enum_count; i++)
            snprintf(pm->enum_labels[i], sizeof(pm->enum_labels[0]), "%s", pm->enum_values[i]);
        if (!json_str_to(def, pm->default_str, sizeof(pm->default_str)) && pm->enum_count > 0)
            snprintf(pm->default_str, sizeof(pm->default_str), "%s", pm->enum_values[0]);
        snprintf(pm->val_str, sizeof(pm->val_str), "%s", pm->default_str);
    }
}

int dsp_registry_parse_hello(DspProviderInfo *p, const JsonVal *root) {
    if (!p || !root || root->type != JSON_OBJ) return -1;
    const JsonVal *ok = json_get(root, "ok");
    if (!ok || ok->type != JSON_BOOL || !ok->bval) return -1;
    if (json_int_or(json_get(root, "protocol_version"), 0) != DSP_PROTO_VERSION) return -1;

    (void)json_str_to(json_get(root, "name"), p->name, sizeof(p->name));
    (void)json_str_to(json_get(root, "version"), p->version, sizeof(p->version));
    (void)json_str_to(json_get(root, "vendor"), p->vendor, sizeof(p->vendor));

    const JsonVal *caps = json_get(root, "capabilities");
    if (caps && caps->type == JSON_OBJ) {
        p->format_mask = 0u;
        const JsonVal *fmts = json_get(caps, "formats");
        if (fmts && fmts->type == JSON_ARR) {
            for (const JsonVal *f = fmts->child; f; f = f->next) {
                char fs[16] = { 0 };
                if (json_str_to(f, fs, sizeof(fs))) {
                    DspPcmFormat pf = dsp_format_parse(fs);
                    if (pf) p->format_mask |= (1u << pf);
                }
            }
        }
        if (p->format_mask == 0u) p->format_mask = (1u << DSP_FMT_S32_LE);

        char bm[16] = { 0 };
        (void)json_str_to(json_get(caps, "block_mode"), bm, sizeof(bm));
        p->fixed_mode = (strcmp(bm, "fixed") == 0);
        p->min_block_frames = (uint32_t)json_int_or(json_get(caps, "min_block_frames"), 64);
        p->max_block_frames = (uint32_t)json_int_or(json_get(caps, "max_block_frames"), 2048);
        if (p->max_block_frames == 0 || p->max_block_frames > MUSICOS_DSP_MAX_FRAMES)
            p->max_block_frames = MUSICOS_DSP_MAX_FRAMES;
        p->preferred_block_frames = (uint32_t)json_int_or(json_get(caps, "preferred_block_frames"), 512);
        const JsonVal *sd = json_get(caps, "supports_drain");
        p->supports_drain = (sd && sd->type == JSON_BOOL && sd->bval) ? 1 : 0;
        const JsonVal *rt = json_get(caps, "realtime_safe_params");
        p->realtime_safe_params = (rt && rt->type == JSON_BOOL && rt->bval) ? 1 : 0;

        p->block_rate_count = 0;
        const JsonVal *bbr = json_get(caps, "block_frames_by_rate");
        if (bbr && bbr->type == JSON_OBJ) {
            for (const JsonVal *c = bbr->child; c && p->block_rate_count < 12; c = c->next) {
                if (!c->key || c->key_len == 0 || c->key_len >= 16) continue;
                char rk[16];
                memcpy(rk, c->key, c->key_len);
                rk[c->key_len] = '\0';
                uint32_t rate = (uint32_t)atoi(rk);
                uint32_t frames = (uint32_t)json_int_or(c, 0);
                if (rate > 0 && frames > 0 && frames <= MUSICOS_DSP_MAX_FRAMES) {
                    p->block_by_rate[p->block_rate_count].rate = rate;
                    p->block_by_rate[p->block_rate_count].frames = frames;
                    p->block_rate_count++;
                }
            }
        }
    }

    p->effect_count = 0;
    const JsonVal *effs = json_get(root, "effects");
    if (effs && effs->type == JSON_ARR) {
        for (const JsonVal *e = effs->child; e && p->effect_count < DSP_MAX_EFFECTS; e = e->next) {
            if (e->type != JSON_OBJ) continue;
            DspEffectItem *ei = &p->effects[p->effect_count];
            memset(ei, 0, sizeof(*ei));
            if (!json_str_to(json_get(e, "id"), ei->id, sizeof(ei->id)) || !dsp_id_valid(ei->id))
                continue;
            if (!json_str_to(json_get(e, "title"), ei->title, sizeof(ei->title)))
                snprintf(ei->title, sizeof(ei->title), "%s", ei->id);
            (void)json_str_to(json_get(e, "description"), ei->description, sizeof(ei->description));
            (void)json_str_to(json_get(e, "group"), ei->group, sizeof(ei->group));
            const JsonVal *de = json_get(e, "default_enabled");
            ei->default_enabled = (de && de->type == JSON_BOOL && de->bval) ? 1 : 0;
            ei->enabled = ei->default_enabled;
            const JsonVal *cor = json_get(e, "changes_output_rate");
            ei->changes_output_rate = (cor && cor->type == JSON_BOOL && cor->bval) ? 1 : 0;
            ei->headroom_db = (float)json_num_or(json_get(e, "headroom_db"), 0.0);
            const JsonVal *hah = json_get(e, "host_apply_headroom");
            ei->host_apply_headroom = (hah && hah->type == JSON_BOOL && hah->bval) ? 1 : 0;

            const JsonVal *sr = json_get(e, "supported_sample_rates");
            if (sr && sr->type == JSON_ARR) {
                for (const JsonVal *r = sr->child; r && ei->rate_count < 12; r = r->next) {
                    uint32_t rv = (uint32_t)json_int_or(r, 0);
                    if (rv > 0) ei->supported_rates[ei->rate_count++] = rv;
                }
            }
            const JsonVal *routes = json_get(e, "supported_routes");
            if (routes && routes->type == JSON_ARR) {
                for (const JsonVal *rt = routes->child; rt; rt = rt->next) {
                    char rs[16] = { 0 };
                    if (json_str_to(rt, rs, sizeof(rs))) ei->route_mask |= dsp_route_bit(rs);
                }
            }
            if (ei->route_mask == 0u) ei->route_mask = DSP_ROUTE_ALL;

            const JsonVal *rr = json_get(e, "rate_ratios");
            if (rr && rr->type == JSON_OBJ) {
                for (const JsonVal *c = rr->child; c && ei->ratio_count < 8; c = c->next) {
                    if (!c->key || c->key_len == 0 || c->key_len >= 16) continue;
                    char rk[16];
                    memcpy(rk, c->key, c->key_len);
                    rk[c->key_len] = '\0';
                    uint32_t rate = (uint32_t)atoi(rk);
                    uint32_t ratio = (uint32_t)json_int_or(c, 1);
                    if (rate > 0 && (ratio == 1u || ratio == 2u || ratio == 4u)) {
                        ei->rate_ratios[ei->ratio_count].rate = rate;
                        ei->rate_ratios[ei->ratio_count].ratio = ratio;
                        ei->ratio_count++;
                    }
                }
            }

            const JsonVal *params = json_get(e, "params");
            if (params && params->type == JSON_ARR) {
                for (const JsonVal *pm = params->child; pm && ei->param_count < DSP_MAX_PARAMS; pm = pm->next) {
                    if (pm->type != JSON_OBJ) continue;
                    DspParamItem item;
                    parse_param(pm, &item);
                    if (item.key[0]) ei->params[ei->param_count++] = item;
                }
            }
            snprintf(ei->effective_state, sizeof(ei->effective_state), "%s",
                     ei->enabled ? "active" : "off");
            p->effect_count++;
        }
    }

    p->probed = 1;
    return 0;
}

void dsp_registry_apply_effect_states(DspProviderInfo *p, const JsonVal *states_arr) {
    if (!p || !states_arr || states_arr->type != JSON_ARR) return;
    for (const JsonVal *s = states_arr->child; s; s = s->next) {
        if (s->type != JSON_OBJ) continue;
        char eid[33] = { 0 };
        if (!json_str_to(json_get(s, "id"), eid, sizeof(eid))) continue;
        for (int i = 0; i < p->effect_count; i++) {
            if (strcmp(p->effects[i].id, eid) != 0) continue;
            (void)json_str_to(json_get(s, "effective_state"),
                              p->effects[i].effective_state,
                              sizeof(p->effects[i].effective_state));
            p->effects[i].bypass_reason[0] = '\0';
            (void)json_str_to(json_get(s, "bypass_reason"),
                              p->effects[i].bypass_reason,
                              sizeof(p->effects[i].bypass_reason));
        }
    }
}
