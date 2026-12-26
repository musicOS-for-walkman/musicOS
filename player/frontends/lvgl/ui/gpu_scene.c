/* ui/gpu_scene.c - see ui/gpu_scene.h. */
#include "frontends/lvgl/ui/gpu_scene.h"

#include "shared/log.h"
#include "frontends/lvgl/ui/gl_common.h"

static GpuScene g_owner = GPU_SCENE_NONE;

const char *gpu_scene_name(GpuScene scene) {
    switch (scene) {
    case GPU_SCENE_HOME: return "home";
    case GPU_SCENE_BROWSER: return "browser";
    case GPU_SCENE_PLAYLIST: return "playlist";
    case GPU_SCENE_PANEL: return "panel";
    case GPU_SCENE_VISUALIZER: return "visualizer";
    default: return "none";
    }
}

int gpu_scene_claim(GpuScene scene) {
    if (scene == GPU_SCENE_NONE) return -1;
    if (g_owner == scene) return 0;
    if (g_owner != GPU_SCENE_NONE) {
        LOG_D("gpu", "scene %s busy (owner=%s)\n", gpu_scene_name(scene),
              gpu_scene_name(g_owner));
        return -1;
    }
    g_owner = scene;
    LOG_D("gpu", "scene %s owned\n", gpu_scene_name(scene));
    return 0;
}

void gpu_scene_release(GpuScene scene) {
    if (g_owner != scene) return;
    g_owner = GPU_SCENE_NONE;
    LOG_D("gpu", "scene %s released\n", gpu_scene_name(scene));
}

GpuScene gpu_scene_owner(void) { return g_owner; }

int gpu_scene_render_frame(GpuScene scene, double now_ms,
                           void (*draw)(void *ctx), void *ctx) {
    /* A non-owner drawing here would paint under the scene that does own the
     * surface; that is a caller bug, not a race, so say so once instead of
     * producing a half-drawn frame. */
    if (scene != GPU_SCENE_NONE && g_owner != scene) {
        LOG_D("gpu", "frame for %s while %s owns the surface\n",
              gpu_scene_name(scene), gpu_scene_name(g_owner));
        return 0;
    }
    return gl_common_scene_frame(now_ms, draw, ctx);
}
