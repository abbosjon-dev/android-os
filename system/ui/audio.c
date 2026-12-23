/* Nur OS — ovoz: ilova tomonidagi halqa bufer va shell'dagi mikser (audio.h). */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include <sound/asound.h>

#include "audio.h"

#define MASK (AUDIO_RING_FRAMES - 1)

/* ================= Ilova tomoni ================= */

static audio_ring_t *ring;

void audio_attach(audio_ring_t *r) {
    ring = r;
    if (ring && (ring->rate < 8000 || ring->rate > 192000)) ring->rate = 44100;
    if (ring && ring->volume == 0) ring->volume = 1000;
}

int audio_available(void) { return ring != NULL; }

void audio_set_rate(int rate) {
    if (!ring || rate < 8000 || rate > 192000) return;
    ring->rate = (uint32_t)rate;
}

void audio_set_volume(int v) {
    if (!ring) return;
    ring->volume = (uint32_t)(v < 0 ? 0 : v > 1000 ? 1000 : v);
}

int audio_queued(void) {
    if (!ring) return 0;
    uint32_t q = __atomic_load_n(&ring->wpos, __ATOMIC_ACQUIRE) - __atomic_load_n(&ring->rpos, __ATOMIC_ACQUIRE);
    return q > AUDIO_RING_FRAMES ? AUDIO_RING_FRAMES : (int)q;
}

int audio_space(void) { return ring ? AUDIO_RING_FRAMES - audio_queued() : 0; }

int audio_write(const int16_t *lr, int frames) {
    if (!ring || frames <= 0) return 0;
    int sp = audio_space();
    if (frames > sp) frames = sp;
    uint32_t w = ring->wpos;
    for (int i = 0; i < frames; i++) {
        uint32_t k = (w + (uint32_t)i) & MASK;
        ring->data[2 * k] = lr[2 * i];
        ring->data[2 * k + 1] = lr[2 * i + 1];
    }
    __atomic_store_n(&ring->wpos, w + (uint32_t)frames, __ATOMIC_RELEASE);
    return frames;
}

void audio_flush(void) {
    if (!ring) return;
    /* mikser rpos'ni o'zi oldinga suradi; wpos'ni orqaga qaytarib bo'lmaydi (poyga),
     * shuning uchun "flush" — wpos = rpos (mikser keyingi o'qishda bo'sh ko'radi). */
    __atomic_store_n(&ring->wpos, __atomic_load_n(&ring->rpos, __ATOMIC_ACQUIRE), __ATOMIC_RELEASE);
}

/* ================= Shell tomoni: mikser ================= */

#define MAXR 40
#define PERIOD 960 /* 20 ms @ 48 kHz */

typedef struct {
    audio_ring_t *r;
    double frac;        /* qayta namunalash: manba ichidagi kasr pozitsiya */
} stream_t;

static pthread_mutex_t mmu = PTHREAD_MUTEX_INITIALIZER;
static stream_t streams[MAXR];
static int nstreams;
static volatile int master = 70, active_flag;
static int dev_fd = -1, dev_rate = AUDIO_RATE;
static FILE *wav;
static long wav_frames;
static const char *dev_name = "yo'q";

/* Tizim ovozi: alohida kichik bufer (shell o'zi to'ldiradi) */
static int16_t chime_buf[48000 * 2];
static int chime_len, chime_pos;

void mixer_set_master(int p) { master = p < 0 ? 0 : p > 100 ? 100 : p; }
int mixer_active(void) { return active_flag; }
const char *mixer_device(void) { return dev_name; }

void mixer_add(audio_ring_t *r) {
    pthread_mutex_lock(&mmu);
    if (nstreams < MAXR) {
        memset(&streams[nstreams], 0, sizeof(stream_t));
        streams[nstreams++].r = r;
    }
    pthread_mutex_unlock(&mmu);
}

void mixer_remove(audio_ring_t *r) {
    pthread_mutex_lock(&mmu);
    for (int i = 0; i < nstreams; i++)
        if (streams[i].r == r) { streams[i] = streams[--nstreams]; break; }
    pthread_mutex_unlock(&mmu);
}

