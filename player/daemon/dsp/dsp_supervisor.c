/* daemon/dsp/dsp_supervisor.c - out-of-process DSP lifecycle supervisor (RFC-0004).
 *
 * Locking invariant: NEVER acquires g_eng.mu; NEVER holds g_dsp_rt_mu across
 * control-plane I/O or waitpid().
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "daemon/dsp/dsp_internal.h"
#include "shared/log.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(MUSICOS_WASM)
void dsp_supervisor_start(void) {}
void dsp_supervisor_shutdown(void) {}
void dsp_supervisor_suspend(void) {}
void dsp_supervisor_tick(void) {}
void dsp_supervisor_reload_providers(const char *id) { (void)id; }
int dsp_supervisor_take_reopen_needed(void) { return 0; }
int dsp_supervisor_take_dirty(void) { return 0; }
void dsp_get_snapshot(DspSnapshot *o) { if (o) memset(o, 0, sizeof(*o)); }
int dsp_set_enabled(int e) { (void)e; return -ENOSYS; }
int dsp_select_provider(const char *p) { (void)p; return -ENOSYS; }
int dsp_set_effect(const char *p, const char *e, int h, int en, const char *j) { (void)p; (void)e; (void)h; (void)en; (void)j; return -ENOSYS; }
int dsp_reset_provider(const char *p, const char *e) { (void)p; (void)e; return -ENOSYS; }
int dsp_set_extra_routes(int hm, int m, int hu, int u, int hb, int b) { (void)hm; (void)m; (void)hu; (void)u; (void)hb; (void)b; return -ENOSYS; }
void dsp_config_flush(void) {}
void dsp_supervisor_notify_stream_open(int sr, int or_, int rr, int ch, const char *rt) { (void)sr; (void)or_; (void)rr; (void)ch; (void)rt; }
void dsp_supervisor_notify_stream_close(void) {}
void dsp_supervisor_notify_fault(uint32_t sid, const char *r) { (void)sid; (void)r; }
#else /* !MUSICOS_WASM */

typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    pthread_t thr;
    int started;
    int stop;
    unsigned pending_cmds;

    DspConfig cfg;
    int cfg_dirty;
    uint64_t cfg_dirty_ms;

    int provider_count;
    DspProviderInfo providers[DSP_MAX_PROVIDERS];

    char active_provider[33];
    DspRuntimeState state;
    char bypass_reason[32];
    char error[128];
    float headroom_db;
    int stream_open;
    int stream_src_rate;
    int stream_out_rate;
    int stream_ratio;
    int stream_channels;
    char stream_route[16];
    int reopen_needed;
    int dirty_event;
    uint64_t param_gen;

    DspChildProc child;
    uint64_t fault_times[4];
    int fault_window_count;
    uint64_t backoff_until_ms;
} DspSupervisor;

static DspSupervisor g_sup = {
    .mu = PTHREAD_MUTEX_INITIALIZER,
    .cv = PTHREAD_COND_INITIALIZER,
};

static DspProviderInfo *find_provider_locked(const char *id) {
    if (!id || !id[0]) return NULL;
    for (int i = 0; i < g_sup.provider_count; i++) {
        if (strcmp(g_sup.providers[i].id, id) == 0) return &g_sup.providers[i];
    }
    return NULL;
}

static void refresh_spec_cache_locked(void) {
    DspSpecCache sc;
    dsp_config_build_spec_cache(g_sup.cfg.enabled, &g_sup.cfg.extra_routes,
                                find_provider_locked(g_sup.cfg.selected_provider), &sc);
    dsp_host_update_spec_cache(&sc);
}

static void check_rate_reopen_locked(void) {
    if (!g_sup.stream_open) return;
    int new_out = 0, new_ratio = 1, prom = 0;
    dsp_host_query_output_spec(g_sup.stream_src_rate, g_sup.stream_channels,
                               g_sup.stream_route, &new_out, &new_ratio, &prom);
    if (new_out != g_sup.stream_out_rate) g_sup.reopen_needed = 1;
}

static void reap_retired_sessions(void) {
    DspDataSession *reap[DSP_RETIRED_MAX];
    int n = dsp_host_pop_retired_sessions(reap, DSP_RETIRED_MAX);
    for (int i = 0; i < n; i++) dsp_host_destroy_session(reap[i]);
}

