/* Nur OS — gzip/deflate/Brotli ochish (compress.h). */
#include "compress.h"

#include <brotli/decode.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "image.h"

/* stb inflate natija hajmini bilmaydi: buferni ikki baravar oshirib qayta urinamiz (max_out gacha). */
static unsigned char *inflate_grow(const unsigned char *in, size_t len, int raw, size_t max_out, size_t *out_len) {
    size_t cap = len * 4 + 4096;
    if (cap > max_out) cap = max_out;
    for (;;) {
        unsigned char *o = malloc(cap + 1);
        if (!o) return NULL;
        int n = image_inflate_buf(in, len, o, cap, raw);
        if (n >= 0 && (size_t)n < cap) { /* to'liq sig'di */
            o[n] = 0;
            *out_len = (size_t)n;
            return o;
        }
        free(o);
        if (cap >= max_out) return NULL; /* juda katta yoki buzilgan */
        cap = cap * 2 > max_out ? max_out : cap * 2;
        if (n < 0 && cap > len * 1100 + 65536) return NULL; /* deflate 1032:1 dan ko'p siqmaydi — buzilgan */
    }
}

unsigned char *z_gunzip(const unsigned char *in, size_t len, size_t max_out, size_t *out_len) {
    /* RFC 1952: 1f 8b 08 FLG MTIME(4) XFL OS [FEXTRA] [FNAME] [FCOMMENT] [FHCRC] deflate CRC32 ISIZE */
    if (len < 18 || in[0] != 0x1f || in[1] != 0x8b || in[2] != 8) return NULL;
    unsigned flg = in[3];
    size_t p = 10;
    if (flg & 4) {
        if (p + 2 > len) return NULL;
        p += 2 + (size_t)(in[p] | in[p + 1] << 8);
    }
    if (flg & 8) { while (p < len && in[p]) p++; p++; }
    if (flg & 16) { while (p < len && in[p]) p++; p++; }
    if (flg & 2) p += 2;
    if (p + 8 > len) return NULL;
    return inflate_grow(in + p, len - p - 8, 1, max_out, out_len);
}

unsigned char *z_inflate(const unsigned char *in, size_t len, size_t max_out, size_t *out_len) {
    /* "deflate" kodlashi rasmiy ravishda zlib, lekin ba'zi serverlar xom deflate yuboradi */
    int zlib = len >= 2 && (in[0] & 15) == 8 && ((in[0] << 8) | in[1]) % 31 == 0;
    unsigned char *r = inflate_grow(in, len, !zlib, max_out, out_len);
    if (!r && zlib) r = inflate_grow(in, len, 1, max_out, out_len);
    return r;
}

unsigned char *z_brotli(const unsigned char *in, size_t len, size_t max_out, size_t *out_len) {
    BrotliDecoderState *st = BrotliDecoderCreateInstance(NULL, NULL, NULL);
    if (!st) return NULL;
    size_t cap = len * 4 + 4096, used = 0;
    if (cap > max_out) cap = max_out;
    unsigned char *o = malloc(cap + 1);
    const uint8_t *next_in = in;
    size_t avail_in = len;
    BrotliDecoderResult r = BROTLI_DECODER_RESULT_ERROR;
    while (o) {
        uint8_t *next_out = o + used;
        size_t avail_out = cap - used;
        r = BrotliDecoderDecompressStream(st, &avail_in, &next_in, &avail_out, &next_out, NULL);
        used = (size_t)(next_out - o);
        if (r != BROTLI_DECODER_RESULT_NEEDS_MORE_OUTPUT) break;
        if (cap >= max_out) { r = BROTLI_DECODER_RESULT_ERROR; break; }
        size_t ncap = cap * 2 > max_out ? max_out : cap * 2;
        unsigned char *no = realloc(o, ncap + 1);
        if (!no) { r = BROTLI_DECODER_RESULT_ERROR; break; }
        o = no;
        cap = ncap;
    }
    BrotliDecoderDestroyInstance(st);
    if (r != BROTLI_DECODER_RESULT_SUCCESS || !o) { free(o); return NULL; }
    o[used] = 0;
    *out_len = used;
    return o;
}

int z_brotli_exact(const unsigned char *in, size_t len, unsigned char *out, size_t out_len) {
    size_t n = out_len;
    if (BrotliDecoderDecompress(len, in, &n, out) != BROTLI_DECODER_RESULT_SUCCESS) return -1;
    return n == out_len ? 0 : -1;
}
