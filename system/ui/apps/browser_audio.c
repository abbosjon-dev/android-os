/* Nur OS — brauzer: sahifa ovozlari (<audio> va new Audio()). Tavsif: browser_audio.h */
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "../audio.h"
#include "../html.h"
#include "browser_audio.h"
#include "media_dec.h"
#include "webaudio.h"

#define MAX_EL     64
#define MAX_BYTES  (48u << 20)
#define LEAD       14400              /* halqada oldindan turadigan kadrlar (0.3 s): yangi ovoz tez boshlanadi */
#define LEAD_WA    7200               /* Web Audio faol: 0.15 s (parametr o'zgarishlari tez eshitiladi) */
#define CHUNK      1024

const char *const baud_event_names[BE_COUNT] = {
    "loadstart", "loadedmetadata", "canplay", "play", "playing", "pause",
    "ended", "timeupdate", "seeked", "error", "volumechange", "emptied",
};

typedef struct {
    int used;
    const void *owner;
    char *url;
    int gen;                 /* yuklash avlodi: eski yuklash natijasi tashlanadi */
    int state;               /* BA_* */
    float vol;
    dec_t dec;
    int ready;
    /* qayta namunalash: a — oldingi, b — keyingi kadr, t — ular orasidagi joy */
    int16_t a[2], b[2];
    double t;
    double spos;             /* manba kadri (a ning indeksi + t) */
    int16_t buf[CHUNK * 2];
    int bpos, blen;
    int primed;
    int draining;            /* fayl tugadi: oxirgi namunalar eshitilishini kutyapmiz */
    long long end_out;       /* shu chiqish kadrida tugaydi */
    double play_wall;        /* timeupdate oralig'i */
    double seek_to;          /* tayyor bo'lmasdan so'ralgan joy, NAN */
    int events;
    int seq;                 /* baud_last uchun */
    int src_seen;            /* himg src_gen (baud_for) */
    int captured;            /* Web Audio grafiga ulangan (MediaElementSource) */
} el_t;

static el_t els[MAX_EL + 1];
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static void thread_start(void);
static baud_fetch_fn fetch_fn;
static long long out_total;  /* baud_fill yozgan jami kadrlar */
static int seq_ctr;

void baud_init(baud_fetch_fn fetch) { fetch_fn = fetch; }

static double now_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + ts.tv_nsec / 1e9;
}

static el_t *get(int id) { return id > 0 && id <= MAX_EL && els[id].used ? &els[id] : NULL; }

static void reset_resampler(el_t *e) {
    e->t = 0;
    e->bpos = e->blen = 0;
    e->primed = 0;
}

static void dec_to(el_t *e, double frame) {
    if (!e->ready) return;
    if (frame < 0) frame = 0;
    if (e->dec.total > 0 && frame > (double)e->dec.total) frame = (double)e->dec.total;
    dec_seek(&e->dec, (long long)frame);
    e->spos = (double)(long long)frame;
    reset_resampler(e);
}

/* Halqadagi hali eshitilmagan ovozni tashlab, o'ynayotgan elementlarni eshitilgan joyga qaytaradi:
 * pauza, o'tkazish va yangi ovoz darhol eshitiladi. */
static void resync(void) {
    int q = audio_available() ? audio_queued() : 0;
    if (q <= 0) return;
    audio_flush();
    out_total -= q;
    wa_rewind(q);
    for (int i = 1; i <= MAX_EL; i++) {
        el_t *e = &els[i];
        if (!e->used || !e->ready || (e->state & BA_PAUSED)) continue;
        if (e->draining) {
            if (e->end_out > out_total) { /* tugash arafasidagi namunalar qaytadan */
                e->draining = 0;
                dec_to(e, (double)e->dec.total - (double)(e->end_out - out_total) * e->dec.rate / AUDIO_RATE);
            }
            continue;
        }
        dec_to(e, e->spos - (double)q * e->dec.rate / AUDIO_RATE);
    }
}