static void stop_child_and_sessions(int graceful) {
    DspDataSession *act = dsp_host_take_active_session();
    if (act) dsp_host_destroy_session(act);
    reap_retired_sessions();
    dsp_ipc_stop_child(&g_sup.child, graceful);
}

static int spawn_cancelled_cb(void *ctx) {
    (void)ctx;
    pthread_mutex_lock(&g_sup.mu);
    int c = g_sup.stop || (g_sup.pending_cmds & (DSP_CMD_SHUTDOWN | DSP_CMD_SUSPEND));
    pthread_mutex_unlock(&g_sup.mu);
    return c;
}

static void handle_fault(void) {
    stop_child_and_sessions(0);
    uint64_t now = dsp_monotonic_ms();
    int fast = (getenv("MUSICOS_DSP_TEST_FAST_BACKOFF") != NULL);

    int kept = 0;
    for (int i = 0; i < g_sup.fault_window_count; i++)
        if (now - g_sup.fault_times[i] <= 30000u) g_sup.fault_times[kept++] = g_sup.fault_times[i];
    if (kept < 4) g_sup.fault_times[kept++] = now;
    g_sup.fault_window_count = kept;

    pthread_mutex_lock(&g_sup.mu);
    if (g_sup.fault_window_count > 3) {
        g_sup.state = DSP_STATE_ERROR;
        snprintf(g_sup.error, sizeof(g_sup.error), "provider fault limit exceeded");
        g_sup.backoff_until_ms = 0u;
    } else {
        static const uint64_t normal_ms[3] = { 1000u, 3000u, 10000u };
        static const uint64_t fast_ms[3] = { 50u, 100u, 200u };
        int idx = g_sup.fault_window_count - 1;
        if (idx < 0) idx = 0; else if (idx > 2) idx = 2;
        g_sup.backoff_until_ms = now + (fast ? fast_ms[idx] : normal_ms[idx]);
        g_sup.state = DSP_STATE_BYPASSED;
        snprintf(g_sup.bypass_reason, sizeof(g_sup.bypass_reason), "fault_recovery");
    }
    g_sup.dirty_event = 1;
    pthread_mutex_unlock(&g_sup.mu);
}

static void copy_effect_states_locked(const DspProviderInfo *src) {
    DspProviderInfo *live = find_provider_locked(g_sup.active_provider);
    if (!live || !src) return;
    for (int i = 0; i < live->effect_count && i < src->effect_count; i++) {
        snprintf(live->effects[i].effective_state, sizeof(live->effects[i].effective_state),
                 "%s", src->effects[i].effective_state);
        snprintf(live->effects[i].bypass_reason, sizeof(live->effects[i].bypass_reason),
                 "%s", src->effects[i].bypass_reason);
    }
}

static void open_active_stream_session(void) {
    DspProviderInfo snap;
    int in_rate, out_rate, ratio, channels;
    char route[16];
    uint64_t pgen;
    pthread_mutex_lock(&g_sup.mu);
    DspProviderInfo *p = find_provider_locked(g_sup.active_provider);
    if (!p || !g_sup.stream_open) { pthread_mutex_unlock(&g_sup.mu); return; }
    snap = *p;
    in_rate = g_sup.stream_src_rate; out_rate = g_sup.stream_out_rate;
    ratio = g_sup.stream_ratio; channels = g_sup.stream_channels;
    snprintf(route, sizeof(route), "%s", g_sup.stream_route);
    pgen = g_sup.param_gen;
    pthread_mutex_unlock(&g_sup.mu);

    float hr = 0.0f;
    DspProviderInfo states_copy = snap;
    DspDataSession *sess = dsp_ipc_open_session(&g_sup.child, &snap, in_rate, out_rate,
                                                ratio, channels, route, pgen,
                                                &states_copy, &hr);
    if (!sess) return;

    dsp_host_publish_session(sess);
    pthread_mutex_lock(&g_sup.mu);
    copy_effect_states_locked(&states_copy);
    g_sup.headroom_db = hr;
    g_sup.state = DSP_STATE_ACTIVE;
    g_sup.bypass_reason[0] = '\0';
    g_sup.dirty_event = 1;
    pthread_mutex_unlock(&g_sup.mu);
}

