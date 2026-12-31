/* daemon/dsp/dsp_addon.h - drop-in DSP add-on confirmation monitor (RFC-0004 Phase 2).
 *
 * Security contract (mirrors daemon/bt/addon.h / RFC-0003):
 *   - Pre-confirmation scanning strictly uses lstat() on `/contents/musicOS/addons/`
 *     entries matching `dsp-<id>.tar.gz` or `dsp-<id>.remove` and NEVER reads,
 *     decompresses, or executes unconfirmed archives.
 *   - Execution happens only after explicit on-device user confirmation via
 *     `dsp.addon_decide` (`primary` / `controller` only; denied to `webd` and
 *     `observer`), delegating asynchronously to `musicos-dsp-addon`.
 */
#ifndef PLAYER_DAEMON_DSP_ADDON_H
#define PLAYER_DAEMON_DSP_ADDON_H

#include <stddef.h>
#include <stdint.h>

typedef enum {
    DSP_ADDON_NONE = 0,
    DSP_ADDON_INSTALL,
    DSP_ADDON_REMOVE,
} DspAddonAction;

typedef struct {
    DspAddonAction pending;
    char provider_id[33];
    char file[64];
    int64_t size;
    int busy;
    char result[16];     /* "none", "installed", "removed", "discarded", "failed" */
    int result_seq;
    char error[128];
} DspAddonSnapshot;

const char *dsp_addon_action_name(DspAddonAction a);
int dsp_addon_action_parse(const char *name, DspAddonAction *out);

/* Poll drop-in state from daemon_poll.c.  Returns 1 if snapshot state changed.
 * Sets *woke_prompt = 1 when a new pending prompt appears; writes the affected
 * provider id to reloaded_id (non-empty) when an install/removal succeeds. */
int dsp_addon_tick(int ums_active, int scan_fs, int *woke_prompt,
                   char *reloaded_id, size_t reloaded_cap);

void dsp_addon_snapshot(DspAddonSnapshot *out);

int dsp_addon_decide(const char *provider_id, DspAddonAction action,
                     int confirm, char *err_buf, size_t err_cap);

/* Directly uninstall an installed third-party DSP add-on (`dsp.addon_remove`,
 * restricted to `primary` / `controller` roles). */
int dsp_addon_remove_installed(const char *provider_id,
                               char *err_buf, size_t err_cap);

/* Reset state (for unit tests). */
void dsp_addon_reset(void);

#endif /* PLAYER_DAEMON_DSP_ADDON_H */
