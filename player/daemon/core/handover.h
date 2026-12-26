/* core/handover.h - one external output owner (USB DAC or A2DP sink).
 *
 * Both handovers call audio_mix_enter()/audio_external_output_end(), which
 * touch the same global output state.  Without a single owner, starting the
 * sink during a USB-DAC session (or stopping an inactive sink) released the
 * other stream's claim (2026-12-03 fix review P0). */
#ifndef PLAYER_CORE_HANDOVER_H
#define PLAYER_CORE_HANDOVER_H

#define HANDOVER_NONE    0
#define HANDOVER_USBDAC  1
#define HANDOVER_BTSINK  2

/* 1 claimed, 0 already owned by `owner`, -1 owned by another source. */
int handover_claim(int owner);
/* 1 released, 0 not the owner. */
int handover_release(int owner);
int handover_owned(int owner);
int handover_owner(void);

/* Whether the current owner entered the mix session (leave must undo it). */
int handover_mix_entered(void);
void handover_set_mix_entered(int on);

#endif