static void push_live_config(void) {
    DspProviderInfo snap;
    uint64_t pgen;
    pthread_mutex_lock(&g_sup.mu);
    DspProviderInfo *p = find_provider_locked(g_sup.active_provider);
    if (!p) { pthread_mutex_unlock(&g_sup.mu); return; }
    snap = *p;
    pgen = g_sup.param_gen;
    pthread_mutex_unlock(&g_sup.mu);

    DspProviderInfo states_copy = snap;
    int needs_reopen = 0;
    if (dsp_ipc_set_config(&g_sup.child, &snap, pgen, &states_copy, &needs_reopen) != 0) return;

    pthread_mutex_lock(&g_sup.mu);
    copy_effect_states_locked(&states_copy);
    if (needs_reopen && g_sup.stream_open) g_sup.reopen_needed = 1;
    g_sup.dirty_event = 1;
    pthread_mutex_unlock(&g_sup.mu);
}

static void close_active_session_if_any(void) {
    DspDataSession *act = dsp_host_take_active_session();
    if (act) {
        (void)dsp_ipc_close_session(&g_sup.child, act->session_id);
        dsp_host_destroy_session(act);
    }
}

static void *supervisor_main(void *arg) {
    (void)arg;
    for (;;) {
        reap_retired_sessions();
        pthread_mutex_lock(&g_sup.mu);
        while (!g_sup.stop && g_sup.pending_cmds == 0u) {
            if (g_sup.backoff_until_ms > 0u) {
                uint64_t now = dsp_monotonic_ms();
                if (now >= g_sup.backoff_until_ms) {
                    g_sup.backoff_until_ms = 0u;
                    g_sup.pending_cmds |= DSP_CMD_RECONCILE;
                    break;
                }
                struct timespec ts;
                clock_gettime(CLOCK_REALTIME, &ts);
                uint64_t wait_ms = g_sup.backoff_until_ms - now;
                if (wait_ms > 100u) wait_ms = 100u;
                ts.tv_nsec += (long)(wait_ms * 1000000u);
                if (ts.tv_nsec >= 1000000000L) { ts.tv_sec += ts.tv_nsec / 1000000000L; ts.tv_nsec %= 1000000000L; }
                pthread_cond_timedwait(&g_sup.cv, &g_sup.mu, &ts);
            } else {
                pthread_cond_wait(&g_sup.cv, &g_sup.mu);
            }
        }
        unsigned cmds = g_sup.pending_cmds;
        g_sup.pending_cmds = 0u;
        int stopping = g_sup.stop || (cmds & DSP_CMD_SHUTDOWN);
        pthread_mutex_unlock(&g_sup.mu);

        reap_retired_sessions();
        if (stopping) { stop_child_and_sessions(1); break; }
        if (cmds & DSP_CMD_SUSPEND) {
            stop_child_and_sessions(1);
            pthread_mutex_lock(&g_sup.mu);
            g_sup.state = g_sup.cfg.enabled ? DSP_STATE_IDLE : DSP_STATE_OFF;
            pthread_mutex_unlock(&g_sup.mu);
            continue;
        }
        if (cmds & DSP_CMD_FAULT) { handle_fault(); continue; }

        if (cmds & DSP_CMD_STREAM_CLOSE) {
            close_active_session_if_any();
            pthread_mutex_lock(&g_sup.mu);
            if (g_sup.state == DSP_STATE_ACTIVE ||
                (g_sup.state == DSP_STATE_BYPASSED && g_sup.backoff_until_ms == 0u)) {
                g_sup.state = DSP_STATE_IDLE; g_sup.bypass_reason[0] = '\0'; g_sup.dirty_event = 1;
            }
            pthread_mutex_unlock(&g_sup.mu);
        }

        if (cmds & (DSP_CMD_RECONCILE | DSP_CMD_STREAM_OPEN)) {
            int want_enabled = 0, need_restart = 0, stream_open = 0, latched_err = 0;
            DspProviderInfo target;
            memset(&target, 0, sizeof(target));

            pthread_mutex_lock(&g_sup.mu);
            want_enabled = g_sup.cfg.enabled;
            stream_open = g_sup.stream_open;
            latched_err = (g_sup.state == DSP_STATE_ERROR);
            DspProviderInfo *p = find_provider_locked(g_sup.cfg.selected_provider);
            if (p) target = *p;
            if (!want_enabled || !p || strcmp(g_sup.active_provider, target.id) != 0) need_restart = 1;
            if (!want_enabled) {
                g_sup.state = DSP_STATE_OFF; g_sup.active_provider[0] = '\0'; g_sup.error[0] = '\0'; g_sup.bypass_reason[0] = '\0';
            } else if (!p) {
                g_sup.active_provider[0] = '\0'; g_sup.state = DSP_STATE_ERROR;
                snprintf(g_sup.error, sizeof(g_sup.error), "selected provider unavailable");
                g_sup.dirty_event = 1;
            }
            pthread_mutex_unlock(&g_sup.mu);

            if (!want_enabled || !target.id[0]) { stop_child_and_sessions(1); continue; }
            if (latched_err || (g_sup.backoff_until_ms > 0u && dsp_monotonic_ms() < g_sup.backoff_until_ms))
                continue;
            if (need_restart && g_sup.child.pid > 0) stop_child_and_sessions(1);

            if (g_sup.child.pid < 0) {
                pthread_mutex_lock(&g_sup.mu); g_sup.state = DSP_STATE_STARTING; pthread_mutex_unlock(&g_sup.mu);
                DspProviderInfo parsed;
                if (dsp_ipc_spawn_and_hello(&g_sup.child, &target, spawn_cancelled_cb, NULL, &parsed) != 0) {
                    handle_fault(); continue;
                }
                pthread_mutex_lock(&g_sup.mu);
                DspProviderInfo *live = find_provider_locked(target.id);
                if (live) {
                    *live = parsed; dsp_config_apply_to_provider(&g_sup.cfg, live);
                    refresh_spec_cache_locked();
                    snprintf(g_sup.active_provider, sizeof(g_sup.active_provider), "%s", live->id);
                    g_sup.error[0] = '\0'; g_sup.bypass_reason[0] = '\0'; g_sup.state = DSP_STATE_IDLE; g_sup.dirty_event = 1;
                    check_rate_reopen_locked();
                }
                pthread_mutex_unlock(&g_sup.mu);
            }
            int route_ok = 1; const char *br = "";
            pthread_mutex_lock(&g_sup.mu);
            stream_open = g_sup.stream_open;
            if (stream_open && !dsp_route_opt_in_allowed(&g_sup.cfg.extra_routes, g_sup.stream_route)) {
                route_ok = 0; br = dsp_route_bypass_reason(g_sup.stream_route);
            }
            pthread_mutex_unlock(&g_sup.mu);
            if (stream_open && !route_ok) {
                close_active_session_if_any();
                pthread_mutex_lock(&g_sup.mu);
                g_sup.state = DSP_STATE_BYPASSED;
                snprintf(g_sup.bypass_reason, sizeof(g_sup.bypass_reason), "%s", br);
                g_sup.dirty_event = 1;
                pthread_mutex_unlock(&g_sup.mu);
            } else if (stream_open && ((cmds & DSP_CMD_STREAM_OPEN) || dsp_host_active_session_id() == 0u)) {
                close_active_session_if_any();
                open_active_stream_session();
            }
        }
        if (cmds & DSP_CMD_SET_CONFIG) push_live_config();
    }
    return NULL;
}

