/* mf_commands.h - explicit user intent (ADR-0100 D4).
 *
 * Every call is asynchronous and non-blocking: it serialises the request,
 * appends it to the bounded 64-slot send queue and returns immediately.  The
 * queue is flushed by mf_tick(); a full queue returns MF_ERR_BUSY without
 * sending anything (ADR-0100 D2.3).
 *
 * Mutating commands automatically attach the current MfCommitPoint (without
 * local_seq) and a fresh op_id; their terminal state is reported through
 * MF_EV_OP_RESULT and mf_op_state().  Media commands that name a track take
 * the MfTrackRef the UI rendered: if the local commit point has moved since
 * that render, the SDK fast-fails with MF_ERR_STALE and sends nothing
 * (spec I01/I02).  Commands submitted while sync_state != MF_SYNC_ONLINE also
 * fast-fail with MF_ERR_STALE so a frozen UI cannot write into a torn view.
 *
 * ACKs are the documented exception: the SDK never fabricates them.  Call
 * mf_ack_screen()/mf_ack_suspend_resume() only after the physical presenter
 * work has actually completed (ADR-0100 non-goal 5 / spec E05/E06).
 *
 * Frozen: ADR-0100 Phase 2b (2026-12-13).  Phase 2a/2b exercised this
 * header from a headless CLI and a non-LVGL reference frontend; no
 * signature change was needed.  Changing it now requires a new ADR.
 *
 * Phase 3 addendum (2026-12-14): mf_cmd_bt_forget()/mf_cmd_btsink_forget()
 * are additive only; recorded in ADR-0100 Phase 3d.
 */
#ifndef MUSICOS_FRONTEND_MF_COMMANDS_H
#define MUSICOS_FRONTEND_MF_COMMANDS_H

#include <stdbool.h>
#include <stdint.h>

#include "musicos_frontend/mf_types.h"
#include "musicos_frontend/mf_view.h"


/* Playback transport.  *op_out (optional) receives the operation id used for
 * mf_op_state()/MF_EV_OP_RESULT. */
MfError mf_cmd_play(MfClient *mf, MfOpId *op_out);
MfError mf_cmd_pause(MfClient *mf, MfOpId *op_out);
MfError mf_cmd_toggle(MfClient *mf, MfOpId *op_out);
MfError mf_cmd_stop(MfClient *mf, MfOpId *op_out);
MfError mf_cmd_next(MfClient *mf, MfOpId *op_out);
MfError mf_cmd_prev(MfClient *mf, MfOpId *op_out);
MfError mf_cmd_seek_ms(MfClient *mf, int64_t position_ms, MfOpId *op_out);
/* mode: "seq" | "shuffle" | "one" | "pause" (wire names). */
MfError mf_cmd_set_mode(MfClient *mf, const char *mode, MfOpId *op_out);
MfError mf_cmd_set_shuffle(MfClient *mf, bool on, MfOpId *op_out);
MfError mf_cmd_set_repeat(MfClient *mf, bool on, MfOpId *op_out);

/* Play the exact rendered row.  Requires a ref whose commit point is still
 * current; the wire request is queue.play_index (track_uid + path + row).
 * A library-row ref has no queue row: replace the queue first (or use
 * mf_cmd_queue_set()), then play the queue ref the SDK hands out. */
MfError mf_cmd_play_track(MfClient *mf, const MfTrackRef *ref, MfOpId *op_out);

/* One item of a whole-queue replacement.  It carries the library index and
 * rendered UID together because the daemon validates the pair.  Prefer
 * mf_lib_make_queue_item() over filling `library_index` by hand.  The strings
 * are borrowed from the replica: send the queue before the next mf_tick(). */
typedef struct MfQueueItem {
    int32_t library_index;
    const char *track_uid;
    const char *path;
} MfQueueItem;

/* Fill `out` from replica row `index`; false when the row is not materialised. */
bool mf_lib_make_queue_item(const MfClient *mf, int index, MfQueueItem *out);

MfError mf_cmd_queue_set(MfClient *mf, const MfCommitPoint *commit,
                         const MfQueueItem *items, int count, int start,
                         const char *label, MfOpId *op_out);
MfError mf_cmd_queue_set_shuffled(MfClient *mf, const MfCommitPoint *commit,
                                  const MfQueueItem *items, int count,
                                  const char *label, MfOpId *op_out);
MfError mf_cmd_queue_set_origin(MfClient *mf, const MfCommitPoint *commit,
                                const MfQueueItem *items, int count, int start,
                                const char *label, const MfQueueOrigin *origin,
                                MfOpId *op_out);
MfError mf_cmd_queue_set_shuffled_origin(
    MfClient *mf, const MfCommitPoint *commit, const MfQueueItem *items,
    int count, const char *label, const MfQueueOrigin *origin,
    MfOpId *op_out);

