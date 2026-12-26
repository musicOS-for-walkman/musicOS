/* daemon/audio/channel_dsp.h - stereo balance & mono downmix PCM helpers.
 *
 * Pure integer DSP with zero heap allocation, shared by local playback / mix
 * (out_alsa.c / out_sdl.c), exclusive USB DAC (uac_stream.c) and exclusive
 * A2DP sink (btsink/backend.c).
 *
 * Balance range: [-10, +10] (0 = center, -10 = full left, +10 = full right).
 * Only the opposite channel is attenuated (never boosted past 0 dBFS), so
 * balance cannot clip a full-scale signal.  Mono downmix averages (L + R) / 2
 * first and then applies balance.
 */
#ifndef PLAYER_AUDIO_CHANNEL_DSP_H
#define PLAYER_AUDIO_CHANNEL_DSP_H

#include <stddef.h>
#include <stdint.h>

#define AUDIO_BALANCE_MIN (-10)
#define AUDIO_BALANCE_MAX (10)

static inline int audio_balance_clamp(int balance) {
    if (balance < AUDIO_BALANCE_MIN) return AUDIO_BALANCE_MIN;
    if (balance > AUDIO_BALANCE_MAX) return AUDIO_BALANCE_MAX;
    return balance;
}

static inline void audio_channel_process_s32(int32_t *pcm, size_t frames,
                                             int channels, int mono,
                                             int balance) {
    if (!pcm || frames == 0 || channels < 2) return;
    balance = audio_balance_clamp(balance);
    if (!mono && balance == 0) return;

    int gain_l = balance > 0 ? (10 - balance) : 10;
    int gain_r = balance < 0 ? (10 + balance) : 10;

    for (size_t i = 0; i < frames; i++) {
        int64_t l = pcm[i * (size_t)channels];
        int64_t r = pcm[i * (size_t)channels + 1];
        if (mono) {
            int64_t m = (l + r) / 2;
            l = m;
            r = m;
        }
        if (gain_l < 10) l = (l * gain_l) / 10;
        if (gain_r < 10) r = (r * gain_r) / 10;
        if (l > INT32_MAX) l = INT32_MAX;
        if (l < INT32_MIN) l = INT32_MIN;
        if (r > INT32_MAX) r = INT32_MAX;
        if (r < INT32_MIN) r = INT32_MIN;
        pcm[i * (size_t)channels] = (int32_t)l;
        pcm[i * (size_t)channels + 1] = (int32_t)r;
    }
}

static inline void audio_channel_process_s16(int16_t *pcm, size_t frames,
                                             int channels, int mono,
                                             int balance) {
    if (!pcm || frames == 0 || channels < 2) return;
    balance = audio_balance_clamp(balance);
    if (!mono && balance == 0) return;

    int gain_l = balance > 0 ? (10 - balance) : 10;
    int gain_r = balance < 0 ? (10 + balance) : 10;

    for (size_t i = 0; i < frames; i++) {
        int32_t l = pcm[i * (size_t)channels];
        int32_t r = pcm[i * (size_t)channels + 1];
        if (mono) {
            int32_t m = (l + r) / 2;
            l = m;
            r = m;
        }
        if (gain_l < 10) l = (l * gain_l) / 10;
        if (gain_r < 10) r = (r * gain_r) / 10;
        if (l > INT16_MAX) l = INT16_MAX;
        if (l < INT16_MIN) l = INT16_MIN;
        if (r > INT16_MAX) r = INT16_MAX;
        if (r < INT16_MIN) r = INT16_MIN;
        pcm[i * (size_t)channels] = (int16_t)l;
        pcm[i * (size_t)channels + 1] = (int16_t)r;
    }
}

#endif /* PLAYER_AUDIO_CHANNEL_DSP_H */