static void wake_supervisor_locked(unsigned cmd) {
    g_sup.pending_cmds |= cmd;
    pthread_cond_broadcast(&g_sup.cv);
}

static void normalize_selected_locked(void) {
    if (g_sup.provider_count > 0 && !find_provider_locked(g_sup.cfg.selected_provider)) {
        if (g_sup.cfg.selected_provider[0])
            LOG_I("dsp", "selected provider '%s' missing; falling back to '%s'\n",
                  g_sup.cfg.selected_provider, g_sup.providers[0].id);
        snprintf(g_sup.cfg.selected_provider, sizeof(g_sup.cfg.selected_provider),
                 "%s", g_sup.providers[0].id);
    }
    if (!g_sup.cfg.enabled) {
        g_sup.state = DSP_STATE_OFF;
        g_sup.error[0] = '\0';
    } else if (find_provider_locked(g_sup.cfg.selected_provider)) {
        if (g_sup.state == DSP_STATE_OFF || g_sup.state == DSP_STATE_ERROR)
            g_sup.state = DSP_STATE_STARTING;
        g_sup.error[0] = '\0';
    } else {
        g_sup.state = DSP_STATE_ERROR;
        snprintf(g_sup.error, sizeof(g_sup.error), "no DSP providers available");
    }
}