void mixer_chime(int kind) {
    /* Bildirishnoma: ikki notali qo'ng'iroqcha (A5 → E6); bosish: qisqa "tik" */
    int n = kind ? 1600 : 48000 * 6 / 10;
    pthread_mutex_lock(&mmu);
    for (int i = 0; i < n; i++) {
        float t = (float)i / 48000.0f, v;
        if (kind) v = sinf(2 * (float)M_PI * 2000.0f * t) * expf(-t * 400) * 0.25f;
        else {
            v = (sinf(2 * (float)M_PI * 880.0f * t) + 0.25f * sinf(4 * (float)M_PI * 880.0f * t)) *
                (1 - expf(-t * 400)) * expf(-t * 14.0f) * 0.2f;
            float t2 = t - 0.13f;
            if (t2 > 0)
                v += (sinf(2 * (float)M_PI * 1318.5f * t2) + 0.25f * sinf(4 * (float)M_PI * 1318.5f * t2)) *
                     (1 - expf(-t2 * 400)) * expf(-t2 * 7.0f) * 0.2f;
        }
        int16_t s = (int16_t)(v * 32767);
        chime_buf[2 * i] = chime_buf[2 * i + 1] = s;
    }
    chime_len = n;
    chime_pos = 0;
    pthread_mutex_unlock(&mmu);
}

