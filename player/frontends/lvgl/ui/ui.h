#ifndef PLAYER_UI_H
#define PLAYER_UI_H

#include <stdint.h>

#include "lvgl/lvgl.h"
#include "frontends/lvgl/page/home_tiles.h"
#include "frontends/lvgl/ui/ui_fonts.h"
#include "frontends/lvgl/ui/ui_library.h"
#include "frontends/lvgl/ui/ui_queue_origin.h"
#include "shared/power.h"
#include "shared/display_config.h"
#include "musicos_frontend/mf_types.h"
#include "musicos_frontend/mf_view.h"


struct SettingsUI;
struct BrowserUI;
struct UsbDacUI;
struct VolumePop;
struct PlaylistView;
struct QuickMenu;
struct MiniPlayer;
struct Toast;
struct Pull;
struct StatusBar;
struct CoverArt;
struct NowPlaying;
struct PowerUI;
struct WebConfirmUI;
struct TrackInfoSheet;
struct LockScreen;
struct Visualizer;
struct EqUI;

typedef struct {
    lv_obj_t *root;


    /* Library poll bookkeeping (ADR-0100 Phase 3e: no UI-side core). */
    int lib_last_count;
    int lib_was_scanning;

    /* View-diff bookkeeping for player_ui_sync_view() (ADR-0100 Phase 3e). */
    int view_primed;
    int view_song;
    int view_have_track;
    int view_lib_gen;
    char view_path[MF_MAX_PATH];
    int view_vol_aux;
    int view_playing;
    int view_mode;
    int view_pos_s;
    int view_volume;
    uint64_t view_epoch;

    /* SDK frontend (ADR-0100 Phase 3a/3e): non-NULL in every frontend build,
     * including the in-process/wasm bridge.  Migrated files read ui_view(ui)
     * and write through mf_cmd_*, never `core`. */
    MfClient *mf;

    /* Local drag preview (-1 = none): the SDK's committed view must not be
     * mutated while the user scrubs the progress bar. */
    int seek_preview_s;

    /* content / layers */
    lv_obj_t *content;
    lv_obj_t *player_layer;


    UiFonts fonts;

    /* >0 while a non-player page (playlist, library, settings, ...) is open.
     * The global status bar shows the current track title in that state. */
    int page_depth;

    /* Metadata rows, marquee titles and transport controls (page_nowplaying.c). */
    struct NowPlaying *nowplaying;

    /* Album-art tile (page_cover.c).  The press snapshot lets the long-press
     * handler reject a gesture that crossed a breakpoint while held. */
    struct CoverArt *cover;
    double cover_press_pull;
    int cover_press_bp;

    /* Global status bar (page_statusbar.c): transport line, volume readout,
     * clock, battery and the scan indicator. */
    struct StatusBar *statusbar;

    /* Pull gesture between compact/expanded/mini (page_pull.c). */
    struct Pull *pull;

    /* Transient message at the bottom (page_toast.c). */
    struct Toast *toast;

    /* Mini player row (page_mini.c). */
    struct MiniPlayer *mini;

    /* Pull-up main menu (page_quick.c). */
    struct QuickMenu *quick;
    HomeTiles home_tiles;        /* saved tile order and visibility */
    int tracks_by_title;         /* saved order of All Tracks */

    /* Full-screen queue list (page_playlist.c).  The queue itself
     * (order[]/order_pos/order_custom) lives in core/ (PlayerCore.queue). */
    struct PlaylistView *playlist;

    /* Song-information bottom sheet (page_trackinfo.c).  Long-press on the
     * album art opens it; it does not enter the page stack. */
    struct TrackInfoSheet *trackinfo;

    /* Full-screen volume & mix popup (page/volume.c). It owns its widgets;
     * the master value stays here because the status bar and media keys share it. */
    struct VolumePop *volume_pop;

    /* Minimalist wake lock screen overlay (page/lockscreen.c). */
    struct LockScreen *lockscreen;
    int lockscreen_enabled;

    /* Progress of a wireless sync (ui_sync.c, page/sync_screen.c). */
    struct {
        struct SyncScreen *screen;  /* NULL until the first sync */
        int stage;                  /* UiSyncStage */
        int hidden;                 /* closed by the user for this sync */
        int part;                   /* permille of the running copy; -1 = not known */
        int ended;                  /* end the user has not closed yet, or 0 */
        int end_part;
        MfSyncProgress end;         /* its numbers; the player may forget them */
        int scan_wait_s;            /* seconds since the copy ended */
        int scan_seen;
    } sync;
    int battery_pct_visible;

    /* Lazy full-screen settings overlay (settings/).  It owns its own page
     * stack; ui.c only tracks page_depth and open/close. */
    struct SettingsUI *settings;

    /* Lazy m3u/library/file browser (browser/). */
    struct BrowserUI *browser;
    DisplayConfig display_cfg;  /* persisted GPU scene switches */
    int settings_gpu;            /* experimental GPU row snapshots */
    int home_gpu;                /* GPU home scene (default on, device only) */
    /* Set by the playlist's jump button; the close hook opens the origin page. */
    int jump_to_origin;

    /* Lazy USB DAC mode page (usbdac/). */
    struct UsbDacUI *usbdac;

    /* Lazy power shutdown dialog (power_ui.c).  power.c decides when to open
     * it; ui.c only forwards the two button callbacks to main. */
    struct PowerUI *power_dialog;
    /* Global Web/MCP device confirmation modal (web_confirm_ui.c, ADR-0103). */
    struct WebConfirmUI *web_confirm;
    /* Global codec add-on drop-in confirmation modal (bt_addon_ui.c, RFC-0003). */
    struct BtAddonUI *bt_addon;
    /* Global DSP add-on drop-in confirmation modal (dsp_addon_ui.c, RFC-0004). */
    struct DspAddonUI *dsp_addon;
    /* Battery gauge for the status bar (split: power.battery RPC). */
    int (*battery_read)(void *ctx, int *pct, int *charging, int *mv);
    void *battery_ctx;
    /* Persist a display-config change (split: display.set RPC).  NULL falls
     * back to writing display.conf directly. */
    int (*display_save)(void *ctx, const DisplayConfig *cfg);
    void *display_ctx;
    void (*power_on_shutdown)(void *ctx, int reboot);
    void (*power_on_cancel)(void *ctx);
    void *power_ctx;

    /* Power config I/O owned by main (power.conf path + save policy). */
    void (*power_get_config)(void *ctx, PowerConfig *out);
    int (*power_set_config)(void *ctx, const PowerConfig *cfg);
    void *power_config_ctx;

    /* Bluetooth enable prompt & Sync Wi-Fi-required prompt. */
    lv_obj_t *bt_prompt;
    /* Startup NVP vs /etc/musicos-release mismatch warning (device_warn_ui.c). */
    lv_obj_t *device_warn;
    int device_warn_persist;

    /* Lazy Bluetooth receiver (A2DP sink) mode page. */
    struct BtSinkUI *btsink;

    /* Full-screen audio visualizer (visualizer/): chooser + scope / FFT /
     * cassette.  It owns a root-level layer so it covers the status bar. */
    struct Visualizer *visualizer;

    /* Lazy 5-band PEQ page (eq/): simple/pro views, per-headphone profiles,
     * and async eq_backend worker writing CXD3778GF tone RAM on device. */
    struct EqUI *eq;

    lv_timer_t *tick_timer;
    lv_timer_t *audio_timer;

    int gesture_header_offset;

    /* Last values published to the GPU home scene, so a refresh that changes
     * nothing does not mark folded layers dirty (they would re-rasterise in
     * the background forever, 2026-11-26 GPU-home report). */
    int home_seen_playing;   /* -1 = unknown */
    int home_seen_mode;      /* -1 = unknown */
    int home_seen_pct;       /* -1 = unknown */
    int home_seen_elapsed;   /* seconds; a >1000 s track can change the label
                              * without moving the per-mille fill */

    /* Deadline (lv_tick ms) until which GPU scenes stay off.  A widget
     * animation shorter than a scene's snapshot cadence can only be shown if
     * LVGL paints it (2026-11-26 GPU toggle report). */
    double gpu_block_until;
} PlayerUI;

