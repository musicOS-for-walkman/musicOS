/* core/handover.c - see handover.h. */
#include "daemon/core/handover.h"

static int g_owner = HANDOVER_NONE;
static int g_mix_entered;

int handover_claim(int owner) {
    if (owner == HANDOVER_NONE) return -1;
    if (g_owner == owner) return 0;
    if (g_owner != HANDOVER_NONE) return -1;
    g_owner = owner;
    g_mix_entered = 0;
    return 1;
}

int handover_release(int owner) {
    if (g_owner != owner) return 0;
    g_owner = HANDOVER_NONE;
    g_mix_entered = 0;
    return 1;
}

int handover_owned(int owner) { return g_owner == owner; }
int handover_owner(void) { return g_owner; }
int handover_mix_entered(void) { return g_mix_entered; }
void handover_set_mix_entered(int on) { g_mix_entered = on ? 1 : 0; }