void dsp_supervisor_start(void) {
    pthread_mutex_lock(&g_sup.mu);
    if (g_sup.started) { pthread_mutex_unlock(&g_sup.mu); return; }
    g_sup.stop = 0; g_sup.pending_cmds = 0u;
    dsp_ipc_init(&g_sup.child);
    g_sup.fault_window_count = 0; g_sup.backoff_until_ms = 0u;
    g_sup.reopen_needed = 0; g_sup.dirty_event = 0;
    g_sup.error[0] = '\0'; g_sup.bypass_reason[0] = '\0'; g_sup.active_provider[0] = '\0';
    g_sup.state = DSP_STATE_OFF;

    g_sup.provider_count = dsp_registry_discover(g_sup.providers, DSP_MAX_PROVIDERS);
    dsp_config_load(&g_sup.cfg);
    normalize_selected_locked();
    refresh_spec_cache_locked();

    if (pthread_create(&g_sup.thr, NULL, supervisor_main, NULL) == 0) {
        g_sup.started = 1;
        if (g_sup.cfg.enabled && find_provider_locked(g_sup.cfg.selected_provider))
            wake_supervisor_locked(DSP_CMD_RECONCILE);
    }
    pthread_mutex_unlock(&g_sup.mu);
    dsp_routes_register_mix();
}

void dsp_supervisor_reload_providers(const char *changed_id) {
    DspProviderInfo fresh[DSP_MAX_PROVIDERS];
    int n = dsp_registry_discover(fresh, DSP_MAX_PROVIDERS);
    pthread_mutex_lock(&g_sup.mu);
    for (int i = 0; i < n; i++) {
        if (changed_id && changed_id[0] && strcmp(fresh[i].id, changed_id) == 0) continue;
        DspProviderInfo *old = find_provider_locked(fresh[i].id);
        if (old && old->probed && strcmp(old->exec_path, fresh[i].exec_path) == 0)
            fresh[i] = *old;
    }
    g_sup.provider_count = n;
    for (int i = 0; i < n; i++) g_sup.providers[i] = fresh[i];
    if (changed_id && changed_id[0] && strcmp(g_sup.active_provider, changed_id) == 0)
        g_sup.active_provider[0] = '\0';
    g_sup.fault_window_count = 0; g_sup.backoff_until_ms = 0u;
    normalize_selected_locked();
    refresh_spec_cache_locked();
    check_rate_reopen_locked();
    g_sup.dirty_event = 1;
    if (g_sup.started) wake_supervisor_locked(DSP_CMD_RECONCILE);
    pthread_mutex_unlock(&g_sup.mu);
}

void dsp_supervisor_shutdown(void) {
    dsp_routes_unregister_mix();
    dsp_config_flush();
    pthread_mutex_lock(&g_sup.mu);
    if (!g_sup.started) { pthread_mutex_unlock(&g_sup.mu); return; }
    g_sup.stop = 1;
    wake_supervisor_locked(DSP_CMD_SHUTDOWN);
    pthread_t t = g_sup.thr;
    pthread_mutex_unlock(&g_sup.mu);

    pthread_join(t, NULL);
    dsp_host_reset_globals();
    pthread_mutex_lock(&g_sup.mu);
    g_sup.started = 0;
    g_sup.state = DSP_STATE_OFF;
    g_sup.active_provider[0] = '\0';
    pthread_mutex_unlock(&g_sup.mu);
}

void dsp_supervisor_suspend(void) {
    dsp_config_flush();
    pthread_mutex_lock(&g_sup.mu);
    if (g_sup.started) wake_supervisor_locked(DSP_CMD_SUSPEND);
    pthread_mutex_unlock(&g_sup.mu);
}

