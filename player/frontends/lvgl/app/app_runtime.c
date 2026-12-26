/* app_runtime.c - see app_runtime.h (ADR-0100 Phase 3 review P0-2). */
#define _GNU_SOURCE
#include "frontends/lvgl/app/app_runtime.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "musicos_frontend/mf.h"
#include "musicos_frontend/mf_commands.h"
#include "musicos_frontend/mf_library.h"
#include "musicos_frontend/mf_media_io.h"
#include "frontends/lvgl/ui/ui_audio.h"

#define UI_MIX_SRC_COUNT 2
#define UI_GAIN_UNITY_Q20 (1 << 20)

static MfClient *g_client;
static int g_bit_depth = 16;
static int g_volume_step = 5;
static int g_restart_requested;

void ui_runtime_bind(MfClient *client) { g_client = client; }
const MfView *ui_runtime_view(void) { return g_client ? mf_view(g_client) : NULL; }

/* ---- storage ---------------------------------------------------------- */
static const MfStorageView *storage_view(void) {
    const MfView *v = ui_runtime_view();
    return v ? &v->storage : NULL;
}

int ui_storage_sd_mounted(void) {
    const MfStorageView *s = storage_view();
    return s ? s->sd_mounted : 0;
}
int ui_storage_sd_present(void) {
    const MfStorageView *s = storage_view();
    return s ? s->sd_present : 0;
}
int ui_storage_auto_mount_get(void) {
    const MfStorageView *s = storage_view();
    return s ? s->auto_mount : 0;
}
int ui_storage_auto_mount_set(int enabled) {
    if (!g_client) return -1;
    MfOpId op = 0;
    return mf_cmd_storage_set_auto_mount(g_client, enabled != 0, &op) == MF_OK
               ? 0 : -1;
}
int ui_storage_auto_mount_apply(void) { return 0; }
int ui_storage_adbd_running(void) {
    const MfStorageView *s = storage_view();
    return s ? s->adbd_running : 0;
}
int ui_storage_usb_present(void) {
    const MfStorageView *s = storage_view();
    return s ? s->usb_present : 0;
}
int ui_storage_ums_active(void) {
    const MfStorageView *s = storage_view();
    return s ? s->ums_active : 0;
}
int ui_storage_ums_supported(void) {
    const MfStorageView *s = storage_view();
    return s ? s->ums_supported : 0;
}
static int storage_ums_set(int on, char *err, size_t errn) {
    if (err && errn) err[0] = 0;
    if (!g_client) return -1;
    MfOpId op = 0;
    return mf_cmd_storage_ums(g_client, on != 0, &op) == MF_OK ? 0 : -1;
}
int ui_storage_ums_start(char *err, size_t errn) {
    return storage_ums_set(1, err, errn);
}
int ui_storage_ums_stop(char *err, size_t errn) {
    return storage_ums_set(0, err, errn);
}
void ui_storage_ums_recover(void) {}
void ui_storage_ums_tick(void) {}
int ui_storage_sd_mount(void) {
    if (!g_client) return -1;
    MfOpId op = 0;
    return mf_cmd_storage_mount(g_client, &op) == MF_OK ? 1 : -1;
}
int ui_storage_sd_unmount(void) {
    if (!g_client) return -1;
    MfOpId op = 0;
    return mf_cmd_storage_unmount(g_client, &op) == MF_OK ? 0 : -1;
}
void ui_storage_usage(int sd, unsigned long long *used,
                      unsigned long long *total) {
    const MfStorageView *s = storage_view();
    if (used)
        *used = s ? (unsigned long long)(sd ? s->used_bytes
                                            : s->internal_used_bytes)
                  : 0;
    if (total)
        *total = s ? (unsigned long long)(sd ? s->total_bytes
                                             : s->internal_total_bytes)
                   : 0;
}

/* ---- volume memory / calibration -------------------------------------- */
int ui_volume_state_load(void) { return g_volume_step; }
int ui_volume_state_step(void) { return g_volume_step; }
int ui_volume_state_set_step(int step) {
    if (step <= 0) return -1;
    g_volume_step = step;
    return 0;
}
void ui_volume_state_note(int volume) { (void)volume; }
void ui_volume_state_tick(void) {}
void ui_volume_state_flush(void) {}

int ui_volume_cal_build(const double *deltas, int count, int base_step,
                        int seg_step, void *out) {
    (void)deltas; (void)count; (void)base_step; (void)seg_step; (void)out;
    return -1;
}
int ui_volume_cal_load(int route, void *out) {
    (void)route; (void)out; return -1;
}
int ui_volume_cal_save(int route, const void *curve) {
    (void)route; (void)curve; return -1;
}
const char *ui_volume_cal_route_key(int route) { (void)route; return ""; }
const char *ui_volume_cal_route_name(int route) { (void)route; return ""; }
int ui_volume_cal_saved_count(void) { return 0; }

