/* core/usbdac_handover.h - see usbdac_handover.c. */
#ifndef PLAYER_CORE_USBDAC_HANDOVER_H
#define PLAYER_CORE_USBDAC_HANDOVER_H

/* ctx is a PlayerCore*.  Return <0 on failure, else the backend's status. */
int usbdac_handover_enter(void *ctx);
int usbdac_handover_leave(void *ctx);
/* Release a claim whose async activation failed after enter() returned. */
void usbdac_handover_reap(void);

#endif