int  player_ui_init(PlayerUI *ui, const char *font_path);
void player_ui_start_scan(PlayerUI *ui);
void player_ui_rescan(PlayerUI *ui);
void player_ui_set_pull(PlayerUI *ui, double pull);
int  player_ui_target_refresh_ms(const PlayerUI *ui);
int  player_ui_visualizer_keep_screen_on(const PlayerUI *ui);
void player_ui_play_audio(PlayerUI *ui, const char *path);
/* Route playback through the connected A2DP peer, or back to the internal
 * DAC when address is NULL/empty.  Called by the app poll when the BT backend
 * reports a connection change; stops and resumes the current stream. */
void player_ui_set_bt_output(PlayerUI *ui, const char *address, int sample_rate);
/* Status-bar Bluetooth glyph: off hides it, on shows the glyph, active adds
 * the top-right dot (connected peer / USB DAC bridging to Bluetooth). */
void player_ui_set_bt_indicator(PlayerUI *ui, int on, int active);
void player_ui_set_wifi_indicator(PlayerUI *ui, int on, int connected, int rssi);
void player_ui_set_airplay_indicator(PlayerUI *ui, int active);
void player_ui_statusbar_dirty(void);
/* Monotonic: consumers compare it with their own last-seen generation. */
unsigned player_ui_statusbar_version(void);
/* Headset-side volume change (AVRCP absolute volume, 0..127) -> UI.  Called
 * by the BT poll; never writes the volume back to BlueALSA. */