int ui_bt_prefs_auto_off(void) {
    const MfView *v = ui_runtime_view();
    return v ? v->bt.auto_off_s : 0;
}
int ui_bt_prefs_set_auto_off(int seconds) {
    if (!g_client) return -1;
    MfOpId op = 0;
    return mf_cmd_bt_set_auto_off(g_client, seconds, &op) == MF_OK ? 0 : -1;
}

void ui_session_save(void *core) { (void)core; }
void ui_session_tick(void *core) { (void)core; }
int ui_session_restore_pending(void) { return 0; }
int ui_session_restore_poll(void *core) { (void)core; return 0; }

/* ---- playback / route / loudness -------------------------------------- */
int ui_audio_playing(void) {
    const MfView *v = ui_runtime_view();
    return v ? v->playback.playing : 0;
}
int ui_audio_mix_active(void) {
    const MfView *v = ui_runtime_view();
    return v ? v->volume.mix_active : 0;
}
int ui_audio_mix_fader(int source) {
    const MfView *v = ui_runtime_view();
    if (!v || source < 0 || source >= UI_MIX_SRC_COUNT)
        return UI_GAIN_UNITY_Q20;
    return source == 0 ? v->route.mix_local : v->route.mix_external;
}
void ui_audio_mix_fader_set(int source, int gain_q20) {
    if (!g_client || source < 0 || source >= UI_MIX_SRC_COUNT) return;
    MfOpId op = 0;
    (void)mf_cmd_route_set_mix(g_client, source, gain_q20, &op);
}
int ui_audio_external_output_active(void) {
    const MfView *v = ui_runtime_view();
    return v ? v->route.external : 0;
}
int ui_audio_external_output_is_bt(void) { return 0; }
int ui_audio_external_output_volume(void) { return 0; }
int ui_audio_external_output_hw_volume(void) { return 0; }
int ui_audio_external_output_begin(int volume) { (void)volume; return -1; }
void ui_audio_external_output_end(void) {}
int ui_audio_external_trim_q20(int route) { (void)route; return 0; }
int ui_audio_source_bit_depth(void) { return 16; }
int ui_audio_output_bit_depth(void) { return g_bit_depth; }
void ui_audio_tap_invalidate(void) {}

void ui_audio_stop(void) {}
int ui_audio_pause(void) {
    if (!g_client) return -1;
    MfOpId op = 0;
    return mf_cmd_pause(g_client, &op) == MF_OK ? 0 : -1;
}
int ui_audio_resume(void) {
    if (!g_client) return -1;
    MfOpId op = 0;
    return mf_cmd_play(g_client, &op) == MF_OK ? 0 : -1;
}
int ui_audio_seek(double seconds) {
    if (!g_client) return -1;
    MfOpId op = 0;
    return mf_cmd_seek_ms(g_client, (int64_t)(seconds * 1000), &op) == MF_OK
               ? 0 : -1;
}
int ui_audio_active(void) { return ui_audio_playing(); }

int ui_audio_set_loudness_enabled(int on) {
    if (!g_client) return -1;
    MfOpId op = 0;
    return mf_cmd_set_loudness(g_client, on != 0, &op) == MF_OK ? 0 : -1;
}
int ui_audio_loudness_enabled(void) {
    const MfView *v = ui_runtime_view();
    return v ? v->volume.loudness : 0;
}
int ui_audio_loudness_target(int route) { (void)route; return -6; }
double ui_audio_set_eq_trim_db(double db) { (void)db; return 0.0; }
int ui_audio_set_track_trim_db(double db) { (void)db; return 0; }
int ui_audio_track_trim_db_x100(void) { return 0; }
int ui_audio_track_trim_in_dac(void) { return 0; }

