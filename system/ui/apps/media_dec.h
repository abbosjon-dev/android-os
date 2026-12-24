/* Nur OS — ovoz fayllari dekoderi (MP3, OGG Vorbis, WAV), xotiradagi buferdan.
 * Musiqa ilovasi va brauzer (<audio>) ishlatadi. Bir dec_t bitta oqimdan foydalaniladi. */
#ifndef NUR_MEDIA_DEC_H
#define NUR_MEDIA_DEC_H

#include <stddef.h>
#include <stdint.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wtype-limits"
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#define MINIMP3_NO_STDIO
#include "../../../third_party/minimp3/minimp3_ex.h"
#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_PUSHDATA_API
#define STB_VORBIS_HEADER_ONLY
#include "../../../third_party/stb/stb_vorbis.c" /* amalga oshirish: vorbis.c */
#pragma GCC diagnostic pop

enum { MD_NONE, MD_MP3, MD_OGG, MD_WAV };

typedef struct {
    int type, rate, ch;
    unsigned char *buf;
    size_t len;
    mp3dec_ex_t mp3;
    stb_vorbis *ogg;
    /* WAV */
    const unsigned char *wd;
    int wfmt, wbits, wch, wblock;
    long long wframes;
    long long total, pos; /* kadrlar */
} dec_t;

/* Fayl turini mazmunidan aniqlaydi (ID3/MPEG sinxron so'zi, OggS, RIFF/WAVE). MD_NONE — noma'lum. */
int  dec_sniff(const unsigned char *b, size_t len);
/* Ochadi; buf (malloc) egasi — dekoder, xato bo'lsa ham ozod qilinadi. type = MD_NONE — dec_sniff. 0 — muvaffaqiyat. */
int  dec_open_buf(dec_t *d, int type, unsigned char *buf, size_t len);
/* Stereo int16 kadrlar (frames tagacha); 0 — oxiri. */
int  dec_read(dec_t *d, int16_t *lr, int frames);
void dec_seek(dec_t *d, long long frame);
void dec_close(dec_t *d);

#endif
