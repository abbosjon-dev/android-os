/* Nur OS — Musiqa: umumiy xotiradagi (va /system/media dagi) MP3, OGG Vorbis va WAV fayllarni
 * ijro etadi.
 *
 * Dekoderlar: minimp3 (CC0), stb_vorbis (ochiq), WAV — o'zimiz. Ovoz shell mikseriga runtime
 * orqali boradi (app_t.audio, audio.h): ilova yopilganda ham musiqa yangrayveradi.
 * Fayllar fon oqimida qidiriladi; teglar: ID3v2 (sarlavha, ijrochi, albom, muqova rasmi) va
 * Vorbis izohlari.
 */
#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "../audio.h"
#include "../image.h"
#include "../notify.h"
#include "../prefs.h"
#include "../ui.h"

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
#define MINIMP3_IMPLEMENTATION
#define MINIMP3_NO_STDIO
#include "../../../third_party/minimp3/minimp3_ex.h"
#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_PUSHDATA_API
#define STB_VORBIS_HEADER_ONLY
#include "../../../third_party/stb/stb_vorbis.c" /* amalga oshirish: vorbis.c */
#pragma GCC diagnostic pop

#define MAX_TRACKS 1000
#define MAX_FILE (96 << 20)

static double now_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

/* ================= Fayllar va teglar ================= */

enum { T_NONE, T_MP3, T_OGG, T_WAV };

typedef struct {
    char path[320];
    char title[96], artist[96], album[96];
    int type;
    volatile int dur;  /* soniya; -1 — hali noma'lum */
    uint32_t hash;
} track_t;

static unsigned char *read_file(const char *path, size_t *len, size_t max) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return NULL;
    struct stat st;
    if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 || (size_t)st.st_size > MAX_FILE) {
        close(fd);
        return NULL;
    }
    size_t want = (size_t)st.st_size < max ? (size_t)st.st_size : max;
    unsigned char *b = malloc(want + 16);
    size_t got = 0;
    while (b && got < want) {
        ssize_t n = read(fd, b + got, want - got);
        if (n <= 0) break;
        got += (size_t)n;
    }
    close(fd);
    if (!b || got == 0) { free(b); return NULL; }
    memset(b + got, 0, 16);
    *len = got;
    return b;
}

static int type_of(const char *name) {
    const char *e = strrchr(name, '.');
    if (!e) return T_NONE;
    if (!strcasecmp(e, ".mp3")) return T_MP3;
    if (!strcasecmp(e, ".ogg") || !strcasecmp(e, ".oga")) return T_OGG;
    if (!strcasecmp(e, ".wav")) return T_WAV;
    return T_NONE;
}

static uint32_t fnv(const char *s) {
    uint32_t h = 2166136261u;
    while (*s) h = (h ^ (unsigned char)*s++) * 16777619u;
    return h;
}

/* UTF-8 ga: enc 0 — Latin-1, 1 — UTF-16 (BOM), 2 — UTF-16BE, 3 — UTF-8 */
static void id3_text(const unsigned char *p, int n, int enc, char *out, int cap) {
    int o = 0;
    if (enc == 0) {
        for (int i = 0; i < n && p[i] && o < cap - 3; i++) {
            unsigned c = p[i];
            if (c < 0x80) out[o++] = (char)c;
            else { out[o++] = (char)(0xC0 | (c >> 6)); out[o++] = (char)(0x80 | (c & 63)); }
        }
    } else if (enc == 3) {
        for (int i = 0; i < n && p[i] && o < cap - 1; i++) out[o++] = (char)p[i];
    } else {
        int be = enc == 2, i = 0;
        if (enc == 1 && n >= 2) {
            if (p[0] == 0xFE && p[1] == 0xFF) { be = 1; i = 2; }
            else if (p[0] == 0xFF && p[1] == 0xFE) { be = 0; i = 2; }
        }
        for (; i + 1 < n && o < cap - 5; i += 2) {
            unsigned c = be ? (unsigned)(p[i] << 8 | p[i + 1]) : (unsigned)(p[i + 1] << 8 | p[i]);
            if (!c) break;
            if (c >= 0xD800 && c < 0xDC00 && i + 3 < n) {
                unsigned d = be ? (unsigned)(p[i + 2] << 8 | p[i + 3]) : (unsigned)(p[i + 3] << 8 | p[i + 2]);
                if (d >= 0xDC00 && d < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (d - 0xDC00); i += 2; }
            }
            if (c < 0x80) out[o++] = (char)c;
            else if (c < 0x800) { out[o++] = (char)(0xC0 | (c >> 6)); out[o++] = (char)(0x80 | (c & 63)); }
            else if (c < 0x10000) {
                out[o++] = (char)(0xE0 | (c >> 12)); out[o++] = (char)(0x80 | ((c >> 6) & 63)); out[o++] = (char)(0x80 | (c & 63));
            } else {
                out[o++] = (char)(0xF0 | (c >> 18)); out[o++] = (char)(0x80 | ((c >> 12) & 63));
                out[o++] = (char)(0x80 | ((c >> 6) & 63)); out[o++] = (char)(0x80 | (c & 63));
            }
        }
    }
    out[o] = 0;
    /* boshidagi/oxiridagi bo'shliqlar */
    while (o > 0 && (out[o - 1] == ' ' || out[o - 1] == '\n')) out[--o] = 0;
}

/* ID3v2.3/2.4: TIT2/TPE1/TALB; APIC bo'lsa — rasm ma'lumoti (art, art_len). */
static void parse_id3(const unsigned char *b, size_t len, track_t *t, const unsigned char **art, size_t *art_len) {
    if (art) *art = NULL;
    if (len < 10 || memcmp(b, "ID3", 3) || (b[3] != 3 && b[3] != 4)) return;
    int ver = b[3], flags = b[5];
    size_t size = (size_t)(b[6] & 127) << 21 | (size_t)(b[7] & 127) << 14 | (size_t)(b[8] & 127) << 7 | (b[9] & 127);
    if (flags & 0x80) return; /* sinxronlashtirilmagan teg — o'tkazamiz */
    size_t end = 10 + size < len ? 10 + size : len, p = 10;
    if (flags & 0x40 && p + 4 <= end) { /* kengaytirilgan sarlavha */
        size_t es = ver == 4 ? ((size_t)(b[p] & 127) << 21 | (size_t)(b[p + 1] & 127) << 14 | (size_t)(b[p + 2] & 127) << 7 | (b[p + 3] & 127))
                             : ((size_t)b[p] << 24 | (size_t)b[p + 1] << 16 | (size_t)b[p + 2] << 8 | b[p + 3]) + 4;
        p += es;
    }
    while (p + 10 <= end && b[p]) {
        const unsigned char *f = b + p;
        size_t fs = ver == 4 ? ((size_t)(f[4] & 127) << 21 | (size_t)(f[5] & 127) << 14 | (size_t)(f[6] & 127) << 7 | (f[7] & 127))
                             : ((size_t)f[4] << 24 | (size_t)f[5] << 16 | (size_t)f[6] << 8 | f[7]);
        if (fs == 0 || fs > end - p - 10) break;
        const unsigned char *d = f + 10;
        int fflags = f[9];
        if (!(fflags & 0x0F)) { /* siqilgan/shifrlangan freymlar emas */
            if (!memcmp(f, "TIT2", 4)) id3_text(d + 1, (int)fs - 1, d[0], t->title, sizeof(t->title));
            else if (!memcmp(f, "TPE1", 4)) id3_text(d + 1, (int)fs - 1, d[0], t->artist, sizeof(t->artist));
            else if (!memcmp(f, "TALB", 4)) id3_text(d + 1, (int)fs - 1, d[0], t->album, sizeof(t->album));
            else if (!memcmp(f, "APIC", 4) && art && !*art && fs > 4) {
                size_t q = 1, enc = d[0];
                while (q < fs && d[q]) q++;            /* MIME */
                q += 2;                                 /* 0 va rasm turi */
                if (enc == 1 || enc == 2) {             /* tavsif: UTF-16 — ikki nol bilan tugaydi */
                    while (q + 1 < fs && (d[q] || d[q + 1])) q += 2;
                    q += 2;
                } else {
                    while (q < fs && d[q]) q++;
                    q++;
                }
                if (q < fs) { *art = d + q; *art_len = fs - q; }
            }
        }
        p += 10 + fs;
    }
}