static double heard_time(const el_t *e) {
    if (!e->ready || e->dec.rate <= 0) return 0;
    double s = e->spos;
    if (e->draining) s = (double)e->dec.total;
    if (!(e->state & BA_PAUSED) && audio_available()) {
        s -= (double)audio_queued() * e->dec.rate / AUDIO_RATE;
        if (e->draining) s += (double)(out_total - e->end_out) * e->dec.rate / AUDIO_RATE;
        if (s > e->spos && !e->draining) s = e->spos;
    }
    if (s < 0) s = 0;
    return s / e->dec.rate;
}

typedef struct { int id, gen; char *url; } job_t;

static void *load_main(void *arg) {
    job_t *j = arg;
    size_t len = 0;
    unsigned char *data = fetch_fn ? fetch_fn(j->url, &len, MAX_BYTES) : NULL;
    dec_t d;
    int ok = data && dec_open_buf(&d, MD_NONE, data, len) == 0; /* data egasi — dekoder */
    pthread_mutex_lock(&mu);
    el_t *e = get(j->id);
    if (e && e->gen == j->gen) {
        if (ok) {
            e->dec = d;
            e->ready = 1;
            ok = 0;
            e->state = (e->state & ~(BA_LOADING | BA_ERROR)) | BA_READY;
            e->events |= BE_META | BE_CANPLAY;
            reset_resampler(e);
            e->spos = 0;
            if (e->seek_to == e->seek_to) { dec_to(e, e->seek_to * e->dec.rate); e->seek_to = NAN; }
            if (!(e->state & BA_PAUSED)) { e->events |= BE_PLAYING; e->play_wall = now_s(); resync(); }
        } else if (!data || !e->ready) {
            e->state = (e->state & ~BA_LOADING) | BA_ERROR | BA_PAUSED;
            e->events |= BE_ERROR;
        }
    }
    pthread_mutex_unlock(&mu);
    if (ok) dec_close(&d);
    free(j->url);
    free(j);
    return NULL;
}

int baud_new(const void *owner) {
    pthread_mutex_lock(&mu);
    int id = 0;
    for (int i = 1; i <= MAX_EL; i++)
        if (!els[i].used) { id = i; break; }
    if (id) {
        el_t *e = &els[id];
        int gen = e->gen;
        memset(e, 0, sizeof(*e));
        e->used = 1;
        e->gen = gen + 1;
        e->owner = owner;
        e->vol = 1;
        e->state = BA_PAUSED;
        e->seek_to = NAN;
        e->src_seen = -1;
    }
    pthread_mutex_unlock(&mu);
    return id;
}

static void unload(el_t *e) {
    if (e->ready) dec_close(&e->dec);
    e->ready = 0;
    e->draining = 0;
    e->gen++;
    reset_resampler(e);
    e->spos = 0;
    e->seek_to = NAN;
}

void baud_src(int id, const char *url) {
    pthread_mutex_lock(&mu);
    el_t *e = get(id);
    if (e) {
        if (!(e->state & BA_PAUSED)) resync();
        unload(e);
        free(e->url);
        e->url = url && *url ? strdup(url) : NULL;
        e->state = (e->state & (BA_LOOP | BA_MUTED)) | BA_PAUSED;
        e->events |= BE_EMPTIED;
        if (e->url) {
            job_t *j = calloc(1, sizeof(*j));
            if (j) {
                j->id = id;
                j->gen = e->gen;
                j->url = strdup(e->url);
                pthread_t th;
                pthread_attr_t at;
                pthread_attr_init(&at);
                pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
                if (j->url && pthread_create(&th, &at, load_main, j) == 0) {
                    e->state |= BA_LOADING;
                    e->events |= BE_LOADSTART;
                } else {
                    free(j->url);
                    free(j);
                    e->state |= BA_ERROR;
                    e->events |= BE_ERROR;
                }
                pthread_attr_destroy(&at);
            }
        }
    }
    pthread_mutex_unlock(&mu);
}

const char *baud_url(int id) {
    el_t *e = get(id);
    return e && e->url ? e->url : "";
}

void baud_play(int id) {
    pthread_mutex_lock(&mu);
    el_t *e = get(id);
    if (e && (e->state & BA_PAUSED) && !(e->state & BA_ERROR)) {
        if ((e->state & BA_ENDED) && e->ready) dec_to(e, 0);
        e->state &= ~(BA_PAUSED | BA_ENDED);
        e->draining = 0;
        e->events |= BE_PLAY;
        e->seq = ++seq_ctr;
        if (e->ready) {
            e->events |= BE_PLAYING;
            e->play_wall = now_s();
            resync();
        }
    }
    pthread_mutex_unlock(&mu);
}

