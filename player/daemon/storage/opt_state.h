/* opt_state.h - /opt3 partition usage breakdown and selective reset.
 *
 * The daemon owns the state root (/opt3/musicOS/data on device, or
 * music_config_dir() on host).  This module computes per-category disk usage
 * on demand and performs whitelisted selective resets before reboot while
 * protecting firmware images, stock Sony assets, DAC calibration, Wi-Fi kernel
 * modules, stock EQ tables, and SSH keys.
 */
#ifndef PLAYER_DAEMON_STORAGE_OPT_STATE_H
#define PLAYER_DAEMON_STORAGE_OPT_STATE_H

#define OPT_RESET_CACHE    (1u << 0)
#define OPT_RESET_LIBRARY  (1u << 1)
#define OPT_RESET_ADDONS   (1u << 2)
#define OPT_RESET_SETTINGS (1u << 3)
#define OPT_RESET_ALL_MASK \
    (OPT_RESET_CACHE | OPT_RESET_LIBRARY | OPT_RESET_ADDONS | OPT_RESET_SETTINGS)

typedef struct {
    char root_path[128];
    unsigned long long total_bytes;
    unsigned long long used_bytes;
    unsigned long long free_bytes;
    unsigned long long firmware_bytes;
    unsigned long long cache_bytes;
    unsigned long long library_bytes;
    unsigned long long addons_bytes;
    unsigned long long settings_bytes;
    unsigned long long system_bytes;
    int available;
} OptUsage;

typedef struct {
    unsigned mask;
    unsigned long long freed_bytes;
    int deleted_files;
    int errors;
} OptResetResult;

/* Compute /opt3 (or host config dir) disk usage breakdown.  Returns 0 on
 * success, -1 on invalid arguments or unreadable root. */
int opt_state_scan(OptUsage *out);

/* Explicit-root variant used by unit tests. */
int opt_state_scan_at(const char *opt_root, const char *data_dir,
                      const char *addons_dir, OptUsage *out);

/* Delete only the whitelisted categories selected in `mask` (non-zero subset
 * of OPT_RESET_ALL_MASK).  Does NOT stop services or trigger reboot; callers
 * handle daemon teardown and shutdown sequencing. */
int opt_state_reset(unsigned mask, OptResetResult *out);

/* Explicit-root variant used by unit tests. */
int opt_state_reset_at(const char *opt_root, const char *data_dir,
                       const char *addons_dir, unsigned mask,
                       OptResetResult *out);

/* Process-wide guard set once a selective reset has begun so periodic ticks
 * and daemon_stop() do not recreate deleted session/volume/audio/power files
 * on the way down to reboot. */
void opt_state_mark_resetting(void);
int  opt_state_is_resetting(void);

#endif /* PLAYER_DAEMON_STORAGE_OPT_STATE_H */