/* Volume (0..120 hardware axis). */
MfError mf_cmd_set_volume(MfClient *mf, int value, MfOpId *op_out);
MfError mf_cmd_step_volume(MfClient *mf, int dir, MfOpId *op_out);
MfError mf_cmd_set_loudness(MfClient *mf, bool on, MfOpId *op_out);

/* Library administration. */
MfError mf_cmd_library_scan(MfClient *mf, MfOpId *op_out);
MfError mf_cmd_library_rebuild(MfClient *mf, MfOpId *op_out);
MfError mf_cmd_set_dir_ignored(MfClient *mf, const char *path, bool ignored,
                               MfOpId *op_out);
MfError mf_cmd_playlist_refresh(MfClient *mf, const char *path,
                                MfOpId *op_out);
MfError mf_cmd_loudness_request(MfClient *mf, const char *path,
                                MfOpId *op_out);

/* Power / screen handshake.  mf_power_set_screen() is the daemon-side request
 * (power.set_screen); the ACK functions below are the frontend-side reply. */
MfError mf_power_set_screen(MfClient *mf, bool on, int wait_ms, MfOpId *op_out);
/* Whole power.conf write (power.set_config). */
MfError mf_cmd_power_set_config(MfClient *mf, const MfPowerConfig *config,
                                MfOpId *op_out);
MfError mf_power_poke(MfClient *mf, MfOpId *op_out);
MfError mf_power_dialog_closed(MfClient *mf, MfOpId *op_out);
MfError mf_system_shutdown(MfClient *mf, bool reboot, MfOpId *op_out);
MfError mf_system_switch_frontend(MfClient *mf, const char *frontend_path,
                                  MfOpId *op_out);
MfError mf_cmd_enter_ums(MfClient *mf, MfOpId *op_out);

/* Storage / USB mass-storage (storage.*). */
MfError mf_cmd_storage_mount(MfClient *mf, MfOpId *op_out);
MfError mf_cmd_storage_unmount(MfClient *mf, MfOpId *op_out);
MfError mf_cmd_storage_set_auto_mount(MfClient *mf, bool on, MfOpId *op_out);
MfError mf_cmd_storage_ums(MfClient *mf, bool on, MfOpId *op_out);

/* On-demand /opt3 partition usage breakdown and selective reset
 * (system.opt_usage / system.opt_reset). */
MfError mf_opt_usage_refresh(MfClient *mf);
MfError mf_cmd_opt_reset(MfClient *mf, uint32_t mask, bool reboot,
                         MfOpId *op_out);

/* Bluetooth A2DP source (bt.*). */
MfError mf_cmd_bt_power(MfClient *mf, bool on, MfOpId *op_out);
/* seconds > 0 starts a scan; seconds <= 0 stops it. */
MfError mf_cmd_bt_scan(MfClient *mf, int seconds, MfOpId *op_out);
MfError mf_cmd_bt_pair(MfClient *mf, const char *address, MfOpId *op_out);
MfError mf_cmd_bt_connect(MfClient *mf, const char *address, MfOpId *op_out);
MfError mf_cmd_bt_disconnect(MfClient *mf, MfOpId *op_out);
MfError mf_cmd_bt_forget(MfClient *mf, const char *address, MfOpId *op_out);
MfError mf_cmd_bt_set_auto_off(MfClient *mf, int seconds, MfOpId *op_out);
MfError mf_cmd_bt_set_codec(MfClient *mf, const char *codec,
                            const char *ldac_quality, MfOpId *op_out);
/* Confirm (apply) or cancel+delete a pending BlueALSA codec addon drop-in.
 * action: "install" | "remove".  confirm=true applies it; confirm=false
 * cancels and deletes the drop-in file. */
MfError mf_cmd_bt_addon_decide(MfClient *mf, const char *action, bool confirm,
                               MfOpId *op_out);

/* CONSYS Wi-Fi & wireless SSH (wifi.*, ADR-0101). */
MfError mf_cmd_wifi_power(MfClient *mf, bool on, MfOpId *op_out);
MfError mf_cmd_wifi_scan(MfClient *mf, MfOpId *op_out);
/* psk may be NULL or empty for Open or already-saved networks. */
MfError mf_cmd_wifi_connect(MfClient *mf, const char *ssid, const char *psk,
                            MfOpId *op_out);
MfError mf_cmd_wifi_disconnect(MfClient *mf, MfOpId *op_out);
MfError mf_cmd_wifi_forget(MfClient *mf, const char *ssid, MfOpId *op_out);
MfError mf_cmd_wifi_set_keep_awake(MfClient *mf, bool on, MfOpId *op_out);
MfError mf_cmd_wifi_set_ssh(MfClient *mf, bool on, MfOpId *op_out);

/* AirPlay 2 Sender (airplay.*, ADR-0102). */
MfError mf_cmd_airplay_enable(MfClient *mf, bool on, MfOpId *op_out);
MfError mf_cmd_airplay_scan(MfClient *mf, MfOpId *op_out);
/* pin may be NULL or empty when the receiver does not require a password. */
MfError mf_cmd_airplay_connect(MfClient *mf, const char *id, const char *pin,
                               MfOpId *op_out);
