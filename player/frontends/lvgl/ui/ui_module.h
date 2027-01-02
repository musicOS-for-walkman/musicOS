/* ui/ui_module.h - declarations shared by the ui.c / ui_playback.c /
 * ui_volume_bt.c / ui_gpu_bridge.c translation units.
 *
 * ui.c was 2,700 lines because every playback, volume/AVRCP and GPU-bridge
 * helper lived in it (ADR-0092 D4-2).  The four files now split along those
 * seams, and this header is the (ui-module-private) way they call each other.
 * It is NOT part of the player's public surface: app/ must keep using ui/ui.h
 * and ui/ui_internal.h.
 */
#ifndef PLAYER_UI_UI_MODULE_H
#define PLAYER_UI_UI_MODULE_H

#include "frontends/lvgl/ui/ui.h"

/* Which A2DP role the Bluetooth prompt is switching to. */
enum { BT_TARGET_SOURCE = 0, BT_TARGET_SINK = 1 };

void apply_track(PlayerUI *ui);
/* Hands the screen back to LVGL before a full-screen overlay opens. */
void ui_release_scenes(PlayerUI *ui);
/* ui_sync.c */
int ui_sync_reopen(PlayerUI *ui);
void ui_sync_tick(PlayerUI *ui);
void ui_core_bind(PlayerUI *ui);
int volume_get_cb(void *ctx);
void volume_set_cb(void *ctx, int value);
void volume_adjust_cb(void *ctx, int dir);
int volume_fader_get_cb(void *ctx, int source);
void volume_fader_set_cb(void *ctx, int source, int gain_q20);
int volume_mix_active_cb(void *ctx);
int volume_trim_cb(void *ctx);
int volume_loudness_on_cb(void *ctx);
void volume_toggle_loudness_cb(void *ctx);
int volume_level_cb(void *ctx);
int volume_ext_trim_cb(void *ctx);
int volume_clip_cb(void *ctx);
const char *volume_ext_name_cb(void *ctx);
void statusbar_volume_cb(void *ctx);
void bt_prompt_close(PlayerUI *ui);
void bt_open_target(PlayerUI *ui, int target);
void bt_prompt_confirm_cb(lv_event_t *e);
void bt_prompt_cancel_cb(lv_event_t *e);
void bt_prompt_show(PlayerUI *ui);
void bt_open_flow(PlayerUI *ui, int target);
void load_album_cover(PlayerUI *ui);
void library_sync_order(PlayerUI *ui);
int ui_order_pos(PlayerUI *ui, int song);
const char *ui_queue_next_path(PlayerUI *ui);
void ui_queue_next(PlayerUI *ui);
void ui_select_index(PlayerUI *ui, int idx, int autoplay);
int external_output_blocks_playback(PlayerUI *ui);
void ui_play_index(PlayerUI *ui, int idx);
void ui_play_row(PlayerUI *ui, int row);
void ui_playlist_order_reset(PlayerUI *ui);
void playlist_order_shuffle_at(PlayerUI *ui, int current, int current_pos);
void playlist_order_shuffle(PlayerUI *ui, int current_pos);
void playlist_order_unshuffle(PlayerUI *ui);
int ui_queue_restore(PlayerUI *ui, const int *base, int base_count, int custom, const char *label, const UiQueueOrigin *origin, uint32_t seed, int swap, int anchor, int current);
int ui_queue_set(PlayerUI *ui, const int *indices, int count, int start, const char *label, const UiQueueOrigin *origin);
int ui_queue_set_shuffled(PlayerUI *ui, const int *indices, int count, const char *label, const UiQueueOrigin *origin);
void library_poll(PlayerUI *ui);
void audio_tick_cb(lv_timer_t *t);
unsigned home_cover_version_cb(void *ctx);
lv_draw_buf_t *home_cover_snapshot_cb(void *ctx, int size);
int home_moving_cb(void *ctx);
int home_playing_cb(void *ctx);
int home_status_scanning_cb(void *ctx);
int home_gpu_wanted(PlayerUI *ui, double now_ms);
int home_gpu_start(PlayerUI *ui);
int player_ui_gpu_idle(const PlayerUI *ui);
int player_ui_gpu_active(const PlayerUI *ui);
int settings_gpu_start(PlayerUI *ui);
void settings_gpu_stop(PlayerUI *ui);
int player_ui_gpu_frame(PlayerUI *ui, double now_ms);
void player_ui_gpu_poll(PlayerUI *ui, double now_ms);
void player_ui_set_home_gpu(PlayerUI *ui, int on);
void player_ui_set_browser_gpu(PlayerUI *ui, int on);
void player_ui_set_settings_gpu(PlayerUI *ui, int on);
void player_ui_set_display_config(PlayerUI *ui, const DisplayConfig *cfg);
void player_ui_gpu_pause(PlayerUI *ui, double ms);
void player_ui_apply_display_config(PlayerUI *ui);
void player_ui_visualizer_gpu_allowed(PlayerUI *ui, int on);
void player_ui_play_audio(PlayerUI *ui, const char *path);
void player_ui_set_bt_indicator(PlayerUI *ui, int on, int active);
void player_ui_set_wifi_indicator(PlayerUI *ui, int on, int connected, int rssi);
void player_ui_set_airplay_indicator(PlayerUI *ui, int active);
void player_ui_set_bt_output(PlayerUI *ui, const char *address, int sample_rate);
void player_ui_sink_volume_push(PlayerUI *ui);
void player_ui_sync_sink_volume(PlayerUI *ui, int level);
void player_ui_sync_bt_volume(PlayerUI *ui, int level);
void player_ui_toggle_play(PlayerUI *ui);
void player_ui_set_headphone(PlayerUI *ui, int state);
void player_ui_next(PlayerUI *ui, int delta);

/* Still in ui.c, shared with the modules. */
void update_mode_ui(PlayerUI *ui);

/* The home scene's modal block deadline (ui_gpu_bridge.c owns it). */
extern double g_home_block_until;

/* Moved helpers that ui.c still calls. */
void ui_volume_refresh(PlayerUI *ui);
void home_gpu_stop(PlayerUI *ui);
void library_sync_order(PlayerUI *ui);

/* ui_visualizer.c */
void ui_visualizer_create(PlayerUI *ui);
/* In order, shuffle, repeat one, stop after this song. */
void ui_cycle_mode(PlayerUI *ui);

#endif /* PLAYER_UI_UI_MODULE_H */
