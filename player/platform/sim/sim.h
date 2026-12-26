/* sim.h - the virtual device behind the host / wasm builds (ADR-0059).
 *
 * `MUSICOS_SIM` turns the player into a demo unit: capabilities are present,
 * backends are state machines instead of kernel interfaces.  This file is the
 * shared state the backends (power_sim.c, sim_bt.c, sim_usbdac.c, ...) read
 * and the browser dev panel writes.
 */
#ifndef PLAYER_SIM_SIM_H
#define PLAYER_SIM_SIM_H

#include <stdint.h>

typedef struct {
    int battery_pct;   /* 0..100 */
    int charging;      /* external power present */
    int backlight;     /* 0..255, what power.c last asked for */
    int powered_off;   /* shutdown() was accepted */
} SimSnapshot;

/* Reads SIM_BATTERY / SIM_CHARGER at startup (host runs without a panel). */
void sim_init(void);
void sim_get(SimSnapshot *out);

/* Battery model: drains while unplugged, charges when plugged.  Called from
 * the power backend's battery_read(), so no extra tick is needed. */
int sim_battery_read(int *pct, int *charging, int *voltage_mv, int *external);

/* Control surface.  On wasm these are exported for the dev panel; on the host
 * they are available for tests (`SIM_BATTERY=5 ./musicos-player-host`). */
void sim_set_battery(int pct);
void sim_set_charger(int on);
void sim_set_backlight(int value);
void sim_poweroff(int reboot);

#endif /* PLAYER_SIM_SIM_H */
