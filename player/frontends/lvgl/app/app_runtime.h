/* app_runtime.h - frontend runtime projections for the page layer.
 *
 * The pages used to call backend names (storage_*, audio_*, dirconfig_*, ...)
 * that the transitional compat_shim proxied to the daemon.  These ui_*
 * functions are ordinary frontend code: reads come from the committed MfView,
 * intents go through mf_cmd_*.  ADR-0100 Phase 3 review (P0-2).
 */
#ifndef PLAYER_APP_RUNTIME_H
#define PLAYER_APP_RUNTIME_H

#include <stddef.h>

#include "musicos_frontend/mf_client.h"

#define UI_DIRCONFIG_PATH_MAX 512

/* Mirrors of audio/loudness.h enums so app files need no backend include. */
#define UI_LOUDNESS_ROUTE_PLAYBACK 0
#define UI_LOUDNESS_ROUTE_USBDAC 1
#define UI_LOUDNESS_ROUTE_SINK 2
#define UI_LOUDNESS_TARGET_OFF (-1)

void ui_runtime_bind(MfClient *client);
const struct MfView *ui_runtime_view(void);

/* storage */
int ui_storage_sd_mounted(void);
int ui_storage_sd_present(void);
int ui_storage_auto_mount_get(void);
int ui_storage_auto_mount_set(int enabled);
int ui_storage_auto_mount_apply(void);
int ui_storage_adbd_running(void);
int ui_storage_usb_present(void);
int ui_storage_ums_active(void);
int ui_storage_ums_supported(void);
int ui_storage_ums_start(char *err, size_t errn);
int ui_storage_ums_stop(char *err, size_t errn);
void ui_storage_ums_recover(void);
void ui_storage_ums_tick(void);
int ui_storage_sd_mount(void);
int ui_storage_sd_unmount(void);
void ui_storage_usage(int sd, unsigned long long *used,
                      unsigned long long *total);

/* volume memory / calibration */
int ui_volume_state_load(void);
int ui_volume_state_step(void);
int ui_volume_state_set_step(int step);
void ui_volume_state_note(int volume);
void ui_volume_state_tick(void);
void ui_volume_state_flush(void);
int ui_volume_cal_build(const double *deltas, int count, int base_step,
                        int seg_step, void *out);
int ui_volume_cal_load(int route, void *out);
int ui_volume_cal_save(int route, const void *curve);
const char *ui_volume_cal_route_key(int route);
const char *ui_volume_cal_route_name(int route);
int ui_volume_cal_saved_count(void);

/* BT prefs / session */
int ui_bt_prefs_auto_off(void);
int ui_bt_prefs_set_auto_off(int on);
void ui_session_save(void *core);
void ui_session_tick(void *core);
int ui_session_restore_pending(void);
int ui_session_restore_poll(void *core);

/* playback / route / loudness */
int ui_audio_playing(void);
int ui_audio_mix_active(void);
int ui_audio_mix_fader(int source);
void ui_audio_mix_fader_set(int source, int gain_q20);
int ui_audio_external_output_active(void);
int ui_audio_external_output_is_bt(void);
int ui_audio_external_output_volume(void);
int ui_audio_external_output_hw_volume(void);
int ui_audio_external_output_begin(int volume);
void ui_audio_external_output_end(void);
int ui_audio_external_trim_q20(int route);
int ui_audio_source_bit_depth(void);
int ui_audio_output_bit_depth(void);
void ui_audio_tap_invalidate(void);
void ui_audio_stop(void);
int ui_audio_pause(void);
int ui_audio_resume(void);
int ui_audio_seek(double seconds);
int ui_audio_active(void);
int ui_audio_set_loudness_enabled(int on);
int ui_audio_loudness_enabled(void);
int ui_audio_loudness_target(int route);
double ui_audio_set_eq_trim_db(double db);
int ui_audio_set_track_trim_db(double db);
int ui_audio_track_trim_db_x100(void);
int ui_audio_track_trim_in_dac(void);
int ui_audio_cal_set_step(int step);
int ui_audio_cal_set_trim_db(double db);
void ui_audio_cal_stop(void);
int ui_audio_cal_hw_available(void);
int ui_audio_cal_start(void);
int ui_audio_cal_ready(void);
int ui_audio_mix_enter(const void *spec);
int ui_audio_mix_exit(void);
void ui_audio_sink_mode_set(int on);
int ui_audio_volume_step(void);
void ui_audio_settings_tick(void);
void ui_audio_settings_flush(void);
int ui_audio_settings_loudness(void);
int ui_audio_settings_loudness_write(int on);
int ui_audio_settings_mix(void);
int ui_audio_settings_mix_write(int enabled);
int ui_audio_settings_mix_bits(void);
int ui_audio_settings_mix_bits_write(int bits);
int ui_audio_settings_mix_rate(void);
int ui_audio_settings_mix_rate_write(int rate);
const char *ui_audio_pcm_device(void);

/* loudness analysis / meters */
void ui_loudness_shutdown(void);
int ui_loudness_request(const char *path);
int ui_loudness_lookup(const char *path, double *lufs);
int ui_mix_is_open(void);
int ui_mix_level_out(void);
int ui_mix_clip_take(void);

/* library directory ignore flags */
int ui_dirconfig_own_ignore(const char *dir);
int ui_dirconfig_effective(const char *dir);
int ui_dirconfig_set_ignore(const char *dir, int on);
int ui_dirconfig_list_ignored(char (*paths)[UI_DIRCONFIG_PATH_MAX], int max);
int ui_dirconfig_count_ignored(void);
int ui_media_is_audio_path(const char *name);
void ui_app_request_restart(void);
int ui_app_restart_requested(void);

#endif /* PLAYER_APP_RUNTIME_H */
