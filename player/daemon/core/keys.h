/* core/keys.h - physical buttons on the device (ADR-0098 D6).
 *
 * The daemon owns the hardware keys: transport and volume keep working while
 * the screen is off and while no frontend is alive ("盲操").  Codes match the
 * player's existing indev mapping so behaviour does not change when the same
 * key arrives through the touch driver on the desktop.
 */
#ifndef PLAYER_CORE_KEYS_H
#define PLAYER_CORE_KEYS_H

#include "daemon/core/player.h"

/* Open the key devices.  Returns the number opened (0 on the desktop build or
 * when no key device exists).  Safe to call once at daemon start. */
int keys_open(void);

/* Semantic power-key actions reported through keys_poll()'s `events`. */
#define KEYS_EV_POWER_DOWN 0x1u   /* power key pressed */
#define KEYS_EV_POWER_UP   0x2u   /* power key released */

/* Drain pending key events and apply them to the core.  Returns the number of
 * actions applied; a non-zero result means the user was active.  `events`
 * receives KEYS_EV_POWER_* bits (may be NULL). */
int keys_poll(PlayerCore *core, unsigned *events);

void keys_close(void);

/* Upper bound on opened key devices (daemon poll set size). */
#define KEYS_MAX_FDS 8

/* Opened key devices, for the daemon's poll() set (event-driven input). */
int keys_fd_count(void);
int keys_fd_at(int idx);

#endif /* PLAYER_CORE_KEYS_H */