void baud_pause(int id) {
    pthread_mutex_lock(&mu);
    el_t *e = get(id);
    if (e && !(e->state & BA_PAUSED)) {
        if (e->ready) {
            double t = heard_time(e);
            resync();
            dec_to(e, t * e->dec.rate);
        }
        e->state |= BA_PAUSED;
        e->draining = 0;
        e->events |= BE_PAUSE;
    }
    pthread_mutex_unlock(&mu);
}

void baud_seek(int id, double sec) {
    if (!(sec == sec)) return;
    pthread_mutex_lock(&mu);
    el_t *e = get(id);
    if (e) {
        if (sec < 0) sec = 0;
        if (!e->ready) e->seek_to = sec;
        else {
            if (!(e->state & BA_PAUSED)) resync();
            e->draining = 0;
            e->state &= ~BA_ENDED;
            dec_to(e, sec * e->dec.rate);
            e->events |= BE_SEEKED | BE_TIME;
        }
    }
    pthread_mutex_unlock(&mu);
}

double baud_time(int id) {
    pthread_mutex_lock(&mu);
    el_t *e = get(id);
    double t = !e ? 0 : e->ready ? heard_time(e) : e->seek_to == e->seek_to ? e->seek_to : 0;
    pthread_mutex_unlock(&mu);
    return t;
}

double baud_duration(int id) {
    pthread_mutex_lock(&mu);
    el_t *e = get(id);
    double d = e && e->ready && e->dec.rate > 0 && e->dec.total > 0 ? (double)e->dec.total / e->dec.rate : NAN;
    pthread_mutex_unlock(&mu);
    return d;
}

void baud_set_volume(int id, double v) {
    if (!(v == v)) return;
    pthread_mutex_lock(&mu);
    el_t *e = get(id);
    if (e) {
        v = v < 0 ? 0 : v > 1 ? 1 : v;
        if ((float)v != e->vol) { e->vol = (float)v; e->events |= BE_VOLUME; }
    }
    pthread_mutex_unlock(&mu);
}

double baud_volume(int id) {
    el_t *e = get(id);
    return e ? e->vol : 1;
}

void baud_set_flag(int id, int flag, int on) {
    pthread_mutex_lock(&mu);
    el_t *e = get(id);
    if (e && (flag == BA_LOOP || flag == BA_MUTED) && !!(e->state & flag) != !!on) {
        e->state ^= flag;
        if (flag == BA_MUTED) e->events |= BE_VOLUME;
    }
    pthread_mutex_unlock(&mu);
}

int baud_state(int id) {
    pthread_mutex_lock(&mu);
    el_t *e = get(id);
    int s = e ? e->state : BA_PAUSED;
    pthread_mutex_unlock(&mu);
    return s;
}

int baud_take_events(int id) {
    pthread_mutex_lock(&mu);
    el_t *e = get(id);
    int ev = 0;
    if (e) { ev = e->events; e->events = 0; }
    pthread_mutex_unlock(&mu);
    return ev;
}

int baud_poll(void) {
    pthread_mutex_lock(&mu);
    thread_start();
    int any = 0;
    long long heard = out_total - (audio_available() ? audio_queued() : 0);
    wa_poll(audio_available() ? audio_queued() : 0);
    if (wa_active()) any = 1;
    double t = now_s();
    for (int i = 1; i <= MAX_EL; i++) {
        el_t *e = &els[i];
        if (!e->used || (e->state & BA_PAUSED)) continue;
        if (e->draining && heard >= e->end_out) {
            e->draining = 0;
            e->state |= BA_PAUSED | BA_ENDED;
            e->spos = (double)e->dec.total;
            e->events |= BE_TIME | BE_PAUSE | BE_ENDED;
            continue;
        }
        any = 1;
        if (e->ready && t - e->play_wall >= 0.25) { e->play_wall = t; e->events |= BE_TIME; }
    }
    pthread_mutex_unlock(&mu);
    return any;
}