void player_ui_sync_bt_volume(PlayerUI *ui, int level);
/* Receiver mode: mirror the phone's AVRCP level into the shared volume (and
 * the DAC), throttled by the same 3 s suppression window as the source path. */
void player_ui_sync_sink_volume(PlayerUI *ui, int level);
/* Receiver mode: adopt the local level as the baseline and push it to the
 * phone once, so entering the mode never jumps to the phone's stale level. */
void player_ui_sink_volume_push(PlayerUI *ui);
/* Safety when the user enables high gain: halve the numeric UI volume (and
 * apply it to the DAC) so the louder amplifier step cannot double the level.
 * Only called on the off -> on transition, and only when the switch really
 * changes the hardware gain (see audio_high_gain_changes_level()). */
void player_ui_halve_volume(PlayerUI *ui);
/* Set the numeric UI volume and apply it (0..120).  Used to roll back the
 * high-gain safety step when the preference could not be persisted. */
void player_ui_set_volume(PlayerUI *ui, int value);
void player_ui_play_index(PlayerUI *ui, int idx);
void player_ui_prepare_index(PlayerUI *ui, int idx);
void player_ui_open_playlist(PlayerUI *ui);
/* Deterministic/debug entry point for --dump --state trackinfo.  On the device
 * the sheet is opened by a long press on the album art. */
void player_ui_open_trackinfo(PlayerUI *ui);
void player_ui_lock(PlayerUI *ui);
void player_ui_unlock(PlayerUI *ui);
int  player_ui_is_locked(const PlayerUI *ui);
void player_ui_debug_scan_indicator(PlayerUI *ui, int x);
void player_ui_open_settings(PlayerUI *ui, const char *page);
void player_ui_open_browser(PlayerUI *ui, const char *kind, const char *page);
void player_ui_open_file_dir(PlayerUI *ui, const char *path);
/* Open a library detail page from the song-info sheet.  `kind` is
 * UI_QUEUE_ORIGIN_LIB_ALBUM or UI_QUEUE_ORIGIN_LIB_ARTIST; `arg` is the album or
 * artist key, `arg2` the album artist.  Returns 1 when the page opened. */
int  player_ui_open_library_page(PlayerUI *ui, UiQueueOriginKind kind,
                                 const char *arg, const char *arg2);
/* The page the playing queue was started from.  The whole library counts as All
 * Tracks; a queue without a page (made by another client) gives the playing
 * track's album.  Returns 0 when there is nothing to go back to. */
int  player_ui_queue_origin(PlayerUI *ui, UiQueueOrigin *out);
/* That page's name, or "Nothing playing". */
void player_ui_queue_origin_name(PlayerUI *ui, char *out, size_t n);
/* Open that page at its saved position; shows a message when it is gone. */
void player_ui_open_queue_origin(PlayerUI *ui);
void player_ui_open_usbdac(PlayerUI *ui);
/* Main-menu 均衡器.  Opens the full-content EQ page (通用/专业). */
/* Signal path: from the file to the output. */
void player_ui_open_path(void *player_ui);
void player_ui_open_eq(PlayerUI *ui);        /* Sound */
void player_ui_open_eq_full(PlayerUI *ui);   /* its five bands */
/* Deterministic --dump entry: eq|eq-simple|eq-pro|eq-pro-detail|-pro-preamp. */
void player_ui_debug_eq(PlayerUI *ui, const char *state);
/* Follows MfView; shows, updates or closes the sync screen. */
void player_ui_sync_progress(PlayerUI *ui);
void player_ui_debug_sync(PlayerUI *ui, const char *state);
/* Main-menu 可视化.  Opens the mode chooser; picking a mode enters a
 * full-screen layer with no controls.  Touch double-tap exits. */