static void vorbis_tags(stb_vorbis *v, track_t *t) {
    stb_vorbis_comment c = stb_vorbis_get_comment(v);
    for (int i = 0; i < c.comment_list_length; i++) {
        const char *s = c.comment_list[i];
        if (!s) continue;
        char *dst = NULL;
        int cap = 0;
        const char *val = NULL;
        if (!strncasecmp(s, "TITLE=", 6)) { dst = t->title; cap = sizeof(t->title); val = s + 6; }
        else if (!strncasecmp(s, "ARTIST=", 7)) { dst = t->artist; cap = sizeof(t->artist); val = s + 7; }
        else if (!strncasecmp(s, "ALBUM=", 6)) { dst = t->album; cap = sizeof(t->album); val = s + 6; }
        if (dst) snprintf(dst, (size_t)cap, "%s", val);
    }
}

/* ================= Dekoder ================= */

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

static void dec_close(dec_t *d) {
    if (d->type == T_MP3) mp3dec_ex_close(&d->mp3);
    if (d->ogg) stb_vorbis_close(d->ogg);
    free(d->buf);
    memset(d, 0, sizeof(*d));
}

/* Faylni ochadi (buf egasi — dekoder). Muvaffaqiyat: 0. */
static int dec_open_buf(dec_t *d, int type, unsigned char *buf, size_t len) {
    memset(d, 0, sizeof(*d));
    d->buf = buf;
    d->len = len;
    d->type = type;
    if (type == T_MP3) {
        if (mp3dec_ex_open_buf(&d->mp3, buf, len, MP3D_SEEK_TO_SAMPLE) || !d->mp3.info.channels || !d->mp3.info.hz) {
            mp3dec_ex_close(&d->mp3);
            d->type = T_NONE;
            free(buf);
            d->buf = NULL;
            return -1;
        }
        d->rate = d->mp3.info.hz;
        d->ch = d->mp3.info.channels;
        d->total = (long long)(d->mp3.samples / (uint64_t)d->ch);
    } else if (type == T_OGG) {
        int err = 0;
        d->ogg = len < 0x7fffffff ? stb_vorbis_open_memory(buf, (int)len, &err, NULL) : NULL;
        if (!d->ogg) { free(buf); d->buf = NULL; d->type = T_NONE; return -1; }
        stb_vorbis_info in = stb_vorbis_get_info(d->ogg);
        d->rate = (int)in.sample_rate;
        d->ch = in.channels;
        d->total = stb_vorbis_stream_length_in_samples(d->ogg);
        if (d->rate < 8000 || d->rate > 192000 || d->ch < 1) { dec_close(d); return -1; }
    } else if (type == T_WAV) {
        if (wav_parse(d) < 0) { free(buf); d->buf = NULL; d->type = T_NONE; return -1; }
    } else {
        free(buf);
        d->buf = NULL;
        return -1;
    }
    if (d->rate < 8000 || d->rate > 192000) { dec_close(d); return -1; }
    return 0;
}