MfError mf_cmd_airplay_disconnect(MfClient *mf, MfOpId *op_out);

/* Web / MCP HTTP service (web.*, ADR-0103).
 * mode: "off" | "lan" | "tunnel". */
MfError mf_cmd_web_set_mode(MfClient *mf, const char *mode, MfOpId *op_out);
MfError mf_cmd_web_set_high_security(MfClient *mf, bool on, MfOpId *op_out);
MfError mf_cmd_web_pair_start(MfClient *mf, MfOpId *op_out);
MfError mf_cmd_web_pair_stop(MfClient *mf, MfOpId *op_out);
MfError mf_cmd_web_confirm_decide(MfClient *mf, const char *confirm_id,
                                  bool approved, MfOpId *op_out);
MfError mf_cmd_web_revoke_all(MfClient *mf, MfOpId *op_out);
/* Asks a waiting app (MfSyncHost.id) to sync; NULL cancels the request. */
MfError mf_cmd_web_sync_request(MfClient *mf, const char *host_id,
                                MfOpId *op_out);

/* Bluetooth A2DP receiver (btsink.*). */
MfError mf_cmd_btsink_set(MfClient *mf, bool on, MfOpId *op_out);
MfError mf_cmd_btsink_forget(MfClient *mf, const char *address, MfOpId *op_out);

/* USB DAC (usbdac.*). */
MfError mf_cmd_usbdac_set(MfClient *mf, bool on, MfOpId *op_out);
MfError mf_cmd_usbdac_set_buffer(MfClient *mf, int buffer_ms, MfOpId *op_out);

/* Hardware EQ (eq.*).  On releases where the tone helper is disabled the
 * daemon answers NOT_SUPPORTED; the SDK surfaces that as MF_ERR_UNSUPPORTED
 * through the operation result. */
MfError mf_cmd_eq_set_band(MfClient *mf, const MfEqBand *band, MfOpId *op_out);
MfError mf_cmd_eq_set_preamp(MfClient *mf, bool auto_gain, double manual_db,
                             MfOpId *op_out);
MfError mf_cmd_eq_set_curve(MfClient *mf, const MfEqView *curve,
                            MfOpId *op_out);
MfError mf_cmd_eq_apply(MfClient *mf, MfOpId *op_out);
MfError mf_cmd_eq_restore(MfClient *mf, MfOpId *op_out);

/* Route / mixer (route.* and audio.*).  `source`: 0 = local, 1 = external;
 * `gain_q20` is the fixed-point fader gain the daemon expects. */
MfError mf_cmd_route_set_mix(MfClient *mf, int source, int gain_q20,
                             MfOpId *op_out);
MfError mf_cmd_audio_set_mix(MfClient *mf, bool on, MfOpId *op_out);
/* 0 means "leave this field unchanged". */
MfError mf_cmd_audio_set_mix_format(MfClient *mf, int bits, int rate,
                                    MfOpId *op_out);

/* Display/GPU scene switches (display.set). */
MfError mf_cmd_display_set(MfClient *mf, const MfDisplayConfig *config,
                           MfOpId *op_out);

/* Region, timezone, clock format and NTP sync (region.*).
 * For mf_cmd_region_set(), NULL timezone or < 0 flags leave fields unchanged. */
MfError mf_cmd_region_set(MfClient *mf, const char *timezone, int clock_24h,
                          int ntp_auto, MfOpId *op_out);
MfError mf_cmd_region_set_statusbar_clock(MfClient *mf, bool show,
                                          MfOpId *op_out);
MfError mf_cmd_region_set_locale(MfClient *mf, const char *locale,
                                 MfOpId *op_out);
MfError mf_cmd_region_set_time(MfClient *mf, int64_t epoch_s, MfOpId *op_out);
MfError mf_cmd_region_ntp_sync(MfClient *mf, MfOpId *op_out);

/* Data-driven settings (settings.set).  The schema itself is part of the
 * committed view; mf_settings_refresh() re-reads it after an out-of-band
 * change. */
const MfSettingsSchema *mf_settings_schema(const MfClient *mf);
MfError mf_settings_refresh(MfClient *mf);
MfError mf_cmd_settings_set(MfClient *mf, const char *key, int value,
                            MfOpId *op_out);

/* Answer a MF_EV_SCREEN_TRANSITION.  `event` is the borrowed ev->u.screen.name
 * ("power.screen_off" / "power.screen_on"); copy it before leaving the
 * callback if you answer from elsewhere.  Returns MF_ERR_BUSY when the send
 * queue is full; the daemon deadline is typically 500 ms, so retry in the
 * next tick. */
MfError mf_ack_screen(MfClient *mf, const char *event, uint32_t ack_id);
MfError mf_ack_suspend_resume(MfClient *mf, uint32_t ack_id);

#endif /* MUSICOS_FRONTEND_MF_COMMANDS_H */
