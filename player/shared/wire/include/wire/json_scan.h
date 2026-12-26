/* Public facade: include <wire/json_scan.h> with -Iwire/include.
 *
 * The canonical implementation header stays at player/wire/json_scan.h so every
 * existing "wire/json_scan.h" include (which resolves through -I.) keeps working.
 * libmusicos_frontend.a compiles with -Iwire/include only and never relies on
 * -I. being on the command line (ADR-0100 D1/A11).
 */
#include "../../json_scan.h"
