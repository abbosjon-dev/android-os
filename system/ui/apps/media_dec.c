/* Nur OS — ovoz fayllari dekoderi: minimp3, stb_vorbis (vorbis.c) va o'zimizning WAV o'quvchisi. */
#include <stdlib.h>
#include <string.h>

#define MINIMP3_IMPLEMENTATION
#include "media_dec.h"

int dec_sniff(const unsigned char *b, size_t len) {
    if (!b || len < 12) return MD_NONE;
    if (!memcmp(b, "RIFF", 4) && !memcmp(b + 8, "WAVE", 4)) return MD_WAV;
    if (!memcmp(b, "OggS", 4)) return MD_OGG;
    if (!memcmp(b, "ID3", 3)) return MD_MP3;
    /* MPEG audio kadr sarlavhasi: 11 bit sinxron, layer != 0 */
    for (size_t i = 0; i + 4 < len && i < 4096; i++)
        if (b[i] == 0xFF && (b[i + 1] & 0xE0) == 0xE0 && (b[i + 1] & 0x06) && (b[i + 2] & 0xF0) != 0xF0) return MD_MP3;
    return MD_NONE;
}

static int wav_parse(dec_t *d) {
    const unsigned char *b = d->buf;
    size_t len = d->len, p = 12;
    if (len < 44 || memcmp(b, "RIFF", 4) || memcmp(b + 8, "WAVE", 4)) return -1;
    int have_fmt = 0;
    while (p + 8 <= len) {
        uint32_t cs = (uint32_t)b[p + 4] | (uint32_t)b[p + 5] << 8 | (uint32_t)b[p + 6] << 16 | (uint32_t)b[p + 7] << 24;
        const unsigned char *c = b + p + 8;
        size_t avail = len - p - 8;
        if (!memcmp(b + p, "fmt ", 4) && cs >= 16 && avail >= 16) {
            int tag = c[0] | c[1] << 8;
            d->wch = c[2] | c[3] << 8;
            d->rate = (int)((uint32_t)c[4] | (uint32_t)c[5] << 8 | (uint32_t)c[6] << 16 | (uint32_t)c[7] << 24);
            d->wblock = c[12] | c[13] << 8;
            d->wbits = c[14] | c[15] << 8;
            if (tag == 0xFFFE && cs >= 40 && avail >= 26) tag = c[24] | c[25] << 8;
            d->wfmt = tag;
            have_fmt = 1;
        } else if (!memcmp(b + p, "data", 4) && have_fmt) {
            if (cs > avail) cs = (uint32_t)avail;
            if (d->wch < 1 || d->wch > 8 || d->rate < 8000 || d->rate > 192000) return -1;
            if (!((d->wfmt == 1 && (d->wbits == 8 || d->wbits == 16 || d->wbits == 24 || d->wbits == 32)) ||
                  (d->wfmt == 3 && d->wbits == 32)))
                return -1;
            if (d->wblock != d->wch * d->wbits / 8) return -1;
            d->wd = c;
            d->wframes = cs / (uint32_t)d->wblock;
            d->total = d->wframes;
            d->ch = d->wch;
            return 0;
        }
        p += 8 + cs + (cs & 1);
    }
    return -1;
}

static int wav_sample(const dec_t *d, const unsigned char *s) {
    switch (d->wbits) {
    case 8: return (s[0] - 128) << 8;
    case 16: return (int16_t)(s[0] | s[1] << 8);
    case 24: return (int16_t)(s[1] | s[2] << 8);
    default:
        if (d->wfmt == 3) {
            float f;
            memcpy(&f, s, 4);
            if (!(f == f)) f = 0;
            f = f > 1 ? 1 : f < -1 ? -1 : f;
            return (int)(f * 32767);
        }
        return (int16_t)(s[2] | s[3] << 8);
    }
}

void dec_close(dec_t *d) {
    if (d->type == MD_MP3) mp3dec_ex_close(&d->mp3);
    if (d->ogg) stb_vorbis_close(d->ogg);
    free(d->buf);
    memset(d, 0, sizeof(*d));
}

