/* shared/wire/fx_proto.h - messages between musicosd and musicos-fx.
 *
 * One SOCK_SEQPACKET message per request and one per reply, so there is no
 * framing.  Both ends run on the same machine: native byte order.  Audio is
 * interleaved stereo float, full scale = 1.0.  This header must stay free of
 * libc types beyond stdint: the helper is built against an older glibc.
 */
#ifndef MUSICOS_FX_PROTO_H
#define MUSICOS_FX_PROTO_H

#include <stdint.h>

#define FX_MAGIC      0x31584653u     /* "SFX1" */
#define FX_MAX_FRAMES 2048            /* frames in one message, either way */

enum { FX_OP_HELLO = 1, FX_OP_CONFIG, FX_OP_RESET, FX_OP_PROCESS };

typedef struct {
    uint32_t magic;
    uint32_t op;
    uint32_t seq;       /* echoed in the reply */
    int32_t  status;    /* reply: 0 = ok, otherwise the failing step's code */
    int32_t  variant;   /* CONFIG: vinyl type 1..4, or DSEE HX mode 0..4 */
    int32_t  rate;      /* CONFIG: input rate; reply: output rate */
    int32_t  frames;    /* PROCESS: frames that follow; reply: same */
    int32_t  reserved;
} FxMsg;

/* The block Sony's code works in at `rate`; 0 when the rate is unsupported. */
static inline int fx_block_frames(int rate) {
    switch (rate) {
    case 44100: case 48000: return 512;
    case 88200: case 96000: return 1024;
    case 176400: case 192000: return 2048;
    default: return 0;
    }
}

#endif /* MUSICOS_FX_PROTO_H */
