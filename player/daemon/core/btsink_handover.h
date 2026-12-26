/* core/btsink_handover.h - A2DP-sink output handover (ADR-0098 split).
 *
 * The daemon owns the DAC.  Entering receiver mode must stop local PCM (or
 * hand the device to the mix session), mark sink mode so the local trims stay
 * out of the tone table, and only then start the sink backend.  Leaving does
 * the reverse in order.  ctx is a PlayerCore*. */
#ifndef PLAYER_CORE_BTSINK_HANDOVER_H
#define PLAYER_CORE_BTSINK_HANDOVER_H

int btsink_handover_enter(void *ctx);
int btsink_handover_leave(void *ctx);

#endif
