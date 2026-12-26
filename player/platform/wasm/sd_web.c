/* sd_web.c - the browser SD slot's C side (ADR-0059 WEB-08).
 *
 * The shadow filesystem is built in JS; after it is mounted the library has to
 * be re-indexed, otherwise tracks read from /contents_ext/MUSIC have no library
 * entry and the files page cannot play them.  The scan itself is the same code
 * path the device runs at boot.
 */
#include "daemon/library/library.h"

#include <emscripten.h>

EMSCRIPTEN_KEEPALIVE int web_sd_rescan(void) {
    /* Synchronous: the shadow filesystem lives on the main thread and a
     * scanner pthread would not see it. */
    return library_rescan_sync();
}