static void mix_period(int16_t *out, int frames) {
    static int32_t acc[PERIOD * 2];
    memset(acc, 0, sizeof(int32_t) * 2 * (size_t)frames);
    int any = 0;
    pthread_mutex_lock(&mmu);
    for (int s = 0; s < nstreams; s++) {
        stream_t *st = &streams[s];
        audio_ring_t *r = st->r;
        uint32_t rp = __atomic_load_n(&r->rpos, __ATOMIC_ACQUIRE);
        uint32_t wp = __atomic_load_n(&r->wpos, __ATOMIC_ACQUIRE);
        uint32_t avail = wp - rp;
        if (avail == 0 || avail > AUDIO_RING_FRAMES) {
            if (avail > AUDIO_RING_FRAMES) __atomic_store_n(&r->rpos, wp, __ATOMIC_RELEASE); /* buzuq — tiklaymiz */
            continue;
        }
        uint32_t rate = r->rate;
        if (rate < 8000 || rate > 192000) rate = 44100;
        int vol = (int)(r->volume > 1000 ? 1000 : r->volume);
        double step = (double)rate / dev_rate, pos = st->frac;
        uint32_t used = 0;
        int i;
        for (i = 0; i < frames; i++) {
            uint32_t ip = (uint32_t)pos;
            if (ip >= avail) break; /* oxirgi kadr: keyingisi yo'q — interpolyatsiyasiz (c = b) */
            double f = pos - ip;
            const int16_t *b = &r->data[2 * ((rp + ip) & MASK)];
            const int16_t *c = (ip + 1 < avail) ? &r->data[2 * ((rp + ip + 1) & MASK)] : b;
            for (int ch = 0; ch < 2; ch++) {
                double v = rate == (uint32_t)dev_rate ? b[ch] : b[ch] + (c[ch] - b[ch]) * f;
                acc[2 * i + ch] += (int32_t)(v * vol / 1000);
            }
            pos += step;
        }
        if (i > 0) any = 1;
        used = (uint32_t)pos;
        if (used > avail) used = avail;
        st->frac = pos - used;
        __atomic_store_n(&r->rpos, rp + used, __ATOMIC_RELEASE);
        r->played += (uint32_t)i;
    }
    if (chime_pos < chime_len) {
        any = 1;
        for (int i = 0; i < frames && chime_pos < chime_len; i++, chime_pos++)
            for (int ch = 0; ch < 2; ch++) acc[2 * i + ch] += chime_buf[2 * chime_pos + ch];
    }
    pthread_mutex_unlock(&mmu);
    active_flag = any;
    /* Balandlik: idrok chiziqli bo'lishi uchun kvadratik egri chiziq */
    int m = master;
    int g = m * m; /* 0..10000 */
    for (int i = 0; i < 2 * frames; i++) {
        int64_t v = (int64_t)acc[i] * g / 10000;
        out[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
    }
}

/* ---- ALSA: hw_params qo'lda ---- */
static struct snd_mask *hp_mask(struct snd_pcm_hw_params *p, int n) {
    return &p->masks[n - SNDRV_PCM_HW_PARAM_FIRST_MASK];
}
static struct snd_interval *hp_iv(struct snd_pcm_hw_params *p, int n) {
    return &p->intervals[n - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL];
}
static void hp_any(struct snd_pcm_hw_params *p) {
    memset(p, 0, sizeof(*p));
    for (int n = SNDRV_PCM_HW_PARAM_FIRST_MASK; n <= SNDRV_PCM_HW_PARAM_LAST_MASK; n++)
        memset(hp_mask(p, n)->bits, 0xff, sizeof(hp_mask(p, n)->bits));
    for (int n = SNDRV_PCM_HW_PARAM_FIRST_INTERVAL; n <= SNDRV_PCM_HW_PARAM_LAST_INTERVAL; n++) {
        hp_iv(p, n)->min = 0;
        hp_iv(p, n)->max = ~0u;
    }
    p->rmask = ~0u;
    p->info = ~0u;
}
static void hp_set_mask(struct snd_pcm_hw_params *p, int n, unsigned v) {
    struct snd_mask *m = hp_mask(p, n);
    memset(m->bits, 0, sizeof(m->bits));
    m->bits[v >> 5] = 1u << (v & 31);
}
static void hp_set_iv(struct snd_pcm_hw_params *p, int n, unsigned lo, unsigned hi) {
    struct snd_interval *i = hp_iv(p, n);
    i->min = lo;
    i->max = hi;
    i->integer = 1;
}

static int alsa_open(int rate) {
    int fd = open("/dev/snd/pcmC0D0p", O_RDWR | O_CLOEXEC);
    if (fd < 0) return -1;
    struct snd_pcm_hw_params p;
    hp_any(&p);
    hp_set_mask(&p, SNDRV_PCM_HW_PARAM_ACCESS, SNDRV_PCM_ACCESS_RW_INTERLEAVED);
    hp_set_mask(&p, SNDRV_PCM_HW_PARAM_FORMAT, SNDRV_PCM_FORMAT_S16_LE);
    hp_set_mask(&p, SNDRV_PCM_HW_PARAM_SUBFORMAT, SNDRV_PCM_SUBFORMAT_STD);
    hp_set_iv(&p, SNDRV_PCM_HW_PARAM_CHANNELS, 2, 2);
    hp_set_iv(&p, SNDRV_PCM_HW_PARAM_RATE, (unsigned)rate, (unsigned)rate);
    hp_set_iv(&p, SNDRV_PCM_HW_PARAM_PERIOD_SIZE, PERIOD, PERIOD);
    hp_set_iv(&p, SNDRV_PCM_HW_PARAM_PERIODS, 4, 8);
    if (ioctl(fd, SNDRV_PCM_IOCTL_HW_PARAMS, &p) < 0) {
        /* davr o'lchamini yadroga qoldiramiz */
        hp_any(&p);
        hp_set_mask(&p, SNDRV_PCM_HW_PARAM_ACCESS, SNDRV_PCM_ACCESS_RW_INTERLEAVED);
        hp_set_mask(&p, SNDRV_PCM_HW_PARAM_FORMAT, SNDRV_PCM_FORMAT_S16_LE);
        hp_set_mask(&p, SNDRV_PCM_HW_PARAM_SUBFORMAT, SNDRV_PCM_SUBFORMAT_STD);
        hp_set_iv(&p, SNDRV_PCM_HW_PARAM_CHANNELS, 2, 2);
        hp_set_iv(&p, SNDRV_PCM_HW_PARAM_RATE, (unsigned)rate, (unsigned)rate);
        if (ioctl(fd, SNDRV_PCM_IOCTL_HW_PARAMS, &p) < 0) { close(fd); return -1; }
    }
    if (ioctl(fd, SNDRV_PCM_IOCTL_PREPARE) < 0) { close(fd); return -1; }
    fprintf(stderr, "audio: virtio-sound %d Hz, davr %u, bufer %u kadr\n", rate,
            hp_iv(&p, SNDRV_PCM_HW_PARAM_PERIOD_SIZE)->min, hp_iv(&p, SNDRV_PCM_HW_PARAM_BUFFER_SIZE)->min);
    return fd;
}

static void wav_header(FILE *f, long frames) {
    uint32_t data = (uint32_t)(frames * 4), riff = 36 + data, sr = AUDIO_RATE, br = AUDIO_RATE * 4, fmt = 16;
    uint16_t pcm = 1, ch = 2, ba = 4, bits = 16;
    fseek(f, 0, SEEK_SET);
    fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f);
    fwrite(&fmt, 4, 1, f); fwrite(&pcm, 2, 1, f); fwrite(&ch, 2, 1, f); fwrite(&sr, 4, 1, f);
    fwrite(&br, 4, 1, f); fwrite(&ba, 2, 1, f); fwrite(&bits, 2, 1, f);
    fwrite("data", 1, 4, f); fwrite(&data, 4, 1, f);
    fseek(f, 0, SEEK_END);
}

