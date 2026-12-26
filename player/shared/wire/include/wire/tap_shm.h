/* Public facade: include <wire/tap_shm.h> with -Iwire/include.
 *
 * The canonical implementation header stays at player/wire/tap_shm.h so every
 * existing "wire/tap_shm.h" include (which resolves through -I.) keeps working.
 * libmusicos_frontend.a compiles with -Iwire/include only and never relies on
 * -I. being on the command line (ADR-0100 D1/A11).
 */
#include "../../tap_shm.h"
