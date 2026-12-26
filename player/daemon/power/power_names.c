/* power_names.c - power-state strings (kept out of power.c for the line
 * ratchet; no struct access). */
#include "shared/power.h"

const char *power_state_name(PowerState state) {
    switch (state) {
    case POWER_ACTIVE: return "active";
    case POWER_DIM: return "dim";
    case POWER_SCREEN_OFF: return "screen_off";
    case POWER_DIALOG: return "dialog";
    case POWER_SHUTTING_DOWN: return "shutting_down";
    }
    return "unknown";
}