void baud_drop_owner(const void *owner) {
    pthread_mutex_lock(&mu);
    int playing = 0;
    for (int i = 1; i <= MAX_EL; i++)
        if (els[i].used && els[i].owner == owner && !(els[i].state & BA_PAUSED)) playing = 1;
    if (playing) {
        for (int i = 1; i <= MAX_EL; i++) /* boshqalar eshitilgan joyga qaytadi */
            if (els[i].used && els[i].owner == owner) els[i].state |= BA_PAUSED;
        resync();
    }
    for (int i = 1; i <= MAX_EL; i++) {
        el_t *e = &els[i];
        if (!e->used || e->owner != owner) continue;
        unload(e);
        free(e->url);
        e->url = NULL;
        e->used = 0;
    }
    pthread_mutex_unlock(&mu);
}

int baud_playing(const void *owner) {
    pthread_mutex_lock(&mu);
    int r = 0;
    for (int i = 1; i <= MAX_EL; i++)
        if (els[i].used && (!owner || els[i].owner == owner) && !(els[i].state & BA_PAUSED)) r = 1;
    pthread_mutex_unlock(&mu);
    return r;
}

int baud_last(const void *owner) {
    pthread_mutex_lock(&mu);
    int best = 0, bs = 0;
    for (int i = 1; i <= MAX_EL; i++)
        if (els[i].used && (!owner || els[i].owner == owner) && els[i].seq > bs && els[i].ready) { bs = els[i].seq; best = i; }
    pthread_mutex_unlock(&mu);
    return best;
}

void baud_toggle(const void *owner) {
    if (baud_playing(owner)) {
        for (int i = 1; i <= MAX_EL; i++)
            if (els[i].used && (!owner || els[i].owner == owner) && !(els[i].state & BA_PAUSED)) baud_pause(i);
    } else {
        int id = baud_last(owner);
        if (id) baud_play(id);
    }
}

int baud_for(const void *owner, void *himg) {
    himg_t *im = himg;
    if (!im || !(im->audio & HA_AUDIO)) return 0;
    el_t *e = get(im->aid);
    if (!e || e->owner != owner) {
        im->aid = baud_new(owner);
        e = get(im->aid);
        if (!e) { im->aid = 0; return 0; }
    }
    int id = im->aid;
    if (e->src_seen != im->src_gen) {
        int first = e->src_seen < 0;
        e->src_seen = im->src_gen;
        baud_src(id, im->url);
        if (first && (im->audio & HA_AUTOPLAY) && im->url && im->url[0]) baud_play(id);
    }
    if (!!(e->state & BA_LOOP) != !!(im->audio & HA_LOOP)) baud_set_flag(id, BA_LOOP, im->audio & HA_LOOP);
    if (!!(e->state & BA_MUTED) != !!(im->audio & HA_MUTED)) baud_set_flag(id, BA_MUTED, im->audio & HA_MUTED);
    return id;
}

/* Keyingi manba kadri; 0 — fayl tugadi */
static int next_frame(el_t *e, int16_t out[2]) {
    if (e->bpos >= e->blen) {
        e->blen = dec_read(&e->dec, e->buf, CHUNK);
        e->bpos = 0;
        if (e->blen <= 0 && (e->state & BA_LOOP) && e->dec.total > 0) {
            dec_seek(&e->dec, 0);
            e->spos -= (double)e->dec.total;
            if (e->spos < -1) e->spos = -1;
            e->blen = dec_read(&e->dec, e->buf, CHUNK);
        }
        if (e->blen <= 0) { e->blen = 0; return 0; }
    }
    out[0] = e->buf[2 * e->bpos];
    out[1] = e->buf[2 * e->bpos + 1];
    e->bpos++;
    return 1;
}

