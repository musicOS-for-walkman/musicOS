/* ui/gpu_scene.h - who owns the GPU surface.
 *
 * The home, browser, playlist, settings-panel and visualizer scenes all draw
 * into the same display-level surface.  That used to be coordinated only by
 * "start this before that" rules in player_ui_gpu_poll() plus the presenter's
 * own display_gpu_render() flag, and a scene that stopped after another one
 * started would clear the flag the new scene had just set.
 *
 * A scene claims ownership before it opens its renderer and releases it after
 * closing.  Starting while another scene owns the surface fails instead of
 * silently stealing it, so the invariant is enforced at the entry point rather
 * than remembered by the poll order.
 */
#ifndef PLAYER_UI_GPU_SCENE_H
#define PLAYER_UI_GPU_SCENE_H

typedef enum {
    GPU_SCENE_NONE = 0,
    GPU_SCENE_HOME,
    GPU_SCENE_BROWSER,
    GPU_SCENE_PLAYLIST,
    GPU_SCENE_PANEL,
    GPU_SCENE_VISUALIZER
} GpuScene;

/* 0 when acquired (or already owned by `scene`), -1 when another scene owns
 * the surface. */
int gpu_scene_claim(GpuScene scene);

/* Only the owner can release; releasing from a non-owner is a no-op so a late
 * teardown cannot strand the next scene. */
void gpu_scene_release(GpuScene scene);

/* Render one frame through the shared envelope (ui/gl_common.h): the owner
 * check, present_gpu_begin/end and the floating-layer composite live here so a
 * scene cannot forget one of them.  Returns 1 when a frame was presented.
 * Adopting scenes: gpu_fft (done).  gpu_home/gpu_browser/gpu_panel still open
 * their own surface because they interleave scene-specific uploads with the
 * draw; arch-check.py reports them until they are migrated. */
int gpu_scene_render_frame(GpuScene scene, double now_ms,
                           void (*draw)(void *ctx), void *ctx);

GpuScene gpu_scene_owner(void);
const char *gpu_scene_name(GpuScene scene);

#endif /* PLAYER_UI_GPU_SCENE_H */
