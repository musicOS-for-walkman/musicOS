/* media.c - libavformat/libavcodec audio decode + probe.
 *
 * This is the single codec boundary for the player.  Codec/container support is
 * selected in Buildroot; player code only pulls interleaved S16 from here.
 */
#define _GNU_SOURCE
#include "media.h"
#include "taglib_probe.h"

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/dict.h>
#include <libavutil/log.h>
#include <libavutil/samplefmt.h>
#include <libswresample/swresample.h>

#include <errno.h>
#include <math.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

typedef struct {
    AVFormatContext *fmt;
    AVCodecContext *ctx;
    SwrContext *swr;
    AVPacket *pkt;
    AVFrame *frame;
    int stream_index;
    int flush_sent;
    int flush_done;
    int pkt_pending;    /* packet read but codec returned EAGAIN on send */
    int seek_pending;
    double seek_target;
    double next_pts;
    int32_t *pending;   /* converted tail, interleaved at 32-bit scale */
    int pending_frames;
    int pending_pos;
    int out_bits;
} DecoderPriv;

/* Output depth exposed to the engine.  FFmpeg left-justifies lossless
 * 17..24-bit samples into S32 (shift = 32 - bps); lossy decoders give float,
 * which we keep at the historical 16-bit output. */
static int decoder_output_bits(const AVCodecContext *ctx) {
    switch (ctx->sample_fmt) {
    case AV_SAMPLE_FMT_FLT: case AV_SAMPLE_FMT_FLTP:
    case AV_SAMPLE_FMT_DBL: case AV_SAMPLE_FMT_DBLP:
        return 16;
    default:
        break;
    }
    int bits = ctx->bits_per_raw_sample;
    if (bits <= 0) bits = av_get_bytes_per_sample(ctx->sample_fmt) * 8;
    if (bits <= 16) return 16;
    if (bits <= 24) return 24;
    return 32;
}

