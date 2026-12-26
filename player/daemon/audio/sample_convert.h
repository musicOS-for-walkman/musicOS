/* audio/sample_convert.h - engine samples -> output wire formats.
 *
 * The engine carries every stream as interleaved int32 at full 32-bit scale.
 * Lossless decoders left-justify 16/20/24-bit samples (FFmpeg's FLAC, ALAC and
 * PCM decoders shift by 32-bps), so for those sources the low bits are zero
 * and the shifts below are exact; only lossy float sources carry real low-bit
 * information that gets rounded away at 16-bit output.
 */
#ifndef PLAYER_AUDIO_SAMPLE_CONVERT_H
#define PLAYER_AUDIO_SAMPLE_CONVERT_H

#include <stdint.h>

/* Round to nearest and saturate.  Plain >>16 truncates toward -inf, which
 * biases quiet passages downward and is audible as a DC/level shift. */
static inline int16_t audio_s32_to_s16(int32_t v) {
    int32_t q = v >> 16;
    int32_t rem = v & 0xFFFF;
    if (rem >= 0x8000) q++;
    if (q > 32767) q = 32767;
    if (q < -32768) q = -32768;
    return (int16_t)q;
}

/* ALSA SND_PCM_FORMAT_S24_LE: 24 significant bits in the low three bytes of a
 * 32-bit word.  The upper byte is padding; sign extension is harmless. */
static inline int32_t audio_s32_to_s24(int32_t v) {
    int32_t q = v >> 8;
    int32_t rem = v & 0xFF;
    if (rem >= 0x80) q++;
    if (q > 8388607) q = 8388607;
    if (q < -8388608) q = -8388608;
    return q;
}

#endif /* PLAYER_AUDIO_SAMPLE_CONVERT_H */