/* Stereo int16 kadrlar (frames tagacha); 0 — oxiri. */
static int dec_read(dec_t *d, int16_t *lr, int frames) {
    int got = 0;
    if (d->type == T_MP3) {
        static mp3d_sample_t tmp[4096 * 2];
        if (frames > 4096) frames = 4096;
        int ch = d->ch > 2 ? 2 : d->ch;
        size_t n = mp3dec_ex_read(&d->mp3, tmp, (size_t)frames * (size_t)ch);
        got = (int)(n / (size_t)ch);
        for (int i = got - 1; i >= 0; i--) {
            int16_t l = tmp[i * ch], r = ch > 1 ? tmp[i * ch + 1] : l;
            lr[2 * i] = l;
            lr[2 * i + 1] = r;
        }
    } else if (d->type == T_OGG) {
        got = stb_vorbis_get_samples_short_interleaved(d->ogg, 2, lr, frames * 2);
    } else if (d->type == T_WAV) {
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

static void dec_seek(dec_t *d, long long f) {
    if (f < 0) f = 0;
    if (d->total > 0 && f > d->total) f = d->total;
    if (d->type == T_MP3) mp3dec_ex_seek(&d->mp3, (uint64_t)f * (uint64_t)d->ch);
    else if (d->type == T_OGG) stb_vorbis_seek(d->ogg, (unsigned)f);
    d->pos = f;
}

/* ================= Kutubxona (fon oqimida qidirish) ================= */

static track_t *tracks;          /* asosiy oqim ko'radigan ro'yxat */
static int ntracks;
static pthread_mutex_t lib_mu = PTHREAD_MUTEX_INITIALIZER;
static track_t *scan_res;        /* tayyor natija (asosiy oqim oladi) */
static int scan_n, scan_ready, scanning;
static pthread_t scan_th;
static int scan_started;

static void scan_dir(const char *dir, int depth, track_t *out, int *n) {
    if (depth > 6 || *n >= MAX_TRACKS) return;
    DIR *dp = opendir(dir);
    if (!dp) return;
    struct dirent *e;
    while ((e = readdir(dp)) && *n < MAX_TRACKS) {
        if (e->d_name[0] == '.') continue;
        char p[320];
        if (snprintf(p, sizeof(p), "%s/%s", dir, e->d_name) >= (int)sizeof(p)) continue;
        struct stat st;
        if (stat(p, &st) < 0) continue;
        if (S_ISDIR(st.st_mode)) { scan_dir(p, depth + 1, out, n); continue; }
        int ty = type_of(e->d_name);
        if (!ty || !S_ISREG(st.st_mode)) continue;
        track_t *t = &out[(*n)++];
        memset(t, 0, sizeof(*t));
        snprintf(t->path, sizeof(t->path), "%s", p);
        t->type = ty;
        t->dur = -1;
    }
    closedir(dp);
}

static void fill_tags(track_t *t) {
    size_t len = 0;
    unsigned char *b = read_file(t->path, &len, t->type == T_MP3 ? 512 << 10 : 256 << 10);
    if (b) {
        if (t->type == T_MP3) parse_id3(b, len, t, NULL, NULL);
        else if (t->type == T_OGG) {
            int err = 0;
            /* izohlar sarlavha paketlarida — fayl boshi yetarli */
            stb_vorbis *v = stb_vorbis_open_memory(b, (int)len, &err, NULL);
            if (v) { vorbis_tags(v, t); stb_vorbis_close(v); }
        }
        free(b);
    }
    if (!t->title[0]) { /* fayl nomi: kengaytmasiz, "_" → bo'shliq */
        const char *s = strrchr(t->path, '/');
        snprintf(t->title, sizeof(t->title), "%s", s ? s + 1 : t->path);
        char *e = strrchr(t->title, '.');
        if (e) *e = 0;
        for (char *q = t->title; *q; q++)
            if (*q == '_') *q = ' ';
    }
    t->hash = fnv(t->title);
}

static int track_cmp(const void *a, const void *b) {
    const track_t *x = a, *y = b;
    return strcasecmp(x->title, y->title);
}

static long long file_duration(const track_t *t) {
    size_t len = 0;
    unsigned char *b = read_file(t->path, &len, MAX_FILE);
    if (!b) return 0;
    dec_t d;
    if (dec_open_buf(&d, t->type, b, len) < 0) return 0;
    long long s = d.rate ? d.total / d.rate : 0;
    if (d.total > 0 && s == 0) s = 1;
    dec_close(&d);
    return s;
}

static void *scan_main(void *arg) {
    (void)arg;
    track_t *out = calloc(MAX_TRACKS, sizeof(track_t));
    int n = 0;
    if (out) {
        char root[256];
        media_dir(root, sizeof(root));
        scan_dir(root, 0, out, &n);
        scan_dir("/system/media", 0, out, &n);
        const char *extra = getenv("NUR_MUSIC_DIR"); /* sinov uchun */
        if (extra) scan_dir(extra, 0, out, &n);
        for (int i = 0; i < n; i++) fill_tags(&out[i]);
        qsort(out, (size_t)n, sizeof(track_t), track_cmp);
    }
    pthread_mutex_lock(&lib_mu);
    scan_res = out;
    scan_n = n;
    scan_ready = 1;
    pthread_mutex_unlock(&lib_mu);
    /* davomiylik: alohida (to'liq dekoder ochish kerak) — natija joyida yangilanadi */
    for (int i = 0; out && i < n; i++) {
        long long s = file_duration(&out[i]);
        out[i].dur = (int)(s > 0 ? s : 0);
    }
    __atomic_store_n(&scanning, 0, __ATOMIC_RELEASE);
    return NULL;
}

static void start_scan(void) {
    if (__atomic_load_n(&scanning, __ATOMIC_ACQUIRE)) return;
    if (scan_started) pthread_join(scan_th, NULL);
    scanning = 1;
    scan_started = 1;
    if (pthread_create(&scan_th, NULL, scan_main, NULL) != 0) { scanning = 0; scan_started = 0; }
}

/* ================= Ijro ================= */

static dec_t dec;
static int cur = -1;             /* tracks ichidagi indeks */
static char cur_path[320];
static track_t cur_info;
static volatile int playing;
static int pending_rate;          /* yangi chastota: eski namunalar tugagach qo'llanadi */
static int ending;                /* ro'yxat tugadi: buferdagi oxirgi namunalar yangramoqda */
static int shuffle, repeat;       /* repeat: 0 — yo'q, 1 — hammasi, 2 — bittasi */
static int *order, norder, opos;  /* ijro tartibi (aralash) */
static uint32_t *art;             /* joriy qo'shiq muqovasi */
static int art_w, art_h;
static double last_change;

static void build_order(int first) {
    free(order);
    norder = ntracks;
    order = malloc(sizeof(int) * (size_t)(norder ? norder : 1));
    if (!order) { norder = 0; return; }
    for (int i = 0; i < norder; i++) order[i] = i;
    if (shuffle) {
        for (int i = norder - 1; i > 0; i--) {
            int j = rand() % (i + 1), t = order[i];
            order[i] = order[j];
            order[j] = t;
        }
        for (int i = 0; i < norder; i++)
            if (order[i] == first) { order[i] = order[0]; order[0] = first; break; }
    }
    opos = 0;
    for (int i = 0; i < norder; i++)
        if (order[i] == first) opos = i;
}

static void load_art(const unsigned char *b, size_t len) {
    free(art);
    art = NULL;
    if (!b || !len || len > (8u << 20)) return;
    int w, h, ow, oh;
    art = image_decode(b, len, 1024, 1024 * 1024, &w, &h, &ow, &oh);
    if (art) { art_w = w; art_h = h; }
}

/* Qo'shiqni ochadi; user=1 — darhol (bufer tozalanadi), 0 — avtomatik keyingisiga o'tish. */
static int load_track(int idx, int user) {
    if (idx < 0 || idx >= ntracks) return -1;
    ending = 0;
    track_t *t = &tracks[idx];
    size_t len = 0;
    unsigned char *b = read_file(t->path, &len, MAX_FILE);
    dec_t nd;
    if (!b || dec_open_buf(&nd, t->type, b, len) < 0) {
        notify_post("Musiqa", "Faylni oʻqib boʻlmadi");
        return -1;
    }
    dec_close(&dec);
    dec = nd;
    cur = idx;
    cur_info = *t;
    snprintf(cur_path, sizeof(cur_path), "%s", t->path);
    if (dec.rate && t->dur < 0) t->dur = (int)(dec.total / dec.rate);
    const unsigned char *ap = NULL;
    size_t al = 0;
    if (t->type == T_MP3) parse_id3(dec.buf, dec.len, &cur_info, &ap, &al);
    load_art(ap, al);
    if (user) {
        audio_flush();
        audio_set_rate(dec.rate);
        pending_rate = 0;
    } else pending_rate = dec.rate;
    last_change = now_s();
    return 0;
}

static long long heard_frames(void) {
    long long f = dec.pos - audio_queued();
    return f < 0 ? 0 : f;
}

static void play_index(int idx) {
    build_order(idx);
    if (load_track(idx, 1) == 0) playing = 1;
}

static void set_paused(int p) {
    if (!dec.type) return;
    if (ending) { /* tugash arafasida: pauza — to'xtatish, ijro — boshidan */
        ending = 0;
        audio_flush();
        dec_seek(&dec, 0);
        playing = !p;
        return;
    }
    if (p && playing) {
        long long h = heard_frames();
        playing = 0;
        audio_flush();
        dec_seek(&dec, h);
    } else if (!p) playing = 1;
}

static void seek_to(double frac) {
    if (!dec.type || dec.total <= 0) return;
    ending = 0;
    if (frac < 0) frac = 0;
    if (frac > 1) frac = 1;
    audio_flush();
    dec_seek(&dec, (long long)(frac * (double)dec.total));
}

/* Keyingi/oldingi: dir = +1 / -1; auto — qo'shiq tugadi. 0 — ro'yxat tugadi. */
static int step_track(int dir, int automatic) {
    if (!norder) return 0;
    if (automatic && repeat == 2) { dec_seek(&dec, 0); return 1; }
    for (int tries = 0; tries < norder; tries++) {
        opos += dir;
        if (opos >= norder) {
            if (automatic && repeat == 0) { opos = norder - 1; return 0; }
            opos = 0;
        }
        if (opos < 0) opos = norder - 1;
        if (load_track(order[opos], !automatic) == 0) return 1;
    }
    return 0;
}

/* Shell'ga holatni bildirish (panel va qulf ekrani); force=0 — ko'pi bilan sekundiga 2 marta. */
static void publish(int force) {
    static double last;
    static int last_state = -1, last_cur = -2;
    double t = now_s();
    int state = !dec.type ? MEDIA_NONE : playing ? MEDIA_PLAYING : MEDIA_PAUSED;
    if (!force && state == last_state && cur == last_cur && t - last < 0.5) return;
    last = t;
    last_state = state;
    last_cur = cur;
    int pm = dec.total > 0 ? (int)(1000.0 * (double)heard_frames() / (double)dec.total) : 0;
    ui_media_publish(cur_info.title, cur_info.artist, state, pm);
}

static int audio_cb(int16_t *lr, int frames) {
    if (!playing || !dec.type) return 0;
    if (ending) {
        if (audio_queued() > 0) return 0; /* oxirgi soniyalar hali chiqmoqda — "o'ynayapti" holatida qolamiz */
        ending = 0;
        playing = 0;
        dec_seek(&dec, 0);
        publish(1);
        return 0;
    }
    if (pending_rate) {
        if (audio_queued() > 0) return 0; /* eski qo'shiq oxiri hali yangramoqda */
        audio_set_rate(pending_rate);
        pending_rate = 0;
    }
    int n = dec_read(&dec, lr, frames);
    if (n > 0) return n;
    if (!step_track(1, 1)) { ending = 1; return 0; }
    publish(1);
    if (pending_rate) return 0;
    return dec_read(&dec, lr, frames);
}

static int audio_fill(int16_t *lr, int frames) {
    int n = audio_cb(lr, frames);
    publish(0);
    return n;
}

static void media_cmd(int cmd) {
    if (!dec.type) return;
    if (cmd == MEDIA_CMD_TOGGLE) set_paused(playing);
    else if (cmd == MEDIA_CMD_NEXT) { if (step_track(1, 0)) playing = 1; }
    else if (cmd == MEDIA_CMD_PREV) {
        if (heard_frames() > (long long)dec.rate * 3) { audio_flush(); dec_seek(&dec, 0); }
        else if (step_track(-1, 0)) playing = 1;
    }
    publish(1);
}

/* ================= Chizish ================= */

static int view;                  /* 0 — ro'yxat, 1 — hozir yangramoqda */
static scroll_t sc;
static rect_t last_c;
static int press_row = -1, press_x, press_y;
static int drag_seek = -1;        /* -1 yo'q, aks holda 0..1000 */
static int drag_vol = -1;
static double last_draw;

static void fit_text(font_weight_t f, int size, const char *s, int maxw, char *out, int cap) {
    snprintf(out, (size_t)cap, "%s", s);
    if (text_width(f, size, out) <= maxw) return;
    int n = (int)strlen(out);
    while (n > 0) {
        n--;
        while (n > 0 && (out[n] & 0xC0) == 0x80) n--;
        snprintf(out + n, (size_t)(cap - n), "…");
        if (text_width(f, size, out) <= maxw) return;
    }
}

static void fmt_time(int s, char *b, int cap) {
    if (s < 0) { snprintf(b, (size_t)cap, "–:––"); return; }
    if (s >= 3600) snprintf(b, (size_t)cap, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
    else snprintf(b, (size_t)cap, "%d:%02d", s / 60, s % 60);
}

#define fill_tri ui_fill_tri
static void icon_play(surface_t *s, float cx, float cy, float r, uint32_t c) { ui_media_icon(s, 0, cx, cy, r, c); }
static void icon_pause(surface_t *s, float cx, float cy, float r, uint32_t c) { ui_media_icon(s, 1, cx, cy, r, c); }
static void icon_skip(surface_t *s, float cx, float cy, float r, int dir, uint32_t c) { ui_media_icon(s, dir > 0 ? 2 : 3, cx, cy, r, c); }
static void icon_shuffle(surface_t *s, float cx, float cy, float r, uint32_t c) {
    float w = DP(3.2f);
    gfx_line(s, cx - r, cy - r * 0.5f, cx - r * 0.3f, cy - r * 0.5f, w, c);
    gfx_line(s, cx - r * 0.3f, cy - r * 0.5f, cx + r * 0.3f, cy + r * 0.5f, w, c);
    gfx_line(s, cx + r * 0.3f, cy + r * 0.5f, cx + r * 0.9f, cy + r * 0.5f, w, c);
    gfx_line(s, cx - r, cy + r * 0.5f, cx - r * 0.3f, cy + r * 0.5f, w, c);
    gfx_line(s, cx - r * 0.3f, cy + r * 0.5f, cx + r * 0.3f, cy - r * 0.5f, w, c);
    gfx_line(s, cx + r * 0.3f, cy - r * 0.5f, cx + r * 0.9f, cy - r * 0.5f, w, c);
    for (int k = -1; k <= 1; k += 2) {
        gfx_line(s, cx + r * 0.6f, cy + k * r * 0.5f - r * 0.28f, cx + r * 0.95f, cy + k * r * 0.5f, w, c);
        gfx_line(s, cx + r * 0.6f, cy + k * r * 0.5f + r * 0.28f, cx + r * 0.95f, cy + k * r * 0.5f, w, c);
    }
}
static void icon_repeat(surface_t *s, float cx, float cy, float r, int one, uint32_t c, uint32_t bg) {
    float w = DP(3.2f);
    gfx_stroke_rrect(s, rect_make((int)(cx - r), (int)(cy - r * 0.55f), (int)(2 * r), (int)(r * 1.1f)), (int)(r * 0.4f), (int)w, c);
    gfx_fill_rect(s, rect_make((int)(cx + r * 0.1f), (int)(cy - r * 0.55f - w), (int)(r * 0.3f), (int)(w * 2 + 1)), bg);
    gfx_line(s, cx + r * 0.1f, cy - r * 0.55f - r * 0.25f, cx + r * 0.4f, cy - r * 0.55f, w, c);
    gfx_line(s, cx + r * 0.1f, cy - r * 0.55f + r * 0.25f, cx + r * 0.4f, cy - r * 0.55f, w, c);
    if (one) {
        gfx_fill_circle(s, cx, cy, r * 0.36f, c);
        text_draw_in(s, FONT_SEMIBOLD, (int)(r * 0.5f), rect_make((int)(cx - r * 0.4f), (int)(cy - r * 0.4f), (int)(r * 0.8f), (int)(r * 0.8f)), ALIGN_CENTER, bg, "1");
    }
}
static void icon_speaker(surface_t *s, float cx, float cy, float r, int waves, uint32_t c) {
    gfx_fill_rect(s, rect_make((int)(cx - r * 0.9f), (int)(cy - r * 0.3f), (int)(r * 0.5f), (int)(r * 0.6f)), c);
    fill_tri(s, cx - r * 0.5f, cy - r * 0.3f, cx + r * 0.1f, cy - r * 0.8f, cx + r * 0.1f, cy + r * 0.8f, c);
    gfx_fill_rect(s, rect_make((int)(cx - r * 0.5f), (int)(cy - r * 0.3f), (int)(r * 0.6f), (int)(r * 0.6f)), c);
    for (int k = 1; k <= waves; k++) {
        float R = r * (0.25f + 0.35f * k);
        for (int i = 0; i < 6; i++) {
            float a0 = -0.8f + 1.6f * i / 6, a1 = -0.8f + 1.6f * (i + 1) / 6;
            gfx_line(s, cx + r * 0.1f + cosf(a0) * R, cy + sinf(a0) * R, cx + r * 0.1f + cosf(a1) * R, cy + sinf(a1) * R, DP(2.5f), c);
        }
    }
}

static const uint32_t palette[][2] = {
    { RGB(255, 120, 90), RGB(220, 50, 120) },  { RGB(90, 140, 255), RGB(120, 60, 220) },
    { RGB(40, 200, 160), RGB(20, 120, 200) },  { RGB(255, 190, 60), RGB(240, 100, 60) },
    { RGB(180, 90, 240), RGB(90, 40, 160) },   { RGB(60, 190, 240), RGB(40, 200, 140) },
    { RGB(250, 110, 160), RGB(150, 70, 230) }, { RGB(120, 130, 150), RGB(50, 60, 80) },
};

/* Muqova: rasm (bo'lsa) yoki gradient + nota. */
static void draw_cover(surface_t *s, rect_t r, int radius, uint32_t hash, int use_art) {
    if (use_art && art) {
        static uint32_t *cache;
        static int cw, ch;
        static const uint32_t *csrc;
        if (cw != r.w || ch != r.h || csrc != art) {
            free(cache);
            /* kvadratga kesib masshtablash */
            int side = art_w < art_h ? art_w : art_h;
            uint32_t *sq = malloc(sizeof(uint32_t) * (size_t)side * (size_t)side);
            cache = NULL;
            if (sq) {
                int ox = (art_w - side) / 2, oy = (art_h - side) / 2;
                for (int y = 0; y < side; y++) memcpy(sq + (size_t)y * side, art + (size_t)(y + oy) * art_w + ox, sizeof(uint32_t) * (size_t)side);
                cache = image_scale(sq, side, side, r.w, r.h);
                free(sq);
            }
            if (cache) { /* yumaloq burchaklar: alfa niqobi */
                for (int y = 0; y < r.h; y++)
                    for (int x = 0; x < r.w; x++) {
                        float dx = 0, dy = 0;
                        if (x < radius) dx = radius - x - 0.5f;
                        else if (x >= r.w - radius) dx = x - (r.w - radius) + 0.5f;
                        if (y < radius) dy = radius - y - 0.5f;
                        else if (y >= r.h - radius) dy = y - (r.h - radius) + 0.5f;
                        float d = sqrtf(dx * dx + dy * dy) - radius;
                        uint32_t a = (dx > 0 && dy > 0) ? (d >= 0.5f ? 0 : d <= -0.5f ? 255 : (uint32_t)((0.5f - d) * 255)) : 255;
                        uint32_t *p = &cache[(size_t)y * r.w + x];
                        *p = (*p & 0xFFFFFF) | a << 24;
                    }
            }
            cw = r.w; ch = r.h; csrc = art;
        }
        if (cache) { gfx_blit_alpha(s, r.x, r.y, r.w, r.h, cache, r.w, 254); return; }
    }
    const uint32_t *p = palette[hash % (sizeof(palette) / sizeof(palette[0]))];
    gfx_rrect_vgradient(s, r, radius, p[0], p[1]);
    float cx = r.x + r.w * 0.47f, cy = r.y + r.h * 0.5f, u = r.w / 100.0f;
    uint32_t c = color_mix(p[0], RGB(255, 255, 255), 235);
    gfx_fill_circle(s, cx - 14 * u, cy + 16 * u, 9 * u, c);
    gfx_fill_circle(s, cx + 16 * u, cy + 10 * u, 9 * u, c);
    gfx_line(s, cx - 6.5f * u, cy + 16 * u, cx - 6.5f * u, cy - 20 * u, 4 * u, c);
    gfx_line(s, cx + 23.5f * u, cy + 10 * u, cx + 23.5f * u, cy - 26 * u, 4 * u, c);
    gfx_line(s, cx - 6.5f * u, cy - 20 * u, cx + 23.5f * u, cy - 26 * u, 8 * u, c);
}

static int mini_h(void) { return DP(120); }
static rect_t mini_rect(rect_t c) { return rect_make(c.x + DP(16), c.y + c.h - mini_h(), c.w - DP(32), mini_h() - DP(12)); }
static rect_t list_rect(rect_t c) {
    rect_t r = rect_make(c.x, c.y + DP(150), c.w, c.h - DP(150));
    if (cur >= 0) r.h -= mini_h();
    return r;
}
#define ROW_H DP(100)

static double cur_frac(void) {
    if (!dec.type || dec.total <= 0) return 0;
    if (drag_seek >= 0) return drag_seek / 1000.0;
    double f = (double)heard_frames() / (double)dec.total;
    return f > 1 ? 1 : f;
}
static int cur_sec(void) { return dec.rate ? (int)(cur_frac() * (double)dec.total / dec.rate) : 0; }
static int cur_dur(void) { return dec.rate ? (int)(dec.total / dec.rate) : 0; }

static void draw_eq(surface_t *s, float x, float y, float h, uint32_t c) {
    double t = now_s();
    for (int i = 0; i < 3; i++) {
        float k = playing ? 0.35f + 0.65f * (float)fabs(sin(t * (5.0 + i * 1.7) + i)) : 0.3f;
        int bh = (int)(h * k);
        gfx_fill_rrect(s, rect_make((int)(x + i * DP(9)), (int)(y + h - bh), DP(6), bh), DP(2), c);
    }
}

static void draw_list(surface_t *s, rect_t c) {
    rect_t b = ui_header(s, c, "Musiqa");
    char sub[64];
    pthread_mutex_lock(&lib_mu);
    int busy = scanning && !scan_ready && !ntracks;
    pthread_mutex_unlock(&lib_mu);
    if (busy) snprintf(sub, sizeof(sub), "Qidirilmoqda…");
    else snprintf(sub, sizeof(sub), "%d ta qoʻshiq", ntracks);
    text_draw(s, FONT_REGULAR, DP(26), c.x + DP(34), b.y - DP(20), theme.text2, sub);
    rect_t L = list_rect(c);
    if (!ntracks && !busy) {
        text_draw_in(s, FONT_SEMIBOLD, DP(30), rect_make(L.x, L.y + DP(160), L.w, DP(44)), ALIGN_CENTER, theme.text, "Qoʻshiqlar topilmadi");
        text_draw_in(s, FONT_REGULAR, DP(24), rect_make(L.x + DP(40), L.y + DP(210), L.w - DP(80), DP(36)), ALIGN_CENTER, theme.text2,
                     "MP3, OGG yoki WAV fayllarni Fayllar");
        text_draw_in(s, FONT_REGULAR, DP(24), rect_make(L.x + DP(40), L.y + DP(244), L.w - DP(80), DP(36)), ALIGN_CENTER, theme.text2,
                     "ilovasi orqali Musiqa papkasiga qoʻying");
        return;
    }
    gfx_set_clip(s, rect_intersect(L, c));
    int first = (int)(sc.offset / ROW_H);
    if (first < 0) first = 0;
    for (int i = first; i < ntracks; i++) {
        int y = L.y + i * ROW_H - (int)sc.offset;
        if (y > L.y + L.h) break;
        track_t *t = &tracks[i];
        rect_t row = rect_make(L.x, y, L.w, ROW_H);
        if (press_row == i && ptr.down) gfx_fill_rect(s, row, theme.surface2);
        int is_cur = cur == i;
        rect_t cv = rect_make(L.x + DP(32), y + DP(14), DP(72), DP(72));
        draw_cover(s, cv, DP(14), t->hash, 0);
        if (is_cur) {
            gfx_fill_rrect(s, cv, DP(14), WITH_ALPHA(RGB(0, 0, 0), 90));
            draw_eq(s, cv.x + DP(23), cv.y + DP(22), DP(28), RGB(255, 255, 255));
        }
        int tx = cv.x + cv.w + DP(22), tw = L.w - (tx - L.x) - DP(130);
        char buf[160];
        fit_text(FONT_SEMIBOLD, DP(28), t->title, tw, buf, sizeof(buf));
        text_draw(s, FONT_SEMIBOLD, DP(28), tx, y + DP(16), is_cur ? theme.accent : theme.text, buf);
        const char *sub2 = t->artist[0] ? t->artist : "Nomaʼlum ijrochi";
        fit_text(FONT_REGULAR, DP(24), sub2, tw, buf, sizeof(buf));
        text_draw(s, FONT_REGULAR, DP(24), tx, y + DP(54), theme.text2, buf);
        if (t->dur >= 0) {
            fmt_time(t->dur, buf, sizeof(buf));
            text_draw_in(s, FONT_REGULAR, DP(24), rect_make(L.x + L.w - DP(150), y + DP(30), DP(118), DP(40)), ALIGN_RIGHT, theme.text2, buf);
        }
        gfx_fill_rect(s, rect_make(tx, y + ROW_H - 1, L.x + L.w - tx, 1), theme.divider);
    }
    gfx_set_clip(s, c);
}

static void draw_mini(surface_t *s, rect_t c) {
    if (cur < 0) return;
    rect_t m = mini_rect(c);
    gfx_shadow(s, m, DP(24), DP(16), WITH_ALPHA(RGB(0, 0, 0), theme.dark ? 120 : 40));
    gfx_fill_rrect(s, m, DP(24), theme.surface);
    rect_t cv = rect_make(m.x + DP(14), m.y + DP(14), m.h - DP(28), m.h - DP(28));
    draw_cover(s, cv, DP(12), cur_info.hash, 1);
    int tx = cv.x + cv.w + DP(18), tw = m.x + m.w - tx - DP(170);
    char buf[160];
    fit_text(FONT_SEMIBOLD, DP(27), cur_info.title, tw, buf, sizeof(buf));
    text_draw(s, FONT_SEMIBOLD, DP(27), tx, m.y + DP(18), theme.text, buf);
    fit_text(FONT_REGULAR, DP(23), cur_info.artist[0] ? cur_info.artist : "Nomaʼlum ijrochi", tw, buf, sizeof(buf));
    text_draw(s, FONT_REGULAR, DP(23), tx, m.y + DP(54), theme.text2, buf);
    float pcx = m.x + m.w - DP(126), cy = m.y + m.h / 2.0f;
    gfx_fill_circle(s, pcx, cy, DP(32), theme.accent);
    if (playing) icon_pause(s, pcx, cy, DP(22), theme.on_accent);
    else icon_play(s, pcx + DP(2), cy, DP(22), theme.on_accent);
    icon_skip(s, m.x + m.w - DP(48), cy, DP(20), 1, theme.text);
    /* ingichka jarayon chizig'i */
    rect_t pr = rect_make(m.x + DP(24), m.y + m.h - DP(6), m.w - DP(48), DP(3));
    gfx_fill_rrect(s, pr, DP(1), theme.divider);
    pr.w = (int)(pr.w * cur_frac());
    gfx_fill_rrect(s, pr, DP(1), theme.accent);
}

/* "Hozir yangramoqda" ko'rinishi joylashuvi */
typedef struct { rect_t back, cover, bar, play, prev, next, shuf, rep, vol; } np_t;
static np_t np_layout(rect_t c) {
    np_t L;
    L.back = rect_make(c.x, c.y, DP(110), DP(100));
    int side = c.w - DP(120);
    int maxs = c.h * 46 / 100;
    if (side > maxs) side = maxs;
    L.cover = rect_make(c.x + (c.w - side) / 2, c.y + DP(110), side, side);
    int y = L.cover.y + side + DP(150);
    L.bar = rect_make(c.x + DP(56), y, c.w - DP(112), DP(40));
    int cy = y + DP(150);
    L.play = rect_make(c.x + c.w / 2 - DP(56), cy - DP(56), DP(112), DP(112));
    L.prev = rect_make(c.x + c.w / 2 - DP(200), cy - DP(44), DP(88), DP(88));
    L.next = rect_make(c.x + c.w / 2 + DP(112), cy - DP(44), DP(88), DP(88));
    L.shuf = rect_make(c.x + DP(40), cy - DP(36), DP(72), DP(72));
    L.rep = rect_make(c.x + c.w - DP(112), cy - DP(36), DP(72), DP(72));
    L.vol = rect_make(c.x + DP(110), cy + DP(120), c.w - DP(220), DP(40));
    return L;
}

static void draw_now(surface_t *s, rect_t c) {
    np_t L = np_layout(c);
    /* fon: muqova rangidan yumshoq gradient */
    const uint32_t *p = palette[cur_info.hash % (sizeof(palette) / sizeof(palette[0]))];
    gfx_vgradient(s, c, color_mix(theme.bg, p[0], theme.dark ? 60 : 45), theme.bg);
    float bx = L.back.x + DP(44), by = L.back.y + DP(50);
    gfx_line(s, bx + DP(10), by - DP(16), bx - DP(6), by, DP(4), theme.text);
    gfx_line(s, bx - DP(6), by, bx + DP(10), by + DP(16), DP(4), theme.text);
    text_draw_in(s, FONT_SEMIBOLD, DP(24), rect_make(c.x, c.y + DP(32), c.w, DP(36)), ALIGN_CENTER, theme.text2, "HOZIR YANGRAMOQDA");
    gfx_shadow(s, L.cover, DP(28), DP(40), WITH_ALPHA(RGB(0, 0, 0), theme.dark ? 150 : 70));
    draw_cover(s, L.cover, DP(28), cur_info.hash, 1);
    char buf[200];
    fit_text(FONT_SEMIBOLD, DP(38), cur_info.title, c.w - DP(112), buf, sizeof(buf));
    text_draw_in(s, FONT_SEMIBOLD, DP(38), rect_make(c.x, L.cover.y + L.cover.h + DP(36), c.w, DP(52)), ALIGN_CENTER, theme.text, buf);
    char sub[200];
    snprintf(sub, sizeof(sub), "%s%s%s", cur_info.artist[0] ? cur_info.artist : "Nomaʼlum ijrochi", cur_info.album[0] ? " — " : "", cur_info.album);
    fit_text(FONT_REGULAR, DP(27), sub, c.w - DP(112), buf, sizeof(buf));
    text_draw_in(s, FONT_REGULAR, DP(27), rect_make(c.x, L.cover.y + L.cover.h + DP(92), c.w, DP(40)), ALIGN_CENTER, theme.text2, buf);

    /* jarayon */
    rect_t tr = rect_make(L.bar.x, L.bar.y + L.bar.h / 2 - DP(4), L.bar.w, DP(8));
    gfx_fill_rrect(s, tr, DP(4), WITH_ALPHA(theme.text, 40));
    float f = (float)cur_frac();
    rect_t fr = tr;
    fr.w = (int)(tr.w * f);
    gfx_fill_rrect(s, fr, DP(4), theme.text);
    gfx_fill_circle(s, tr.x + tr.w * f, tr.y + tr.h / 2.0f, drag_seek >= 0 ? DP(14) : DP(10), theme.text);
    char t1[24], t2[32];
    fmt_time(cur_sec(), t1, sizeof(t1));
    int d = cur_dur(), left = d - cur_sec();
    char t3[24];
    fmt_time(left < 0 ? 0 : left, t3, sizeof(t3));
    snprintf(t2, sizeof(t2), "-%s", t3);
    text_draw(s, FONT_REGULAR, DP(22), L.bar.x, L.bar.y + DP(42), theme.text2, t1);
    text_draw_in(s, FONT_REGULAR, DP(22), rect_make(L.bar.x + L.bar.w - DP(200), L.bar.y + DP(42), DP(200), DP(30)), ALIGN_RIGHT, theme.text2, t2);

    /* boshqaruv */
    float pcx = L.play.x + L.play.w / 2.0f, pcy = L.play.y + L.play.h / 2.0f;
    gfx_fill_circle(s, pcx, pcy, L.play.w / 2.0f * (ui_pressed(L.play) ? 0.94f : 1), theme.text);
    if (playing) icon_pause(s, pcx, pcy, DP(34), theme.bg);
    else icon_play(s, pcx + DP(4), pcy, DP(34), theme.bg);
    icon_skip(s, L.prev.x + L.prev.w / 2.0f, L.prev.y + L.prev.h / 2.0f, DP(30), -1, theme.text);
    icon_skip(s, L.next.x + L.next.w / 2.0f, L.next.y + L.next.h / 2.0f, DP(30), 1, theme.text);
    icon_shuffle(s, L.shuf.x + L.shuf.w / 2.0f, L.shuf.y + L.shuf.h / 2.0f, DP(20), shuffle ? theme.accent : WITH_ALPHA(theme.text, 120));
    if (shuffle) gfx_fill_circle(s, L.shuf.x + L.shuf.w / 2.0f, L.shuf.y + L.shuf.h + DP(2), DP(3), theme.accent);
    icon_repeat(s, L.rep.x + L.rep.w / 2.0f, L.rep.y + L.rep.h / 2.0f, DP(20), repeat == 2, repeat ? theme.accent : WITH_ALPHA(theme.text, 120),
                color_mix(theme.bg, p[0], theme.dark ? 20 : 15));
    if (repeat) gfx_fill_circle(s, L.rep.x + L.rep.w / 2.0f, L.rep.y + L.rep.h + DP(2), DP(3), theme.accent);

    /* ovoz balandligi (tizim) */
    int vol = drag_vol >= 0 ? drag_vol : prefs_get_int(PREF_VOLUME, VOLUME_DEFAULT);
    float vy = L.vol.y + L.vol.h / 2.0f;
    icon_speaker(s, L.vol.x - DP(46), vy, DP(16), 0, theme.text2);
    icon_speaker(s, L.vol.x + L.vol.w + DP(34), vy, DP(16), 2, theme.text2);
    rect_t vt = rect_make(L.vol.x, (int)vy - DP(3), L.vol.w, DP(6));
    gfx_fill_rrect(s, vt, DP(3), WITH_ALPHA(theme.text, 40));
    rect_t vf = vt;
    vf.w = vt.w * vol / 100;
    gfx_fill_rrect(s, vf, DP(3), theme.text2);
    gfx_fill_circle(s, vt.x + vf.w, vy, DP(11), theme.text);
}

static void draw(surface_t *s, rect_t c) {
    last_c = c;
    last_draw = now_s();
    gfx_fill_rect(s, c, theme.bg);
    if (view == 1 && cur >= 0) { draw_now(s, c); return; }
    view = 0;
    draw_list(s, c);
    draw_mini(s, c);
}

/* ================= Hodisalar ================= */

static int row_at(rect_t c, int x, int y) {
    rect_t L = list_rect(c);
    if (x < L.x || x >= L.x + L.w || y < L.y || y >= L.y + L.h) return -1;
    int i = (int)((y - L.y + sc.offset) / ROW_H);
    return i >= 0 && i < ntracks ? i : -1;
}

static int frac_x(rect_t r, int x) {
    int v = (int)((x - r.x) * 1000.0 / r.w);
    return v < 0 ? 0 : v > 1000 ? 1000 : v;
}

static void event(const event_t *ev, rect_t c) {
    if (ev->type == EV_KEY_PRESS) {
        if (ev->key == 57 /* KEY_SPACE */) media_cmd(MEDIA_CMD_TOGGLE);
        else if (ev->key == 1 /* KEY_ESC */ || ev->key == 14 /* KEY_BACKSPACE */) view = 0;
        return;
    }
    if (view == 1 && cur >= 0) {
        np_t L = np_layout(c);
        rect_t bar = rect_inset(L.bar, -DP(16)), vol = rect_inset(L.vol, -DP(16));
        if (ev->type == EV_POINTER_DOWN) {
            if (rect_contains(bar, ev->x, ev->y)) drag_seek = frac_x(L.bar, ev->x);
            else if (rect_contains(vol, ev->x, ev->y)) drag_vol = frac_x(L.vol, ev->x) / 10;
        } else if (ev->type == EV_POINTER_MOVE) {
            if (drag_seek >= 0) drag_seek = frac_x(L.bar, ev->x);
            if (drag_vol >= 0) { drag_vol = frac_x(L.vol, ev->x) / 10; prefs_set_local(PREF_VOLUME, drag_vol); }
        } else if (ev->type == EV_POINTER_UP) {
            if (drag_seek >= 0) {
                if (ev->key != PTR_CANCEL) seek_to(drag_seek / 1000.0);
                publish(1);
                drag_seek = -1;
                return;
            }
            if (drag_vol >= 0) {
                ui_set_pref(PREF_VOLUME, drag_vol);
                drag_vol = -1;
                return;
            }
            if (ui_tapped(ev, L.back)) view = 0;
            else if (ui_tapped(ev, L.play)) media_cmd(MEDIA_CMD_TOGGLE);
            else if (ui_tapped(ev, L.next)) media_cmd(MEDIA_CMD_NEXT);
            else if (ui_tapped(ev, L.prev)) media_cmd(MEDIA_CMD_PREV);
            else if (ui_tapped(ev, L.shuf)) {
                shuffle = !shuffle;
                build_order(cur);
            } else if (ui_tapped(ev, L.rep)) repeat = (repeat + 1) % 3;
        }
        return;
    }
    rect_t L = list_rect(c);
    scroll_event(&sc, ev, L);
    if (ev->type == EV_POINTER_DOWN) {
        press_row = row_at(c, ev->x, ev->y);
        press_x = ev->x;
        press_y = ev->y;
    } else if (ev->type == EV_POINTER_MOVE) {
        if (abs(ev->x - press_x) > DP(16) || abs(ev->y - press_y) > DP(16)) press_row = -1;
    } else if (ev->type == EV_POINTER_UP) {
        int i = press_row;
        press_row = -1;
        if (cur >= 0) {
            rect_t m = mini_rect(c);
            float cy = m.y + m.h / 2.0f;
            rect_t pb = rect_make(m.x + m.w - DP(166), (int)cy - DP(40), DP(80), DP(80));
            rect_t nb = rect_make(m.x + m.w - DP(86), (int)cy - DP(40), DP(80), DP(80));
            if (ui_tapped(ev, pb)) { media_cmd(MEDIA_CMD_TOGGLE); return; }
            if (ui_tapped(ev, nb)) { media_cmd(MEDIA_CMD_NEXT); return; }
            if (ui_tapped(ev, m)) { view = 1; return; }
        }
        if (ev->key == PTR_CANCEL || sc.moved || i < 0 || row_at(c, ev->x, ev->y) != i) return;
        if (i == cur) { view = 1; if (!playing) set_paused(0); publish(1); return; }
        play_index(i);
        publish(1);
        view = 1;
    }
}

static int tick(void) {
    int r = 0;
    pthread_mutex_lock(&lib_mu);
    if (scan_ready) {
        /* yangi ro'yxat: joriy qo'shiqni yo'li bo'yicha qayta topamiz */
        track_t *old = tracks;
        tracks = scan_res;
        ntracks = scan_n;
        scan_res = NULL;
        scan_ready = 0;
        free(old); /* yangi qidiruv faqat oldingi oqim tugagach boshlanadi */
        cur = -1;
        for (int i = 0; i < ntracks && cur_path[0]; i++)
            if (!strcmp(tracks[i].path, cur_path)) cur = i;
        build_order(cur >= 0 ? cur : 0);
        r = 1;
    }
    pthread_mutex_unlock(&lib_mu);
    if (view == 0 && scroll_tick(&sc, ntracks * ROW_H + DP(20))) r = 1;
    double t = now_s();
    if ((playing || scanning || drag_seek >= 0) && t - last_draw > (playing ? 0.12 : 0.5)) r = 1;
    static int drawn_state = -1; /* holat fonda (ovoz oqimida) o'zgargan bo'lsa ham qayta chizamiz */
    int st = playing * 2 + (cur >= 0);
    if (st != drawn_state) { drawn_state = st; r = 1; }
    return r;
}

static double last_scan;

static void open_app(void) {
    if (!tracks || (!playing && now_s() - last_scan > 20)) {
        last_scan = now_s();
        start_scan();
    }
    const char *auto_play = getenv("NUR_MUSIC_PLAY"); /* sinov: N-qo'shiqni ijro etish */
    if (auto_play) {
        for (int k = 0; k < 100 && !scan_ready && !tracks; k++) usleep(50000);
        tick();
        int i = atoi(auto_play);
        if (i >= 0 && i < ntracks && cur != i) { play_index(i); publish(1); view = getenv("NUR_MUSIC_VIEW") ? atoi(getenv("NUR_MUSIC_VIEW")) : 1; }
    }
}

static void app_icon(surface_t *s, rect_t r) {
    float u = r.w / 100.0f, cx = r.x + r.w * 0.48f, cy = r.y + r.h * 0.52f;
    uint32_t c = RGB(255, 255, 255);
    gfx_fill_circle(s, cx - 13 * u, cy + 15 * u, 9.5f * u, c);
    gfx_fill_circle(s, cx + 17 * u, cy + 9 * u, 9.5f * u, c);
    gfx_line(s, cx - 4.5f * u, cy + 15 * u, cx - 4.5f * u, cy - 21 * u, 4.5f * u, c);
    gfx_line(s, cx + 25.5f * u, cy + 9 * u, cx + 25.5f * u, cy - 27 * u, 4.5f * u, c);
    gfx_line(s, cx - 4.5f * u, cy - 21 * u, cx + 25.5f * u, cy - 27 * u, 9 * u, c);
}

const app_t app_music = {
    .id = "music", .title = "Musiqa",
    .c1 = RGB(255, 95, 120), .c2 = RGB(200, 40, 90),
    .icon = app_icon, .open = open_app, .draw = draw, .event = event, .tick = tick,
    .perms = PERM_STORAGE,
    .audio = audio_fill,
    .media = media_cmd,
};
