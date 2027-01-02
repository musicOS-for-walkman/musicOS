/* shared/device_identity.h - read-only hardware-vs-image identity check.
 *
 * Ownership & invariants:
 *   - Pure read-only helper with zero daemon, LVGL, or heap dependencies.
 *   - Compares the hardware model reported by Sony NVP (/dev/icx_nvp/{033,011,007})
 *     against the image target in /etc/musicos-release (device= / board=).
 *   - Normalizes models to musicOS image targets (e.g. NW-ZX300 and NW-ZX300A
 *     both map to "zx300a"; NW-WM1A maps to "wm1a"; NW-WM1Z maps to "wm1z").
 *   - Sets `mismatch = 1` ONLY when both hardware and image targets are known
 *     and disagree. Missing NVP, missing release file, unknown models, or host
 *     simulator runs without preview env always return `mismatch = 0`.
 *   - Downstream components and unprivileged add-ons treat /etc/musicos-release
 *     as the single source of truth after this boot-time check.
 */
#ifndef PLAYER_SHARED_DEVICE_IDENTITY_H
#define PLAYER_SHARED_DEVICE_IDENTITY_H

typedef struct {
    int mismatch;           /* 1 iff both targets are known and differ */
    char hw_target[16];     /* canonical hardware target, e.g. "wm1z" */
    char hw_label[32];      /* display label from NVP, e.g. "NW-WM1Z" */
    char image_target[16];  /* canonical image target, e.g. "wm1a" */
    char image_label[32];   /* display label from release, e.g. "NW-WM1A" */
} DeviceIdentityCheck;

/* Injectable-path entry point for unit tests. NULL selects the defaults
 * ("/etc/musicos-release" and "/dev/icx_nvp"). */
void device_identity_check_paths(const char *release_path,
                                 const char *nvp_dir,
                                 DeviceIdentityCheck *out);

/* Runtime entry point for startup verification. On MUSICOS_HOST / MUSICOS_WASM,
 * reports no mismatch unless MUSICOS_DEVICE_MISMATCH_PREVIEW is non-empty. */
void device_identity_check(DeviceIdentityCheck *out);

#endif /* PLAYER_SHARED_DEVICE_IDENTITY_H */
