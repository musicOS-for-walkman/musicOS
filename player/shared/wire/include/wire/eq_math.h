/* Public facade: include <wire/eq_math.h> with -Iwire/include.
 *
 * The canonical implementation header stays at player/wire/eq_math.h so every
 * existing "wire/eq_math.h" include (which resolves through -I.) keeps working.
 * libmusicos_frontend.a compiles with -Iwire/include only and never relies on
 * -I. being on the command line (ADR-0100 D1/A11).
 */
#include "../../eq_math.h"
