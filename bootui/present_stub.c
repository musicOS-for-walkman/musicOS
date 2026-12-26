/* present_stub.c - host-only presenter for `make -C bootui dump`.
 *
 * bootui.c only calls present_init/present_frame/present_set_rotate, so the
 * layout preview can render into its framebuffer without EGL, a framebuffer
 * device or the Mali blob.
 */
#include "musicos_platform/present.h"

int present_init(int w, int h) { (void)w; (void)h; return 0; }
void present_frame(const void *pixels) { (void)pixels; }
void present_set_rotate(int r) { (void)r; }
