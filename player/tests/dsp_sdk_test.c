// SPDX-License-Identifier: GPL-3.0-or-later
/* tests/dsp_sdk_test.c - E2E RPC + MIT Frontend SDK tests for RFC-0004 DSP domain. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "daemon/core/player.h"
#include "daemon/core/settings.h"
#include "daemon/dsp/dsp.h"
#include "daemon/dsp/dsp_addon.h"
#include "daemon/library/library.h"
#include "daemon/rpc/rpc.h"
#include "daemon/rpc/rpc_internal.h"
#include "musicos_frontend/mf.h"
#include "platform/inproc/inproc_bridge.h"
#include "shared/fsutil.h"
#include "shared/pathcfg.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static int g_fails;
#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        g_fails++; \
    } \
} while (0)

static void sleep_ms(int ms) {
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

typedef struct {
    int dsp_events;
} TestCtx;

static void on_ev(void *user_ctx, const MfEvent *ev) {
    TestCtx *c = (TestCtx *)user_ctx;
    if (ev->kind == MF_EV_EXT_STATUS && ev->u.ext.domain == MF_EXT_DSP)
        c->dsp_events++;
}

static MfOpState wait_op(MfClient *mf, MfOpId op, int timeout_ms) {
    for (int t = 0; t < timeout_ms; t += 10) {
        (void)mf_tick(mf);
        MfOpState st = mf_op_state(mf, op);
        if (st != MF_OP_PENDING && st != MF_OP_UNKNOWN) return st;
        sleep_ms(10);
    }
    return mf_op_state(mf, op);
}

static void pump_until_probed(MfClient *mf, RpcServer *srv, const char *pid) {
    for (int t = 0; t < 3000; t += 20) {
        if (dsp_supervisor_take_dirty()) rpc_dsp_emit_changed(srv);
        (void)mf_tick(mf);
        const MfDspView *v = mf_dsp_view(mf);
        if (v && strcmp(v->active_provider, pid) == 0) {
            for (int i = 0; i < v->provider_count; i++) {
                if (strcmp(v->providers[i].id, pid) == 0 && v->providers[i].probed)
                    return;
            }
        }
        sleep_ms(20);
    }
}

int main(void) {
    char orig_cwd[512];
    if (!getcwd(orig_cwd, sizeof(orig_cwd))) return 2;
    char reverb_bin[600];
    snprintf(reverb_bin, sizeof(reverb_bin), "%s/musicos-dsp-reverb-host", orig_cwd);

    char tmpdir[] = "/tmp/musicos-dsp-sdk-XXXXXX";
    if (!mkdtemp(tmpdir)) return 2;
    char dsp_dir[160], addon_dir[160], dropin_dir[160], db_path[192], mpath[256], mdoc[768];
    char helper_script[640];
    snprintf(dsp_dir, sizeof(dsp_dir), "%s/dsp.d", tmpdir);
    snprintf(addon_dir, sizeof(addon_dir), "%s/addons", tmpdir);
    snprintf(dropin_dir, sizeof(dropin_dir), "%s/dropin", tmpdir);
    snprintf(db_path, sizeof(db_path), "%s/library.db", tmpdir);
    snprintf(helper_script, sizeof(helper_script),
             "%s/../br2-external/board/musicos/rootfs-overlay/usr/bin/musicos-dsp-addon",
             orig_cwd);
    CHECK(fsutil_mkdir_p(dsp_dir) == 0);
    CHECK(fsutil_mkdir_p(addon_dir) == 0);
    CHECK(fsutil_mkdir_p(dropin_dir) == 0);
    setenv("MUSICOS_DB_PATH", db_path, 1);
    setenv("MUSICOS_DSP_DIR", dsp_dir, 1);
    setenv("MUSICOS_DSP_ADDON_DIR", addon_dir, 1);
    setenv("MUSICOS_DSP_DROPIN_DIR", dropin_dir, 1);
    setenv("MUSICOS_DSP_ADDON_SCRIPT", helper_script, 1);
    dsp_addon_reset();

    snprintf(mpath, sizeof(mpath), "%s/reverb.json", dsp_dir);
    snprintf(mdoc, sizeof(mdoc),
             "{\"id\":\"reverb\",\"name\":\"Stereo Reverb\",\"version\":\"1.0.0\",\"exec\":\"%s\"}\n",
             reverb_bin);
    CHECK(fsutil_write_atomic(mpath, mdoc, strlen(mdoc)) == 0);

    PlayerCore core;
    player_core_init(&core);
    core_settings_register_defaults(&core);
    library_init(music_db_path());
    dsp_supervisor_start();

    TestCtx ctx = { 0 };
    RpcServer *srv = NULL;
    MfConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.client_name = "dsp-sdk-test";
    cfg.role = MF_ROLE_PRIMARY;
    cfg.on_event = on_ev;
    cfg.user_ctx = &ctx;

    MusicosInprocBridge *bridge = musicos_inproc_bridge_open(&core, &srv, &cfg.transport);
    CHECK(bridge != NULL && srv != NULL);

    MfErrorInfo err;
    MfClient *mf = mf_open(&cfg, &err);
    CHECK(mf != NULL);
    for (int t = 0; t < 2000 && mf_sync_state(mf) != MF_SYNC_ONLINE; t += 10) {
        (void)mf_tick(mf);
        sleep_ms(10);
    }
    CHECK(mf_sync_state(mf) == MF_SYNC_ONLINE);

    /* 1. Verify "dsp" capability advertised in session.hello. */
    const MfHelloInfo *hi = mf_hello_info(mf);
    CHECK(hi != NULL && (hi->capabilities & MF_CAP_DSP) != 0);

    /* 2. Refresh dsp.get via MIT SDK. */
    CHECK(mf_dsp_refresh(mf) == MF_OK);
    for (int t = 0; t < 1000 && ctx.dsp_events == 0; t += 10) {
        (void)mf_tick(mf);
        sleep_ms(10);
    }
    const MfDspView *dv = mf_dsp_view(mf);
    CHECK(dv != NULL && dv->present && dv->available && !dv->enabled);
    CHECK(dv->provider_count == 1 && strcmp(dv->providers[0].id, "reverb") == 0);

    /* 3. Enable DSP -> async start + dsp.changed delivers full probed schema. */
    MfOpId op = 0;
    CHECK(mf_cmd_dsp_set_enabled(mf, true, &op) == MF_OK);
    CHECK(wait_op(mf, op, 1000) == MF_OP_APPLIED);
    pump_until_probed(mf, srv, "reverb");
    dv = mf_dsp_view(mf);
    CHECK(dv != NULL && dv->enabled && strcmp(dv->active_provider, "reverb") == 0);
    CHECK(dv->providers[0].probed && dv->providers[0].effect_count == 1);
    CHECK(dv->providers[0].effects[0].param_count == 6);

    /* 4. Set valid typed params (int + float + enum + bool) via mf_cmd_dsp_set_effect. */
    MfDspParamSet pset[4];
    memset(pset, 0, sizeof(pset));
    pset[0].key = "wet_pct"; pset[0].type = MF_DSP_PARAM_INT; pset[0].ival = 42;
    pset[1].key = "room_size"; pset[1].type = MF_DSP_PARAM_FLOAT; pset[1].fval = 0.75;
    pset[2].key = "preset"; pset[2].type = MF_DSP_PARAM_ENUM; pset[2].sval = "hall";
    pset[3].key = "freeze"; pset[3].type = MF_DSP_PARAM_BOOL; pset[3].bval = true;
    op = 0;
    CHECK(mf_cmd_dsp_set_effect(mf, "reverb", "reverb", true, true, pset, 4, &op) == MF_OK);
    CHECK(wait_op(mf, op, 1000) == MF_OP_APPLIED);
    for (int i = 0; i < 10; i++) (void)mf_tick(mf);

    dv = mf_dsp_view(mf);
    const MfDspEffectView *ef = &dv->providers[0].effects[0];
    int got_wet = -1, got_freeze = -1;
    double got_room = -1.0;
    char got_preset[32] = "";
    for (int i = 0; i < ef->param_count; i++) {
        if (!strcmp(ef->params[i].key, "wet_pct")) got_wet = (int)llround(ef->params[i].val_num);
        if (!strcmp(ef->params[i].key, "room_size")) got_room = ef->params[i].val_num;
        if (!strcmp(ef->params[i].key, "freeze")) got_freeze = ef->params[i].val_num != 0.0 ? 1 : 0;
        if (!strcmp(ef->params[i].key, "preset")) snprintf(got_preset, sizeof(got_preset), "%s", ef->params[i].val_str);
    }
    CHECK(got_wet == 42 && fabs(got_room - 0.75) < 0.01 && got_freeze == 1 && !strcmp(got_preset, "hall"));

    /* 5. Reject out-of-range param and unknown provider cleanly. */
    MfDspParamSet bad_p = { .key = "wet_pct", .type = MF_DSP_PARAM_INT, .ival = 999 };
    op = 0;
    CHECK(mf_cmd_dsp_set_effect(mf, "reverb", "reverb", false, false, &bad_p, 1, &op) == MF_OK);
    CHECK(wait_op(mf, op, 1000) == MF_OP_REJECTED);

    op = 0;
    CHECK(mf_cmd_dsp_select(mf, "nonexistent", &op) == MF_OK);
    CHECK(wait_op(mf, op, 1000) == MF_OP_REJECTED);

    /* 6. Reset restores declared defaults. */
    op = 0;
    CHECK(mf_cmd_dsp_reset(mf, "reverb", "reverb", &op) == MF_OK);
    CHECK(wait_op(mf, op, 1000) == MF_OP_APPLIED);
    for (int i = 0; i < 10; i++) (void)mf_tick(mf);
    dv = mf_dsp_view(mf);
    ef = &dv->providers[0].effects[0];
    for (int i = 0; i < ef->param_count; i++) {
        if (!strcmp(ef->params[i].key, "wet_pct"))
            CHECK((int)llround(ef->params[i].val_num) == 25);
        if (!strcmp(ef->params[i].key, "freeze"))
            CHECK(ef->params[i].val_num == 0.0);
    }

    /* 7. Phase 2 drop-in DSP add-on confirmation flow using real musicos-dsp-addon. */
    char stage[256], stage_bin[300], stage_exec[340], stage_man[340], stage_pj[340];
    snprintf(stage, sizeof(stage), "%s/pkg_myaddon", tmpdir);
    snprintf(stage_bin, sizeof(stage_bin), "%s/bin", stage);
    CHECK(fsutil_mkdir_p(stage_bin) == 0);
    snprintf(stage_exec, sizeof(stage_exec), "%s/run", stage_bin);
    char wrapper[768];
    snprintf(wrapper, sizeof(wrapper), "#!/bin/sh\nexec '%s' \"$@\"\n", reverb_bin);
    CHECK(fsutil_write_atomic(stage_exec, wrapper, strlen(wrapper)) == 0);
    CHECK(chmod(stage_exec, 0755) == 0);
    snprintf(stage_man, sizeof(stage_man), "%s/manifest.env", stage);
    const char *man_ok = "ADDON_SCHEMA=1\nADDON_KIND=dsp\nPROVIDER_ID=myaddon\nABI_MODE=standalone\n";
    CHECK(fsutil_write_atomic(stage_man, man_ok, strlen(man_ok)) == 0);
    snprintf(stage_pj, sizeof(stage_pj), "%s/provider.json", stage);
    const char *pj_ok = "{\"name\":\"My Dropin Reverb\",\"version\":\"1.0.0\",\"exec\":\"bin/run\"}\n";
    CHECK(fsutil_write_atomic(stage_pj, pj_ok, strlen(pj_ok)) == 0);

    char tar_cmd[1024], drop_tar[300], inst_dir[300];
    snprintf(drop_tar, sizeof(drop_tar), "%s/dsp-myaddon.tar.gz", dropin_dir);
    snprintf(inst_dir, sizeof(inst_dir), "%s/myaddon", addon_dir);
    snprintf(tar_cmd, sizeof(tar_cmd), "tar -czf '%s' -C '%s' .", drop_tar, stage);
    CHECK(system(tar_cmd) == 0);

    /* 7a. Pre-confirmation lstat scan detects drop-in without installing it. */
    int woke = 0;
    char rel_id[33] = "";
    CHECK(dsp_addon_tick(0, 1, &woke, rel_id, sizeof(rel_id)) == 1);
    CHECK(woke == 1 && rel_id[0] == '\0');
    struct stat st;
    CHECK(lstat(inst_dir, &st) != 0);
    rpc_dsp_emit_changed(srv);
    for (int i = 0; i < 10; i++) (void)mf_tick(mf);
    dv = mf_dsp_view(mf);
    CHECK(dv != NULL && !strcmp(dv->addon.pending, "install") &&
          !strcmp(dv->addon.provider_id, "myaddon") &&
          !strcmp(dv->addon.file, "dsp-myaddon.tar.gz") && dv->addon.size > 0);

    /* 7b. Cancel & Delete unlinks archive without running installer. */
    op = 0;
    CHECK(mf_cmd_dsp_addon_decide(mf, "myaddon", "install", false, &op) == MF_OK);
    CHECK(wait_op(mf, op, 1000) == MF_OP_APPLIED);
    for (int i = 0; i < 10; i++) (void)mf_tick(mf);
    dv = mf_dsp_view(mf);
    CHECK(dv && !strcmp(dv->addon.pending, "none") &&
          !strcmp(dv->addon.result, "discarded"));
    CHECK(lstat(drop_tar, &st) != 0 && lstat(inst_dir, &st) != 0);

    /* 7c. Confirmed install runs musicos-dsp-addon, hot-reloads & probes new provider. */
    CHECK(system(tar_cmd) == 0);
    CHECK(dsp_addon_tick(0, 1, &woke, rel_id, sizeof(rel_id)) == 1);
    op = 0;
    CHECK(mf_cmd_dsp_addon_decide(mf, "myaddon", "install", true, &op) == MF_OK);
    CHECK(wait_op(mf, op, 1000) == MF_OP_APPLIED);
    int done = 0;
    for (int t = 0; t < 3000; t += 20) {
        if (dsp_addon_tick(0, 0, &woke, rel_id, sizeof(rel_id))) {
            if (rel_id[0]) dsp_supervisor_reload_providers(rel_id);
            rpc_dsp_emit_changed(srv);
        }
        (void)mf_tick(mf);
        dv = mf_dsp_view(mf);
        if (dv && !dv->addon.busy && !strcmp(dv->addon.result, "installed")) {
            done = 1;
            break;
        }
        sleep_ms(20);
    }
    CHECK(done == 1);
    CHECK(dv && dv->provider_count == 2);
    op = 0;
    CHECK(mf_cmd_dsp_select(mf, "myaddon", &op) == MF_OK);
    CHECK(wait_op(mf, op, 1000) == MF_OP_APPLIED);
    pump_until_probed(mf, srv, "myaddon");
    dv = mf_dsp_view(mf);
    CHECK(dv && !strcmp(dv->active_provider, "myaddon"));

    /* 7d. Malicious archive (bad manifest PROVIDER_ID mismatch) is rejected cleanly. */
    char bad_tar[300], bad_rej[320], bad_log[320];
    snprintf(bad_tar, sizeof(bad_tar), "%s/dsp-evil.tar.gz", dropin_dir);
    snprintf(bad_rej, sizeof(bad_rej), "%s.rejected", bad_tar);
    snprintf(bad_log, sizeof(bad_log), "%s.log", bad_tar);
    snprintf(tar_cmd, sizeof(tar_cmd), "tar -czf '%s' -C '%s' .", bad_tar, stage);
    CHECK(system(tar_cmd) == 0);
    CHECK(dsp_addon_tick(0, 1, &woke, rel_id, sizeof(rel_id)) == 1);
    op = 0;
    CHECK(mf_cmd_dsp_addon_decide(mf, "evil", "install", true, &op) == MF_OK);
    CHECK(wait_op(mf, op, 1000) == MF_OP_APPLIED);
    int failed = 0;
    for (int t = 0; t < 3000; t += 20) {
        if (dsp_addon_tick(0, 0, &woke, rel_id, sizeof(rel_id)))
            rpc_dsp_emit_changed(srv);
        (void)mf_tick(mf);
        dv = mf_dsp_view(mf);
        if (dv && !dv->addon.busy && !strcmp(dv->addon.result, "failed")) {
            failed = 1;
            break;
        }
        sleep_ms(20);
    }
    CHECK(failed == 1 && dv && dv->addon.error[0] != '\0');
    CHECK(stat(bad_rej, &st) == 0 && stat(bad_log, &st) == 0);

    /* 7e. Confirmed removal of active addon falls back cleanly to built-in reverb. */
    char rm_flag[300];
    snprintf(rm_flag, sizeof(rm_flag), "%s/dsp-myaddon.remove", dropin_dir);
    CHECK(fsutil_write_atomic(rm_flag, "", 0) == 0);
    CHECK(dsp_addon_tick(0, 1, &woke, rel_id, sizeof(rel_id)) == 1);
    op = 0;
    CHECK(mf_cmd_dsp_addon_decide(mf, "myaddon", "remove", true, &op) == MF_OK);
    CHECK(wait_op(mf, op, 1000) == MF_OP_APPLIED);
    int removed = 0;
    for (int t = 0; t < 3000; t += 20) {
        if (dsp_addon_tick(0, 0, &woke, rel_id, sizeof(rel_id))) {
            if (rel_id[0]) dsp_supervisor_reload_providers(rel_id);
            rpc_dsp_emit_changed(srv);
        }
        (void)mf_tick(mf);
        dv = mf_dsp_view(mf);
        if (dv && !dv->addon.busy && !strcmp(dv->addon.result, "removed")) {
            removed = 1;
            break;
        }
        sleep_ms(20);
    }
    CHECK(removed == 1);
    pump_until_probed(mf, srv, "reverb");
    dv = mf_dsp_view(mf);
    CHECK(dv && dv->provider_count == 1 &&
          !strcmp(dv->selected_provider, "reverb") &&
          !strcmp(dv->active_provider, "reverb"));
    CHECK(lstat(inst_dir, &st) != 0 && lstat(rm_flag, &st) != 0);

    /* 8. Phase 3b extra audio route opt-ins via mf_cmd_dsp_set_routes. */
    CHECK(dv->routes.mix == 0 && dv->routes.usbdac == 0 && dv->routes.btsink == 0);
    op = 0;
    CHECK(mf_cmd_dsp_set_routes(mf, 1, -1, 1, &op) == MF_OK);
    CHECK(wait_op(mf, op, 1000) == MF_OP_APPLIED);
    for (int i = 0; i < 10; i++) (void)mf_tick(mf);
    dv = mf_dsp_view(mf);
    CHECK(dv && dv->routes.mix == 1 && dv->routes.usbdac == 0 && dv->routes.btsink == 1);
    op = 0;
    CHECK(mf_cmd_dsp_set_routes(mf, 0, 1, 0, &op) == MF_OK);
    CHECK(wait_op(mf, op, 1000) == MF_OP_APPLIED);
    for (int i = 0; i < 10; i++) (void)mf_tick(mf);
    dv = mf_dsp_view(mf);
    CHECK(dv && dv->routes.mix == 0 && dv->routes.usbdac == 1 && dv->routes.btsink == 0);

    /* 9. Direct in-page uninstall of an installed add-on via mf_cmd_dsp_addon_remove. */
    /* Reject removing built-in provider (not under addon_dir). */
    op = 0;
    CHECK(mf_cmd_dsp_addon_remove(mf, "reverb", &op) == MF_OK);
    CHECK(wait_op(mf, op, 1000) == MF_OP_REJECTED);

    /* Reinstall myaddon, then uninstall directly without a .remove drop-in file. */
    snprintf(tar_cmd, sizeof(tar_cmd), "tar -czf '%s' -C '%s' .", drop_tar, stage);
    CHECK(system(tar_cmd) == 0);
    CHECK(dsp_addon_tick(0, 1, &woke, rel_id, sizeof(rel_id)) == 1);
    op = 0;
    CHECK(mf_cmd_dsp_addon_decide(mf, "myaddon", "install", true, &op) == MF_OK);
    CHECK(wait_op(mf, op, 1000) == MF_OP_APPLIED);
    done = 0;
    for (int t = 0; t < 3000; t += 20) {
        if (dsp_addon_tick(0, 0, &woke, rel_id, sizeof(rel_id))) {
            if (rel_id[0]) dsp_supervisor_reload_providers(rel_id);
            rpc_dsp_emit_changed(srv);
        }
        (void)mf_tick(mf);
        dv = mf_dsp_view(mf);
        if (dv && !dv->addon.busy && !strcmp(dv->addon.result, "installed")) {
            done = 1;
            break;
        }
        sleep_ms(20);
    }
    CHECK(done == 1 && stat(inst_dir, &st) == 0);
    op = 0;
    CHECK(mf_cmd_dsp_addon_remove(mf, "myaddon", &op) == MF_OK);
    CHECK(wait_op(mf, op, 1000) == MF_OP_APPLIED);
    removed = 0;
    for (int t = 0; t < 3000; t += 20) {
        if (dsp_addon_tick(0, 0, &woke, rel_id, sizeof(rel_id))) {
            if (rel_id[0]) dsp_supervisor_reload_providers(rel_id);
            rpc_dsp_emit_changed(srv);
        }
        (void)mf_tick(mf);
        dv = mf_dsp_view(mf);
        if (dv && !dv->addon.busy && !strcmp(dv->addon.result, "removed")) {
            removed = 1;
            break;
        }
        sleep_ms(20);
    }
    CHECK(removed == 1 && lstat(inst_dir, &st) != 0);
    CHECK(dv && dv->provider_count == 1 && !strcmp(dv->providers[0].id, "reverb"));

    mf_close(mf);
    musicos_inproc_bridge_close(bridge);
    dsp_supervisor_shutdown();
    library_shutdown();

    if (g_fails == 0) {
        printf("dsp_sdk_test: PASS\n");
        return 0;
    }
    fprintf(stderr, "dsp_sdk_test: FAILED (%d)\n", g_fails);
    return 1;
}
