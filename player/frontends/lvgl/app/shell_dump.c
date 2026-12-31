/* shell_dump.c - see shell_dump.h. */
#include "frontends/lvgl/app/shell_dump.h"

#include "frontends/lvgl/app/display_lvgl.h"
#ifdef MUSICOS_INPROC
#include "platform/inproc/shell_inproc.h"
#endif
#include "frontends/lvgl/ui/ui_art.h"
#include "frontends/lvgl/browser/browser.h"
#include "frontends/lvgl/page/playlist.h"
#include "frontends/lvgl/page/statusbar.h"
#include "musicos_platform/present.h"
#include "frontends/lvgl/ui/cover_thumbs.h"
#include "frontends/lvgl/ui/gpu_home.h"
#include "frontends/lvgl/ui/gpu_scene.h"
#include "frontends/lvgl/ui/ui_transition.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* List rows load thumbnails on the cover worker; the shell's worker goes
 * through the daemon, so keep ticking the control plane while waiting instead
 * of blocking the socket. */
static void dump_wait_covers(PlayerUI *ui, MfClient *mf,
                             const DebugState *st) {
    int browser = st->browser_kind != NULL;
    int playlist = st->playlist != 0;
    if (!browser && !playlist) return;
    for (int i = 0; i < 150 && cover_thumbs_pending() > 0; i++) {
#ifdef MUSICOS_INPROC
        shell_inproc_pump();
#endif
        if (mf) (void)mf_tick(mf);
        ui_art_pump();
        if (browser && ui->browser) browser_ui_tick(ui->browser);
        if (playlist) playlist_view_tick(ui->playlist);
        usleep(20000);
    }
    /* The last thumbnail can finish between two ticks of the loop above;
     * apply that completion so the dump (and the frame gate) sees the cover
     * instead of a placeholder that the live UI would already have replaced. */
    if (browser && ui->browser) browser_ui_tick(ui->browser);
    if (playlist) playlist_view_tick(ui->playlist);
}

static uint32_t g_dump_tick_ms;
static uint32_t dump_tick_cb(void) { return g_dump_tick_ms; }

static int write_frame(const char *path, const uint8_t *px, size_t n) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) {
        fprintf(stderr, "musicos-shell: open %s: %s\n", path, strerror(errno));
        return 1;
    }
    ssize_t wrote = write(fd, px, n);
    close(fd);
    if (wrote != (ssize_t)n) {
        fprintf(stderr, "musicos-shell: short dump\n");
        return 1;
    }
    printf("shell-ui: dumped %s (%zu bytes)\n", path, n);
    fflush(stdout);
    return 0;
}

static void dump_wait_opt_usage(MfClient *mf, const DebugState *st) {
    if (!mf || !st || !st->settings_page) return;
    if (strcmp(st->settings_page, "opt") != 0 &&
        strcmp(st->settings_page, "opt3") != 0 &&
        strcmp(st->settings_page, "settings-opt") != 0)
        return;
    for (int i = 0; i < 50 && !mf_view(mf)->opt_usage.present; i++) {
#ifdef MUSICOS_INPROC
        shell_inproc_pump();
#endif
        (void)mf_tick(mf);
        usleep(10000);
    }
}

/* Software frame: same pixels as the in-process `--dump` (LVGL renders into
 * display_fb(); the EGL presenter only uploads them). */
static int dump_software(PlayerUI *ui, MfClient *mf, const char *path,
                         const DebugState *st) {
    debug_state_apply(ui, st, 0);
    dump_wait_covers(ui, mf, st);
    dump_wait_opt_usage(mf, st);
    /* One status-bar tick: the software dump renders synchronously, so the
     * 1 s battery/clock timer never runs and the gauge would stay hidden. */
    statusbar_tick(ui->statusbar);
    ui_transition_finish();
    lv_obj_update_layout(ui->root);
    lv_obj_invalidate(ui->root);
    lv_refr_now(display_lv());
    lv_refr_now(display_lv());
    return write_frame(path, display_fb(), display_fb_size());
}

/* GPU frame: the real GLES2 scene readback, never a software fallback. */
static int dump_gpu(PlayerUI *ui, MfClient *mf, const char *path,
                    const DebugState *st) {
    debug_state_apply(ui, st, 1);
    dump_wait_covers(ui, mf, st);
    /* Same as the software path: the scene loop may settle before the 1 s
     * status-bar timer, so paint the battery/clock once up front. */
    statusbar_tick(ui->statusbar);
    ui_transition_finish();
    GpuScene want = debug_state_want_scene(st);
    unsigned f0 = present_gpu_frames();
    /* Drive everything (LVGL timers and the scenes) from one fixed-step clock:
     * the dumped frame is a regression artifact, and the visualizer demo
     * advances from the timestamp it is given, so wall-clock jitter would
     * change both the animation phase and the exit frame. */
    lv_tick_set_cb(dump_tick_cb);
    g_dump_tick_ms = 0;
    for (int i = 0; i < 120; i++) {
#ifdef MUSICOS_INPROC
        shell_inproc_pump();
#endif
        if (mf) (void)mf_tick(mf);
        ui_art_pump();
        g_dump_tick_ms += 16;
        lv_timer_handler();
        player_ui_gpu_poll(ui, (double)g_dump_tick_ms);
        if (gpu_scene_owner() == want && present_gpu_frames() > f0 && i >= 6 &&
            (want != GPU_SCENE_HOME || !gpu_home_idle()))
            break;
        usleep(16000);
    }
    GpuScene owner = gpu_scene_owner();
    unsigned rendered = present_gpu_frames() - f0;
    if (owner != want || rendered == 0) {
        fprintf(stderr,
                "musicos-shell: --dump-gpu scene %s did not render (owner=%s, "
                "frames=%u)\n", gpu_scene_name(want), gpu_scene_name(owner),
                rendered);
        return 1;
    }
    size_t bytes = (size_t)UI_SCREEN_W * (size_t)UI_SCREEN_H * 4u;
    uint8_t *px = malloc(bytes);
    if (!px) return 1;
    int rc = present_gpu_readback_bgra(px, UI_SCREEN_W, UI_SCREEN_H);
    if (rc == 0) rc = write_frame(path, px, bytes);
    else fprintf(stderr, "musicos-shell: --dump-gpu GL readback failed\n");
    free(px);
    return rc;
}

int shell_dump_frame(PlayerUI *ui, MfClient *mf, const char *path,
                     const DebugState *st, int gpu) {
    if (!ui || !path || !st) return 1;
    return gpu ? dump_gpu(ui, mf, path, st) : dump_software(ui, mf, path, st);
}
