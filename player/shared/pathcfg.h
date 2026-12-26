/* pathcfg.h - storage roots for the device and the desktop host build.
 *
 * Device defaults are the real mount points (/contents, /contents_ext,
 * /data).  The host build uses $MUSICOS_MUSIC_ROOT / $MUSICOS_MUSIC_SD_ROOT
 * when set, otherwise ~/Music and ~/Music/SD; the SQLite index goes to
 * $MUSICOS_DB_PATH or the XDG/macOS application-data directory.
 */
#ifndef PLAYER_PATHCFG_H
#define PLAYER_PATHCFG_H

const char *music_root(void);
const char *music_sd_root(void);
const char *music_db_path(void);
/* Directory for small persistent settings (power.conf, advanced.conf):
 * /opt3/musicOS/data on the device, the SQLite directory on the host. */
const char *music_config_dir(void);
/* Directory for volatile runtime state (power.state):
 * /run/musicos on the device, the config directory on the host. */
const char *music_run_dir(void);

/* 1 when path is inside the SD root (or, on the device, anywhere under
 * /contents_ext).  Tracks and m3u files use this to pick the "SD" badge. */
int music_path_is_sd(const char *path);

#endif /* PLAYER_PATHCFG_H */