void player_ui_open_visualizer(PlayerUI *ui);
/* Deterministic --dump entry: scope|fft|tape. */
void player_ui_debug_visualizer(PlayerUI *ui, const char *state);
/* --bench-visualizer entry: demo mode plus a forced 30 fps cap on/off. */
void player_ui_debug_visualizer_fps(PlayerUI *ui, const char *state, int high_fps);
/* GPU FFT scene ownership, polled by the app loop. */
int  player_ui_gpu_active(const PlayerUI *ui);
/* 1 when the active GPU scene is settled (paused home, no animation). */
int  player_ui_gpu_idle(const PlayerUI *ui);
int  player_ui_gpu_frame(PlayerUI *ui, double now_ms);
/* Per-loop GPU poll: starts/stops scenes and renders if one is active. */
void player_ui_gpu_poll(PlayerUI *ui, double now_ms);
/* --dump keeps the software canvas, so it disables the GPU scene. */
void player_ui_visualizer_gpu_allowed(PlayerUI *ui, int on);
/* Experimental: GPU row textures for the library tracks browser page. */
void player_ui_set_browser_gpu(PlayerUI *ui, int on);
/* Experimental: GPU row snapshots for the settings pages. */
void player_ui_set_settings_gpu(PlayerUI *ui, int on);
/* GPU home scene (default on).  --dump/host builds never start it. */
void player_ui_set_home_gpu(PlayerUI *ui, int on);
/* Persisted hardware-acceleration policy (display.conf).  Stores the config,
 * then stops/starts the per-scene paths.  MUSICOS_NO_GPU=1 is still a hard
 * off-switch for A/B debugging. */
void player_ui_set_display_config(PlayerUI *ui, const DisplayConfig *cfg);
/* Re-apply the stored config, e.g. after a lazy browser object is created. */
void player_ui_apply_display_config(PlayerUI *ui);
/* Re-read the current track (metadata + cover).  Used by the split frontend
 * after the daemon has prepared the artwork file. */
void player_ui_refresh_track(PlayerUI *ui);
/* Refresh the widgets from the latest committed MfView (ADR-0100 3e). */
void player_ui_sync_view(PlayerUI *ui);

/* Hand the screen back to LVGL for `ms` (default 400) so a widget animation is
 * rendered frame by frame instead of being sampled by a GPU scene's snapshot
 * cadence.  Stops the owning scene immediately; the normal poll restarts it
 * when the window expires.  UI thread only. */
void player_ui_gpu_pause(PlayerUI *ui, double ms);
/* Main-menu Bluetooth receiver mode.  Owns the audio route: pauses local
 * playback, makes the adapter discoverable and shows the receiver page. */
void player_ui_open_bt_sink(PlayerUI *ui);
/* Deterministic states for --dump: waiting|connecting|streaming|details|
 * disconnected|error|exit|idle. */
void player_ui_debug_btsink(PlayerUI *ui, const char *state);
void player_ui_debug_usbdac(PlayerUI *ui, const char *state);
void player_ui_toggle_play(PlayerUI *ui);
/* Report the headphone jack state (-1 unknown, 0 unplugged, 1 plugged).
 * An unplug pauses the current track when the internal DAC is the active
 * output; USB DAC, BT source and BT receiver keep playing.  Re-plugging
 * never resumes playback by itself. */
void player_ui_set_headphone(PlayerUI *ui, int state);
/* mem suspend: snapshot the audible position, close the PCM and keep the UI
 * paused.  A later play resumes at playback.elapsed (ADR-0034 §6). */
void player_ui_suspend_audio(PlayerUI *ui);
/* Shutdown dialog plumbing for power.c (see player/power_ui.c). */
void player_ui_set_power_hooks(PlayerUI *ui,
                               void (*on_shutdown)(void *ctx, int reboot),
                               void (*on_cancel)(void *ctx), void *ctx);
void player_ui_power_dialog(PlayerUI *ui, int open);
/* Transient bottom toast; used by the low-battery warning.  Safe when the
 * toast widget is not created yet (the call is ignored). */
void player_ui_show_message(PlayerUI *ui, const char *text);
/* Debug/--dump hook: open or close the volume popover. */
void player_ui_volume_pop(PlayerUI *ui, int open);
/* True while a transient popover (volume) is on screen; GPU scenes use this
 * to refresh the captured top strip every frame instead of once a second. */
int  player_ui_popover_open(void);
void player_ui_volume_pop_open(void);
void player_ui_toast_test(void);
void player_ui_power_test(void);
/* True while the status bar animates (library scan spinner). */
int  player_ui_status_animating(void);
/* Global status bar object, for GPU scenes that refresh only the top band. */
lv_obj_t *player_ui_statusbar_obj(void);
void player_ui_rescan_test(void);
int  player_ui_power_dialog_open(const PlayerUI *ui);
void player_ui_set_power_config_hooks(PlayerUI *ui,
                                      void (*get)(void *ctx, PowerConfig *out),
                                      int (*set)(void *ctx, const PowerConfig *cfg),
                                      void *ctx);
void player_ui_next(PlayerUI *ui, int delta);
void player_ui_key(PlayerUI *ui, int keycode);
/* A volume key is being held: opens the volume page where a tap on the volume
 * in the status bar would.  Returns 1 when it did. */
int player_ui_volume_key_held(PlayerUI *ui);
void player_ui_destroy(PlayerUI *ui);

#endif
