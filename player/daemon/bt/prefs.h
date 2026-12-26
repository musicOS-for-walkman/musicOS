#ifndef PLAYER_BT_PREFS_H
#define PLAYER_BT_PREFS_H

#include <stdint.h>

/* Persistent Bluetooth preferences (bt.conf), kept separately from power.conf.
 *
 * Keys:
 *   auto_off_s    = 0 | 600 | 1800 | 3600 | 21600 | 43200
 *   codec         = auto | LDAC | AAC | SBC
 *   ldac_quality  = abr | hq | sq | mq
 */
int bt_prefs_load(void);
int bt_prefs_auto_off(void);
int bt_prefs_set_auto_off(int seconds);
const char *bt_prefs_codec(void);
int bt_prefs_set_codec(const char *codec);
const char *bt_prefs_ldac_quality(void);
int bt_prefs_set_ldac_quality(const char *quality);

/* Idle auto-off tracker called on the daemon's 1 Hz BT tick.
 * Returns 1 once when `powered && !active` has lasted >= auto_off_s. */
int bt_prefs_auto_off_tick(int powered, int active, uint32_t now_ms);
void bt_prefs_auto_off_reset(void);

#endif