static void codec_label(enum AVCodecID id, char *out, size_t cap) {
    const char *n = avcodec_get_name(id);
    if (!n) { snprintf(out, cap, "AUDIO"); return; }
    size_t j = 0;
    for (size_t i = 0; n[i] && j + 1 < cap; i++) {
        char c = n[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        out[j++] = c;
    }
    out[j] = 0;
}

static void format_rate(unsigned rate, int bits, char *out, size_t cap) {
    if (rate % 1000 == 0)
        snprintf(out, cap, "%u kHz / %d bit", rate / 1000, bits);
    else
        snprintf(out, cap, "%.1f kHz / %d bit", rate / 1000.0, bits);
}

static void copy_tag(const AVDictionary *dict, const char *key, char *dst, size_t cap) {
    const AVDictionaryEntry *e = av_dict_get(dict, key, NULL, 0);
    if (e && e->value) snprintf(dst, cap, "%s", e->value);
}

/* Keep this table in the same order as docs/library-metadata.md. Every entry
 * must be decodable by the FFmpeg build (BR2_PACKAGE_FFMPEG_DECODERS="all")
 * *and* survive the app's tag/PCM path. */
static const char *const k_audio_ext[] = {
    ".flac", ".mp3", ".m4a", ".alac", ".aac",
    ".wav",  ".ogg", ".opus", ".wma",
};

static int has_suffix_ci(const char *s, const char *suffix) {
    size_t n = strlen(s), m = strlen(suffix);
    if (n < m) return 0;
    return strncasecmp(s + n - m, suffix, m) == 0;
}

int media_is_audio_path(const char *name) {
    if (!name || !name[0]) return 0;
    const char *base = strrchr(name, '/');
    base = base ? base + 1 : name;
    for (size_t i = 0; i < sizeof(k_audio_ext) / sizeof(k_audio_ext[0]); i++)
        if (has_suffix_ci(base, k_audio_ext[i])) return 1;
    return 0;
}

int media_probe(const char *path, MediaInfo *info) {
    if (!path || !info) return -1;
    av_log_set_level(AV_LOG_ERROR);
    memset(info, 0, sizeof(*info));

    /* TagLib is the authority for ARTISTS/albumartist/track/disc because
     * FFmpeg collapses repeated TXXX/freeform values.  A failure is not fatal:
     * the FFmpeg fallbacks below still produce a usable single-credit row. */
    taglib_probe(path, info);

    AVFormatContext *fmt = NULL;
    if (avformat_open_input(&fmt, path, NULL, NULL) < 0) return -1;
    if (avformat_find_stream_info(fmt, NULL) < 0) { avformat_close_input(&fmt); return -1; }
    int si = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
    if (si < 0) { avformat_close_input(&fmt); return -1; }
    AVStream *st = fmt->streams[si];
    AVCodecParameters *par = st->codecpar;

    copy_tag(fmt->metadata, "title", info->title, sizeof(info->title));
    copy_tag(fmt->metadata, "artist", info->artist, sizeof(info->artist));
    copy_tag(fmt->metadata, "album", info->album, sizeof(info->album));
    if (!info->title[0]) copy_tag(st->metadata, "title", info->title, sizeof(info->title));
    if (!info->artist[0]) copy_tag(st->metadata, "artist", info->artist, sizeof(info->artist));
    if (!info->album[0]) copy_tag(st->metadata, "album", info->album, sizeof(info->album));
    if (!info->album_artist[0]) {
        copy_tag(fmt->metadata, "album_artist", info->album_artist,
                 sizeof(info->album_artist));
        if (!info->album_artist[0])
            copy_tag(fmt->metadata, "albumartist", info->album_artist,
                     sizeof(info->album_artist));
    }
    if (info->track_no <= 0) {
        char num[32] = "";
        copy_tag(fmt->metadata, "track", num, sizeof(num));
        if (num[0]) info->track_no = atoi(num);
    }
    if (info->disc_no <= 0) {
        char num[32] = "";
        copy_tag(fmt->metadata, "disc", num, sizeof(num));
        if (num[0]) info->disc_no = atoi(num);
    }

    info->rate = par->sample_rate > 0 ? par->sample_rate : 44100;
    info->channels = par->ch_layout.nb_channels > 0 ? par->ch_layout.nb_channels : 2;
    int bits = par->bits_per_raw_sample > 0 ? par->bits_per_raw_sample : 16;
    info->bit_depth = bits > 0 ? bits : 0;
    codec_label(par->codec_id, info->codec, sizeof(info->codec));
    format_rate((unsigned)info->rate, bits, info->format, sizeof(info->format));

    if (fmt->duration != AV_NOPTS_VALUE && fmt->duration > 0)
        info->duration = (int)(fmt->duration / AV_TIME_BASE);
    else if (st->duration != AV_NOPTS_VALUE && st->time_base.den)
        info->duration = (int)(st->duration * st->time_base.num / st->time_base.den);
    avformat_close_input(&fmt);
    return 0;
}

int media_export_cover(const char *path, char *out_path, int out_cap) {
    if (!path || !out_path || out_cap < 32) return -1;
    AVFormatContext *fmt = NULL;
    if (avformat_open_input(&fmt, path, NULL, NULL) < 0) return -1;
    int rc = -1;
    for (unsigned i = 0; i < fmt->nb_streams; i++) {
        AVStream *st = fmt->streams[i];
        if (st->disposition & AV_DISPOSITION_ATTACHED_PIC) {
            const AVPacket *p = &st->attached_pic;
            int is_jpeg = p->data && p->size > 4 &&
                          p->data[0] == 0xff && p->data[1] == 0xd8;
            int is_png = p->data && p->size >= 8 &&
                         !memcmp(p->data, "\x89PNG\r\n\x1a\n", 8);
            if (is_jpeg || is_png) {
                /* mkstemp keeps the now-playing loader and the cover-thumbnail
                 * worker from racing on the same /tmp name.  The loader sniffs
                 * the signature, so the extensionless temp file is fine. */
                snprintf(out_path, out_cap, "/tmp/musicos-cover-XXXXXX");
                /* mkostemp, not mkstemp: a spawned helper must not inherit
                 * this temp file (P1-04). */
                int fd = mkostemp(out_path, O_CLOEXEC);
                if (fd >= 0) {
                    ssize_t n = write(fd, p->data, (size_t)p->size);
                    close(fd);
                    if (n == p->size) rc = 0;
                    else unlink(out_path);
                }
            }
            break;
        }
    }
    avformat_close_input(&fmt);
    return rc;
}

static double decoder_frame_time(DecoderPriv *p, AVFrame *f) {
    AVStream *st = p->fmt->streams[p->stream_index];
    int64_t ts = f->best_effort_timestamp;
    if (ts == AV_NOPTS_VALUE) ts = f->pts;
    if (ts == AV_NOPTS_VALUE) return p->next_pts;
    double t = (double)ts * av_q2d(st->time_base);
    if (st->start_time != AV_NOPTS_VALUE)
        t -= (double)st->start_time * av_q2d(st->time_base);
    return t;
}

static int decoder_read(MediaDecoder *d, int32_t *dst, int max_frames) {
    DecoderPriv *p = (DecoderPriv *)d->priv;
    int produced = 0;
    int flush_spins = 0;
    while (produced < max_frames) {
        if (p->pending_frames > 0) {
            int take = p->pending_frames - p->pending_pos;
            if (take > max_frames - produced) take = max_frames - produced;
            memcpy(dst + (size_t)produced * 2,
                   p->pending + (size_t)p->pending_pos * 2,
                   (size_t)take * 2 * sizeof(int32_t));
            produced += take;
            p->pending_pos += take;
            if (p->pending_pos >= p->pending_frames) {
                free(p->pending);
                p->pending = NULL;
                p->pending_frames = p->pending_pos = 0;
            }
            continue;
        }

        if (!p->flush_sent) {
            if (!p->pkt_pending) {
                int rr = av_read_frame(p->fmt, p->pkt);
                if (rr < 0) {
                    p->flush_sent = 1;
                    /* Enter the codec drain state.  The old code sent the
                     * NULL packet and then returned on the next EOF without
                     * ever calling receive_frame(), dropping every delayed
                     * frame the codec still had buffered. */
                    int sr = avcodec_send_packet(p->ctx, NULL);
                    if (sr < 0 && sr != AVERROR_EOF && sr != AVERROR(EAGAIN))
                        return produced ? produced : -1;
                } else if (p->pkt->stream_index != p->stream_index) {
                    av_packet_unref(p->pkt);
                    continue;
                } else {
                    p->pkt_pending = 1;
                }
            }
            if (p->pkt_pending) {
                int sr = avcodec_send_packet(p->ctx, p->pkt);
                if (sr == AVERROR(EAGAIN)) {
                    /* Codec output is full: drain frames below, then retry
                     * the same packet.  Do not unref it. */
                } else {
                    av_packet_unref(p->pkt);
                    p->pkt_pending = 0;
                    if (sr < 0 && sr != AVERROR_EOF)
                        return produced ? produced : -1;
                }
            }
        }

        int got = 0;
        for (;;) {
            int ret = avcodec_receive_frame(p->ctx, p->frame);
            if (ret == AVERROR(EAGAIN)) break;
            if (ret == AVERROR_EOF) { p->flush_done = 1; break; }
            if (ret < 0) return produced ? produced : -1;
            double frame_start = decoder_frame_time(p, p->frame);
            int out_nb = swr_get_out_samples(p->swr, p->frame->nb_samples);
            if (out_nb < 1) out_nb = p->frame->nb_samples + 64;
            int32_t *conv = (int32_t *)malloc((size_t)out_nb * 2 * sizeof(int32_t));
            if (!conv) { av_frame_unref(p->frame); return produced ? produced : -1; }
            uint8_t *outp = (uint8_t *)conv;
            int got_n = swr_convert(p->swr, &outp, out_nb,
                                    (const uint8_t **)p->frame->extended_data,
                                    p->frame->nb_samples);
            av_frame_unref(p->frame);
            if (got_n <= 0) { free(conv); continue; }
            if (p->seek_pending) {
                if (frame_start < 0.0) frame_start = p->next_pts;
                double end = frame_start + (double)got_n / (double)p->ctx->sample_rate;
                if (end <= p->seek_target) {
                    p->next_pts = end;
                    free(conv);
                    continue;
                }
                if (frame_start < p->seek_target) {
                    int skip = (int)((p->seek_target - frame_start) *
                                     (double)p->ctx->sample_rate + 0.5);
                    if (skip < 0) skip = 0;
                    if (skip >= got_n) {
                        p->next_pts = end;
                        free(conv);
                        continue;
                    }
                    memmove(conv, conv + (size_t)skip * 2,
                            (size_t)(got_n - skip) * 2 * sizeof(int32_t));
                    got_n -= skip;
                    frame_start = p->seek_target;
                }
                p->seek_pending = 0;
            }
            p->next_pts = frame_start + (double)got_n / (double)p->ctx->sample_rate;
            p->pending = conv;
            p->pending_frames = got_n;
            p->pending_pos = 0;
            got = 1;
            break;
        }

        if (got) continue;
        if (p->flush_done) return produced;
        if (p->flush_sent) {
            /* After a NULL packet FFmpeg should return delayed frames and
             * then AVERROR_EOF.  Guard against a codec that keeps returning
             * EAGAIN so EOF cannot spin forever. */
            if (++flush_spins > 16) return produced;
            continue;
        }
    }
    return produced;
}

static int decoder_seek(MediaDecoder *d, double seconds) {
    DecoderPriv *p = (DecoderPriv *)d->priv;
    if (seconds < 0) seconds = 0;
    int64_t ts = (int64_t)(seconds * AV_TIME_BASE);
    if (av_seek_frame(p->fmt, -1, ts, AVSEEK_FLAG_BACKWARD) < 0) return -1;
    avcodec_flush_buffers(p->ctx);
    if (p->swr) { swr_close(p->swr); swr_init(p->swr); }
    av_frame_unref(p->frame);
    av_packet_unref(p->pkt);
    free(p->pending);
    p->pending = NULL;
    p->pending_frames = p->pending_pos = 0;
    p->flush_sent = 0;
    p->flush_done = 0;
    p->pkt_pending = 0;
    p->seek_pending = 1;
    p->seek_target = seconds;
    p->next_pts = seconds;
    return 0;
}

static void decoder_close(MediaDecoder *d) {
    if (!d) return;
    DecoderPriv *p = (DecoderPriv *)d->priv;
    if (p) {
        free(p->pending);
        av_frame_free(&p->frame);
        av_packet_free(&p->pkt);
        swr_free(&p->swr);
        avcodec_free_context(&p->ctx);
        avformat_close_input(&p->fmt);
        free(p);
    }
    free(d);
}

MediaDecoder *media_decode_open(const char *path, double start_seconds) {
    if (!path || !*path) return NULL;
    av_log_set_level(AV_LOG_ERROR);
    DecoderPriv *p = (DecoderPriv *)calloc(1, sizeof(*p));
    if (!p) return NULL;
    if (avformat_open_input(&p->fmt, path, NULL, NULL) < 0) goto fail;
    if (avformat_find_stream_info(p->fmt, NULL) < 0) goto fail;
    p->stream_index = av_find_best_stream(p->fmt, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
    if (p->stream_index < 0) goto fail;
    AVStream *st = p->fmt->streams[p->stream_index];
    const AVCodec *codec = avcodec_find_decoder(st->codecpar->codec_id);
    if (!codec) goto fail;
    p->ctx = avcodec_alloc_context3(codec);
    if (!p->ctx) goto fail;
    if (avcodec_parameters_to_context(p->ctx, st->codecpar) < 0) goto fail;
    p->ctx->pkt_timebase = st->time_base;
    if (avcodec_open2(p->ctx, codec, NULL) < 0) goto fail;
    p->pkt = av_packet_alloc();
    p->frame = av_frame_alloc();
    if (!p->pkt || !p->frame) goto fail;

    AVChannelLayout in_layout;
    if (p->ctx->ch_layout.nb_channels > 0 && p->ctx->ch_layout.order != AV_CHANNEL_ORDER_UNSPEC) {
        if (av_channel_layout_copy(&in_layout, &p->ctx->ch_layout) < 0) goto fail;
    } else {
        av_channel_layout_default(&in_layout, p->ctx->ch_layout.nb_channels > 0 ? p->ctx->ch_layout.nb_channels : 2);
    }
    AVChannelLayout out_layout = AV_CHANNEL_LAYOUT_STEREO;
    p->out_bits = decoder_output_bits(p->ctx);
    int ret = swr_alloc_set_opts2(&p->swr, &out_layout, AV_SAMPLE_FMT_S32,
                                  p->ctx->sample_rate, &in_layout,
                                  p->ctx->sample_fmt, p->ctx->sample_rate, 0, NULL);
    av_channel_layout_uninit(&in_layout);
    if (ret < 0 || !p->swr || swr_init(p->swr) < 0) goto fail;

    MediaDecoder *d = (MediaDecoder *)calloc(1, sizeof(*d));
    if (!d) goto fail;
    d->rate = p->ctx->sample_rate;
    d->channels = 2;
    d->bits = p->out_bits;
    d->priv = p;
    d->read = decoder_read;
    d->seek = decoder_seek;
    d->close = decoder_close;
    if (start_seconds > 0 && decoder_seek(d, start_seconds) < 0) {
        decoder_close(d);
        return NULL;
    }
    return d;
fail:
    free(p->pending);
    av_frame_free(&p->frame);
    av_packet_free(&p->pkt);
    swr_free(&p->swr);
    avcodec_free_context(&p->ctx);
    avformat_close_input(&p->fmt);
    free(p);
    return NULL;
}

/* ---- synthetic calibration tone ---------------------------------------- */

#define TONE_TABLE_BITS 12
#define TONE_TABLE_SIZE (1u << TONE_TABLE_BITS)

typedef struct {
    uint32_t phase;
    uint32_t inc;
    int32_t *table;
} TonePriv;

static int tone_read(MediaDecoder *d, int32_t *dst, int max_frames) {
    TonePriv *p = (TonePriv *)d->priv;
    const unsigned shift = 32 - TONE_TABLE_BITS;
    for (int i = 0; i < max_frames; i++) {
        int32_t s = p->table[p->phase >> shift];
        dst[2 * i] = s;
        dst[2 * i + 1] = s;
        p->phase += p->inc;
    }
    return max_frames;
}

static int tone_seek(MediaDecoder *d, double seconds) {
    (void)seconds;
    if (d && d->priv) ((TonePriv *)d->priv)->phase = 0;
    return 0;
}

static void tone_close(MediaDecoder *d) {
    if (!d) return;
    TonePriv *p = (TonePriv *)d->priv;
    if (p) {
        free(p->table);
        free(p);
    }
    free(d);
}

MediaDecoder *media_decode_open_tone(int rate, double freq_hz, double dbfs) {
    if (rate <= 0 || freq_hz <= 0.0) return NULL;
    TonePriv *p = (TonePriv *)calloc(1, sizeof(*p));
    if (!p) return NULL;
    p->table = (int32_t *)calloc(TONE_TABLE_SIZE, sizeof(int32_t));
    if (!p->table) {
        free(p);
        return NULL;
    }
    double amp = pow(10.0, dbfs / 20.0);
    if (amp > 1.0) amp = 1.0;
    if (amp < 0.0) amp = 0.0;
    for (unsigned i = 0; i < TONE_TABLE_SIZE; i++) {
        double v = sin(2.0 * M_PI * (double)i / (double)TONE_TABLE_SIZE);
        p->table[i] = (int32_t)llround(v * amp * 2147483647.0);
    }
    p->inc = (uint32_t)llround(freq_hz / (double)rate * 4294967296.0);

    MediaDecoder *d = (MediaDecoder *)calloc(1, sizeof(*d));
    if (!d) {
        free(p->table);
        free(p);
        return NULL;
    }
    d->rate = rate;
    d->channels = 2;
    /* Keep the normal S16 output ladder; the samples themselves stay at full
     * 32-bit scale like every other decoder. */
    d->bits = 16;
    d->priv = p;
    d->read = tone_read;
    d->seek = tone_seek;
    d->close = tone_close;
    return d;
}
