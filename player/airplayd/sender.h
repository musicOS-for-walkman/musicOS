/* airplayd/sender.h - AirPlay 2 realtime ALAC audio sender session (ADR-0102). */
#ifndef AIRPLAYD_SENDER_H
#define AIRPLAYD_SENDER_H

#include <stddef.h>
#include <stdint.h>

typedef struct AirplaySender AirplaySender;

typedef struct {
    char ip[48];
    uint16_t port;
    char name[96];
    char id[32];
    char pin[32];        /* "" or NULL -> default "3939" for transient pairing */
    int  initial_vol;    /* 0..120 (musicOS volume axis) */
} AirplaySenderTarget;

typedef struct {
    int connected;
    int streaming;
    uint32_t sample_rate;
    uint16_t data_port;
    uint16_t control_port;
    uint16_t timing_port;
    uint16_t event_port;
    uint64_t packets_sent;
    uint64_t retransmits;
    int      volume;
    char     codec[16];
    char     error[160];
} AirplaySenderStats;

AirplaySender *airplay_sender_create(void);
void           airplay_sender_destroy(AirplaySender *s);

/* Connect, transient pair (HKP=4), SETUP phase 1/2, and RECORD.
 * Returns 0 on success, -1 on failure (see stats.error). */
int  airplay_sender_connect(AirplaySender *s, const AirplaySenderTarget *target);

/* Disconnect cleanly (TEARDOWN + join background threads + close sockets). */
void airplay_sender_disconnect(AirplaySender *s);

/* Feed interleaved S16_LE 44.1 kHz stereo PCM frames.  Accumulates into
 * 352-frame Apple ALAC verbatim packets, encrypts with ChaCha20-Poly1305,
 * paces at 7.982 ms/packet, and transmits over RTP.
 * Returns 0 on success, -1 on fatal transport error. */
int  airplay_sender_feed_pcm(AirplaySender *s, const int16_t *pcm, size_t frames);

/* Send RTSP FLUSH (call on pause / seek / track boundary) and reset frame accum. */
int  airplay_sender_flush(AirplaySender *s);

/* Set remote speaker volume using musicOS 0..120 scale. */
int  airplay_sender_set_volume(AirplaySender *s, int volume_0_120);

/* Periodic keepalive (POST /feedback every ~2s). */
int  airplay_sender_keepalive(AirplaySender *s);

void airplay_sender_stats(AirplaySender *s, AirplaySenderStats *out);

#endif