static void mix_one(el_t *e, int32_t *acc, int frames) {
    float g = (e->state & BA_MUTED) ? 0 : e->vol;
    int gi = (int)(g * 4096 + 0.5f);
    double step = (double)e->dec.rate / AUDIO_RATE;
    if (!e->primed) {
        if (!next_frame(e, e->a)) goto ended;
        if (!next_frame(e, e->b)) { e->b[0] = e->a[0]; e->b[1] = e->a[1]; }
        e->primed = 1;
        e->t = 0;
    }
    for (int i = 0; i < frames; i++) {
        while (e->t >= 1.0) {
            e->t -= 1.0;
            e->spos += 1;
            e->a[0] = e->b[0];
            e->a[1] = e->b[1];
            if (!next_frame(e, e->b)) {
                /* oxirgi kadr: a — oxirgi namuna, keyin tugaydi */
                e->primed = 0;
                if (e->t >= 0) {
                    e->end_out = out_total + i;
                    goto ended_at;
                }
            }
        }
        int l = e->a[0] + (int)((e->b[0] - e->a[0]) * e->t);
        int r = e->a[1] + (int)((e->b[1] - e->a[1]) * e->t);
        acc[2 * i] += l * gi >> 12;
        acc[2 * i + 1] += r * gi >> 12;
        e->t += step;
    }
    return;
ended:
    e->end_out = out_total;
ended_at:
    e->draining = 1;
    if (e->dec.total > 0) e->spos = (double)e->dec.total;
}

/* mu ushlangan holda: halqaga yoziladigan navbatdagi bo'lak */
static int fill_locked(int16_t *lr, int frames) {
    if (__atomic_exchange_n(&wa_need_resync, 0, __ATOMIC_ACQ_REL)) resync();
    int any = 0, wa = wa_active();
    for (int i = 1; i <= MAX_EL; i++)
        if (els[i].used && els[i].ready && !(els[i].state & BA_PAUSED) && !els[i].draining) any = 1;
    int lead = wa ? LEAD_WA : LEAD;
    if ((!any && !wa) || audio_queued() >= lead) return 0;
    audio_set_rate(AUDIO_RATE);
    if (frames > lead - audio_queued()) frames = lead - audio_queued();
    if (frames > 4096) frames = 4096;
    static int32_t acc[4096 * 2];
    memset(acc, 0, sizeof(acc[0]) * (size_t)frames * 2);
    int cap = 0;
    for (int i = 1; i <= MAX_EL; i++) {
        el_t *e = &els[i];
        if (e->used && e->ready && !(e->state & BA_PAUSED) && !e->draining) {
            if (e->captured) cap = 1; /* graf tortadi */
            else mix_one(e, acc, frames);
        }
    }
    if (wa || cap) wa_render(acc, frames);
    for (int i = 0; i < frames * 2; i++) {
        int v = acc[i];
        lr[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
    }
    out_total += frames;
    return frames;
}

/* Alohida jarayonda ovoz o'z oqimida to'ldiriladi: asosiy sikl (JS, maket, canvas) sekinlashsa ham
 * halqa bo'shab qolmaydi. Shell ichidagi rejimda (bitta umumiy halqa) — runtime nasosi orqali. */
extern int nur_app_process;
static int th_on;

static void *audio_thread(void *arg) {
    (void)arg;
    static int16_t buf[4096 * 2];
    for (;;) {
        pthread_mutex_lock(&mu);
        if (audio_available())
            for (int k = 0; k < 8; k++) {
                int want = audio_space();
                if (want < 256) break;
                int n = fill_locked(buf, want > 4096 ? 4096 : want);
                if (n <= 0) break;
                audio_write(buf, n);
            }
        pthread_mutex_unlock(&mu);
        usleep(8000);
    }
    return NULL;
}

static void thread_start(void) {
    if (th_on || !nur_app_process || !audio_available()) return;
    pthread_t t;
    if (pthread_create(&t, NULL, audio_thread, NULL) == 0) { pthread_detach(t); th_on = 1; }
}

int baud_capture(int id) {
    pthread_mutex_lock(&mu);
    el_t *e = get(id);
    int r = 0;
    if (e && !e->captured) { e->captured = 1; r = id; resync(); }
    pthread_mutex_unlock(&mu);
    return r;
}

int baud_pull_locked(int id, int32_t *acc, int frames) {
    el_t *e = get(id);
    if (!e || !e->captured || !e->ready || (e->state & BA_PAUSED) || e->draining) return 0;
    mix_one(e, acc, frames);
    return frames;
}

int baud_fill(int16_t *lr, int frames) {
    if (th_on) return 0; /* o'z oqimi to'ldiradi */
    pthread_mutex_lock(&mu);
    int n = fill_locked(lr, frames);
    pthread_mutex_unlock(&mu);
    return n;
}