static double mono_now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

static void *mixer_thread(void *arg) {
    (void)arg;
    static int16_t out[PERIOD * 2];
    double next = mono_now();
    for (;;) {
        mix_period(out, PERIOD);
        if (dev_fd >= 0) {
            int off = 0;
            while (off < PERIOD) {
                struct snd_xferi x = { .buf = out + 2 * off, .frames = (snd_pcm_uframes_t)(PERIOD - off) };
                if (ioctl(dev_fd, SNDRV_PCM_IOCTL_WRITEI_FRAMES, &x) < 0) {
                    if (errno == EINTR) continue;
                    if (errno == EPIPE || errno == ESTRPIPE || errno == EBADFD) { /* bufer bo'shab qoldi */
                        ioctl(dev_fd, SNDRV_PCM_IOCTL_PREPARE);
                        continue;
                    }
                    fprintf(stderr, "audio: yozib bo'lmadi: %s — ovozsiz rejim\n", strerror(errno));
                    close(dev_fd);
                    dev_fd = -1;
                    dev_name = "yo'q";
                    break;
                }
                off += (int)x.result;
            }
            if (dev_fd >= 0) continue;
            next = mono_now();
        }
        if (wav && active_flag) {
            fwrite(out, 4, PERIOD, wav);
            wav_frames += PERIOD;
            if (wav_frames % (PERIOD * 25) == 0) { wav_header(wav, wav_frames); fflush(wav); }
        }
        /* Qurilma yo'q: real vaqt bo'yicha yuramiz (ilovalar vaqtni to'g'ri ko'rishi uchun) */
        next += (double)PERIOD / AUDIO_RATE;
        double d = next - mono_now();
        if (d > 0) usleep((useconds_t)(d * 1e6));
        else if (d < -0.5) next = mono_now();
    }
    return NULL;
}

int mixer_start(void) {
    static int started;
    if (started) return 0;
    started = 1;
    const char *w = getenv("NUR_AUDIO_WAV");
    if (w && *w) {
        wav = fopen(w, "w+b");
        if (wav) { wav_header(wav, 0); dev_name = "wav"; }
    } else {
        for (int tries = 0; tries < 2 && dev_fd < 0; tries++) {
            dev_rate = tries ? 44100 : AUDIO_RATE;
            dev_fd = alsa_open(dev_rate);
        }
        if (dev_fd >= 0) dev_name = "virtio";
        else dev_rate = AUDIO_RATE;
    }
    pthread_t t;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    int r = pthread_create(&t, &at, mixer_thread, NULL);
    pthread_attr_destroy(&at);
    return r == 0 ? 0 : -1;
}