int ui_audio_cal_set_step(int step) { (void)step; return -1; }
int ui_audio_cal_set_trim_db(double db) { (void)db; return -1; }
void ui_audio_cal_stop(void) {}
int ui_audio_cal_hw_available(void) { return 0; }
int ui_audio_cal_start(void) { return -1; }
int ui_audio_cal_ready(void) { return 0; }
int ui_audio_mix_enter(const void *spec) { (void)spec; return -1; }
int ui_audio_mix_exit(void) { return -1; }
void ui_audio_sink_mode_set(int on) { (void)on; }
int ui_audio_volume_step(void) { return 5; }
void ui_audio_settings_tick(void) {}
void ui_audio_settings_flush(void) {}
int ui_audio_settings_loudness(void) { return ui_audio_loudness_enabled(); }
int ui_audio_settings_loudness_write(int on) {
    return ui_audio_set_loudness_enabled(on) == 0 ? 1 : 0;
}
int ui_audio_settings_mix(void) { return ui_audio_mix_active(); }
int ui_audio_settings_mix_write(int enabled) {
    if (!g_client) return -1;
    MfOpId op = 0;
    return mf_cmd_audio_set_mix(g_client, enabled != 0, &op) == MF_OK ? 0 : -1;
}
int ui_audio_settings_mix_bits(void) {
    const MfView *v = g_client ? mf_view(g_client) : NULL;
    return (v && v->route.present && v->route.mix_bits > 0) ? v->route.mix_bits
                                                            : 24;
}
int ui_audio_settings_mix_bits_write(int bits) {
    if (!g_client) return -1;
    MfOpId op = 0;
    return mf_cmd_audio_set_mix_format(g_client, bits, 0, &op) == MF_OK ? 0 : -1;
}
int ui_audio_settings_mix_rate(void) {
    const MfView *v = g_client ? mf_view(g_client) : NULL;
    return (v && v->route.present && v->route.mix_rate > 0) ? v->route.mix_rate
                                                            : 48000;
}
int ui_audio_settings_mix_rate_write(int rate) {
    if (!g_client) return -1;
    MfOpId op = 0;
    return mf_cmd_audio_set_mix_format(g_client, 0, rate, &op) == MF_OK ? 0 : -1;
}
const char *ui_audio_pcm_device(void) {
    const MfView *v = g_client ? mf_view(g_client) : NULL;
    return (v && v->route.present) ? v->route.pcm : "";
}

/* ---- loudness analysis / meters --------------------------------------- */
void ui_loudness_shutdown(void) {}
int ui_loudness_request(const char *path) {
    if (!path || !*path || !g_client) return -1;
    MfOpId op = 0;
    return mf_cmd_loudness_request(g_client, path, &op) == MF_OK ? 1 : -1;
}
int ui_loudness_lookup(const char *path, double *lufs) {
    if (lufs) *lufs = 0.0;
    if (!path || !*path || !g_client) return -1;
    return mf_loudness_lookup(g_client, path, lufs);
}
int ui_mix_is_open(void) { return ui_audio_mix_active(); }
int ui_mix_level_out(void) { return 0; }
int ui_mix_clip_take(void) { return ui_audio_clip_take(); }

/* ---- library directory ignore flags ----------------------------------- */
int ui_dirconfig_own_ignore(const char *dir) {
    if (!g_client || !dir || !dir[0]) return 0;
    int n = mf_lib_ignored_dir_count(g_client);
    for (int i = 0; i < n; i++) {
        char buf[UI_DIRCONFIG_PATH_MAX] = "";
        if (mf_lib_ignored_dir_at(g_client, i, buf, sizeof(buf)) &&
            !strcmp(buf, dir))
            return 1;
    }
    return 0;
}
int ui_dirconfig_effective(const char *dir) {
    return g_client ? (mf_lib_dir_ignored(g_client, dir) ? 1 : 0) : 0;
}
int ui_dirconfig_set_ignore(const char *dir, int on) {
    if (!g_client || !dir || !dir[0]) return -1;
    MfOpId op = 0;
    return mf_cmd_set_dir_ignored(g_client, dir, on != 0, &op) == MF_OK ? 0 : -1;
}
int ui_dirconfig_list_ignored(char (*paths)[UI_DIRCONFIG_PATH_MAX], int max) {
    if (!g_client || !paths) return 0;
    int n = mf_lib_ignored_dir_count(g_client);
    int out = 0;
    for (int i = 0; i < n && out < max; i++)
        if (mf_lib_ignored_dir_at(g_client, i, paths[out],
                                  UI_DIRCONFIG_PATH_MAX))
            out++;
    return n;
}
int ui_dirconfig_count_ignored(void) {
    return g_client ? mf_lib_ignored_dir_count(g_client) : 0;
}

void ui_app_request_restart(void) { g_restart_requested = 1; }
int ui_app_restart_requested(void) { return g_restart_requested; }

int ui_media_is_audio_path(const char *name) {
    if (!name) return 0;
    const char *dot = strrchr(name, '.');
    if (!dot) return 0;
    static const char *const exts[] = { ".flac", ".mp3", ".m4a", ".wav",
                                        ".ogg", ".opus", ".aac", ".dsf",
                                        ".aiff", ".ape", ".wv", NULL };
    for (int i = 0; exts[i]; i++)
        if (!strcasecmp(dot, exts[i])) return 1;
    return 0;
}