/* Faylni ochadi (buf egasi — dekoder). Muvaffaqiyat: 0. */
int dec_open_buf(dec_t *d, int type, unsigned char *buf, size_t len) {
    memset(d, 0, sizeof(*d));
    if (type == MD_NONE) type = dec_sniff(buf, len);
    d->buf = buf;
    d->len = len;
    d->type = type;
    if (type == MD_MP3) {
        if (mp3dec_ex_open_buf(&d->mp3, buf, len, MP3D_SEEK_TO_SAMPLE) || !d->mp3.info.channels || !d->mp3.info.hz) {
            mp3dec_ex_close(&d->mp3);
            d->type = MD_NONE;
            free(buf);
            d->buf = NULL;
            return -1;
        }
        d->rate = d->mp3.info.hz;
        d->ch = d->mp3.info.channels;
        d->total = (long long)(d->mp3.samples / (uint64_t)d->ch);
    } else if (type == MD_OGG) {
        int err = 0;
        d->ogg = len < 0x7fffffff ? stb_vorbis_open_memory(buf, (int)len, &err, NULL) : NULL;
        if (!d->ogg) { free(buf); d->buf = NULL; d->type = MD_NONE; return -1; }
        stb_vorbis_info in = stb_vorbis_get_info(d->ogg);
        d->rate = (int)in.sample_rate;
        d->ch = in.channels;
        d->total = stb_vorbis_stream_length_in_samples(d->ogg);
        if (d->rate < 8000 || d->rate > 192000 || d->ch < 1) { dec_close(d); return -1; }
    } else if (type == MD_WAV) {
        if (wav_parse(d) < 0) { free(buf); d->buf = NULL; d->type = MD_NONE; return -1; }
    } else {
        free(buf);
        d->buf = NULL;
        return -1;
    }
    if (d->rate < 8000 || d->rate > 192000) { dec_close(d); return -1; }
    return 0;
}

/* Stereo int16 kadrlar (frames tagacha); 0 — oxiri. */
int dec_read(dec_t *d, int16_t *lr, int frames) {
    int got = 0;
    if (d->type == MD_MP3) {
        mp3d_sample_t tmp[4096 * 2];
        if (frames > 4096) frames = 4096;
        int ch = d->ch > 2 ? 2 : d->ch;
        size_t n = mp3dec_ex_read(&d->mp3, tmp, (size_t)frames * (size_t)ch);
        got = (int)(n / (size_t)ch);
        for (int i = got - 1; i >= 0; i--) {
            int16_t l = tmp[i * ch], r = ch > 1 ? tmp[i * ch + 1] : l;
            lr[2 * i] = l;
            lr[2 * i + 1] = r;
        }
    } else if (d->type == MD_OGG) {
        got = stb_vorbis_get_samples_short_interleaved(d->ogg, 2, lr, frames * 2);
    } else if (d->type == MD_WAV) {
        long long left = d->wframes - d->pos;
        got = left < frames ? (int)left : frames;
        for (int i = 0; i < got; i++) {
            const unsigned char *s = d->wd + (size_t)(d->pos + i) * (size_t)d->wblock;
            int l = wav_sample(d, s), r = d->wch > 1 ? wav_sample(d, s + d->wbits / 8) : l;
            lr[2 * i] = (int16_t)l;
            lr[2 * i + 1] = (int16_t)r;
        }
    }
    if (got < 0) got = 0;
    d->pos += got;
    return got;
}

void dec_seek(dec_t *d, long long f) {
    if (f < 0) f = 0;
    if (d->total > 0 && f > d->total) f = d->total;
    if (d->type == MD_MP3) mp3dec_ex_seek(&d->mp3, (uint64_t)f * (uint64_t)d->ch);
    else if (d->type == MD_OGG) stb_vorbis_seek(d->ogg, (unsigned)f);
    d->pos = f;
}