static void flush_config_locked_if(int force) {
    if (!g_sup.cfg_dirty) return;
    if (!force && dsp_monotonic_ms() - g_sup.cfg_dirty_ms < 1000u) return;
    g_sup.cfg_dirty = 0;
    DspConfig snap = g_sup.cfg;
    pthread_mutex_unlock(&g_sup.mu);
    dsp_config_save_now(&snap);
    pthread_mutex_lock(&g_sup.mu);
}

void dsp_supervisor_tick(void) {
    pthread_mutex_lock(&g_sup.mu);
    flush_config_locked_if(0);
    pthread_mutex_unlock(&g_sup.mu);
}

void dsp_config_flush(void) {
    pthread_mutex_lock(&g_sup.mu);
    flush_config_locked_if(1);
    pthread_mutex_unlock(&g_sup.mu);
}

int dsp_supervisor_take_reopen_needed(void) {
    pthread_mutex_lock(&g_sup.mu);
    int r = g_sup.reopen_needed;
    g_sup.reopen_needed = 0;
    pthread_mutex_unlock(&g_sup.mu);
    return r;
}

int dsp_supervisor_take_dirty(void) {
    pthread_mutex_lock(&g_sup.mu);
    int d = g_sup.dirty_event;
    g_sup.dirty_event = 0;
    pthread_mutex_unlock(&g_sup.mu);
    return d;
}

void dsp_get_snapshot(DspSnapshot *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    pthread_mutex_lock(&g_sup.mu);
    out->available = g_sup.provider_count > 0 ? 1 : 0;
    out->enabled = g_sup.cfg.enabled;
    snprintf(out->selected_provider, sizeof(out->selected_provider), "%s", g_sup.cfg.selected_provider);
    snprintf(out->active_provider, sizeof(out->active_provider), "%s", g_sup.active_provider);
    out->state = g_sup.state;
    snprintf(out->bypass_reason, sizeof(out->bypass_reason), "%s", g_sup.bypass_reason);
    out->latency_frames = (uint32_t)dsp_host_provider_latency_frames();
    out->in_rate = g_sup.stream_open ? g_sup.stream_src_rate : 0;
    out->out_rate = g_sup.stream_open ? g_sup.stream_out_rate : 0;
    out->stream_channels = g_sup.stream_open ? g_sup.stream_channels : 0;
    out->headroom_db = g_sup.headroom_db;
    snprintf(out->error, sizeof(out->error), "%s", g_sup.error);
    out->provider_count = g_sup.provider_count;
    for (int i = 0; i < g_sup.provider_count; i++) out->providers[i] = g_sup.providers[i];
    out->extra_routes = g_sup.cfg.extra_routes;
    pthread_mutex_unlock(&g_sup.mu);
}

static void commit_cfg_locked(unsigned cmd) {
    g_sup.cfg_dirty = 1;
    g_sup.cfg_dirty_ms = dsp_monotonic_ms();
    refresh_spec_cache_locked();
    check_rate_reopen_locked();
    g_sup.dirty_event = 1;
    if (cmd) wake_supervisor_locked(cmd);
}

int dsp_set_enabled(int enabled) {
    pthread_mutex_lock(&g_sup.mu);
    g_sup.cfg.enabled = enabled ? 1 : 0;
    g_sup.fault_window_count = 0; g_sup.backoff_until_ms = 0u;
    if (g_sup.state == DSP_STATE_ERROR) g_sup.state = DSP_STATE_OFF;
    commit_cfg_locked(DSP_CMD_RECONCILE);
    pthread_mutex_unlock(&g_sup.mu);
    return 0;
}

int dsp_select_provider(const char *provider_id) {
    if (!provider_id || !dsp_id_valid(provider_id)) return -EINVAL;
    pthread_mutex_lock(&g_sup.mu);
    DspProviderInfo *p = find_provider_locked(provider_id);
    if (!p) { pthread_mutex_unlock(&g_sup.mu); return -ENOENT; }
    snprintf(g_sup.cfg.selected_provider, sizeof(g_sup.cfg.selected_provider), "%s", p->id);
    g_sup.fault_window_count = 0; g_sup.backoff_until_ms = 0u;
    if (g_sup.state == DSP_STATE_ERROR) g_sup.state = DSP_STATE_IDLE;
    commit_cfg_locked(DSP_CMD_RECONCILE);
    pthread_mutex_unlock(&g_sup.mu);
    return 0;
}

int dsp_set_effect(const char *provider_id, const char *effect_id,
                   int has_enabled, int enabled, const char *params_json) {
    pthread_mutex_lock(&g_sup.mu);
    DspProviderInfo *p = find_provider_locked(provider_id ? provider_id : g_sup.cfg.selected_provider);
    if (!p) { pthread_mutex_unlock(&g_sup.mu); return -ENOENT; }
    int rc = dsp_config_apply_effect_json(p, effect_id, has_enabled, enabled, params_json);
    if (rc != 0) { pthread_mutex_unlock(&g_sup.mu); return rc; }
    dsp_config_capture_provider(&g_sup.cfg, p);
    g_sup.param_gen++;
    commit_cfg_locked(strcmp(p->id, g_sup.active_provider) == 0 ? DSP_CMD_SET_CONFIG : 0u);
    pthread_mutex_unlock(&g_sup.mu);
    return 0;
}

int dsp_reset_provider(const char *provider_id, const char *effect_id) {
    pthread_mutex_lock(&g_sup.mu);
    DspProviderInfo *p = find_provider_locked(provider_id ? provider_id : g_sup.cfg.selected_provider);
    if (!p) { pthread_mutex_unlock(&g_sup.mu); return -ENOENT; }
    dsp_config_reset_provider_defaults(p, effect_id);
    dsp_config_capture_provider(&g_sup.cfg, p);
    g_sup.param_gen++;
    commit_cfg_locked(strcmp(p->id, g_sup.active_provider) == 0 ? DSP_CMD_SET_CONFIG : 0u);
    pthread_mutex_unlock(&g_sup.mu);
    return 0;
}

int dsp_set_extra_routes(int has_mix, int mix, int has_usbdac, int usbdac,
                         int has_btsink, int btsink) {
    if (!has_mix && !has_usbdac && !has_btsink) return -EINVAL;
    pthread_mutex_lock(&g_sup.mu);
    if (has_mix) g_sup.cfg.extra_routes.mix = mix ? 1 : 0;
    if (has_usbdac) g_sup.cfg.extra_routes.usbdac = usbdac ? 1 : 0;
    if (has_btsink) g_sup.cfg.extra_routes.btsink = btsink ? 1 : 0;
    commit_cfg_locked(DSP_CMD_RECONCILE);
    pthread_mutex_unlock(&g_sup.mu);
    return 0;
}

void dsp_supervisor_notify_stream_open(int src_rate, int out_rate, int rate_ratio,
                                       int channels, const char *route) {
    pthread_mutex_lock(&g_sup.mu);
    g_sup.stream_open = 1;
    g_sup.stream_src_rate = src_rate;
    g_sup.stream_out_rate = out_rate;
    g_sup.stream_ratio = rate_ratio;
    g_sup.stream_channels = channels;
    snprintf(g_sup.stream_route, sizeof(g_sup.stream_route), "%s", route ? route : "wired");
    if (g_sup.started && g_sup.cfg.enabled) wake_supervisor_locked(DSP_CMD_STREAM_OPEN);
    pthread_mutex_unlock(&g_sup.mu);
}

void dsp_supervisor_notify_stream_close(void) {
    pthread_mutex_lock(&g_sup.mu);
    g_sup.stream_open = 0;
    if (g_sup.started) wake_supervisor_locked(DSP_CMD_STREAM_CLOSE);
    pthread_mutex_unlock(&g_sup.mu);
}

void dsp_supervisor_notify_fault(uint32_t session_id, const char *reason) {
    LOG_I("dsp", "session %u fault: %s (immediate fallback)\n",
          session_id, reason ? reason : "unknown");
    pthread_mutex_lock(&g_sup.mu);
    snprintf(g_sup.error, sizeof(g_sup.error), "%s", reason ? reason : "fault");
    if (g_sup.started) wake_supervisor_locked(DSP_CMD_FAULT);
    pthread_mutex_unlock(&g_sup.mu);
}

#endif /* !MUSICOS_WASM */
