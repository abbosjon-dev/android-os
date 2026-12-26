/* Nur OS — brauzer: Web Audio API (AudioContext grafi). Tavsif: webaudio.h */
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../audio.h"
#include "media_dec.h"
#include "webaudio.h"
#include "browser_audio.h"

#define BLOCK      128
#define MAX_CTX    16
#define MAX_NODES  2048
#define MAX_BUFS   1024
#define MAX_EV     64
#define MAX_IN     MAX_NODES
#define MAX_PIN    16
#define MAX_PARAMS 9
#define MAX_DEPTH  96
#define MAX_BUF_FRAMES (48000LL * 600)          /* bitta bufer: 10 daqiqa */
#define OWNER_BYTES   (192u << 20)              /* bir sahifaning buferlari */
#define TAIL_SEC   3.0                          /* manbalar tugagach kechikish/filtr "dumi" */
#define ANA_RING   32768

int wa_need_resync;
/* Graf ikki oqimdan ishlatiladi: JS (asosiy) va ovoz oqimi (render) — hamma ochiq funksiyalar shu qulf ostida */
static pthread_mutex_t wmu = PTHREAD_MUTEX_INITIALIZER;
#define LOCK() pthread_mutex_lock(&wmu)
#define UNLOCK() pthread_mutex_unlock(&wmu)

/* ---------- AudioBuffer ---------- */
typedef struct {
    int used, gen, refs;
    const void *owner;
    int nch, len;
    double rate;
    float *ch[2];
} buf_t;

static buf_t bufs[MAX_BUFS];
static size_t owner_bytes(const void *o) {
    size_t s = 0;
    for (int i = 0; i < MAX_BUFS; i++)
        if (bufs[i].used && bufs[i].owner == o) s += (size_t)bufs[i].len * (size_t)bufs[i].nch * sizeof(float);
    return s;
}

/* tayyor massivlarni jadvalga oladi (muvaffaqiyatsiz bo'lsa ularni bo'shatadi) */
static int buf_adopt(const void *owner, int nch, long long len, double rate, float *c0, float *c1) {
    int ok = c0 && (nch == 1 || c1) && nch >= 1 && nch <= 2 && len >= 1 && len <= MAX_BUF_FRAMES && rate >= 3000 && rate <= 384000 &&
             owner_bytes(owner) + (size_t)len * (size_t)nch * sizeof(float) <= OWNER_BYTES;
    for (int i = 1; ok && i < MAX_BUFS; i++) {
        buf_t *b = &bufs[i];
        if (b->used) continue;
        int gen = b->gen + 1;
        memset(b, 0, sizeof(*b));
        b->gen = gen & 0xfffff;
        b->ch[0] = c0;
        b->ch[1] = nch > 1 ? c1 : NULL;
        if (nch == 1) free(c1);
        b->used = 1;
        b->refs = 1;
        b->owner = owner;
        b->nch = nch;
        b->len = (int)len;
        b->rate = rate;
        return i | b->gen << 11;
    }
    free(c0);
    free(c1);
    return 0;
}

static int buf_new(const void *owner, int nch, long long len, double rate) {
    if (nch < 1 || nch > 2 || len < 1 || len > MAX_BUF_FRAMES) return 0;
    float *c0 = calloc((size_t)len, sizeof(float)), *c1 = nch > 1 ? calloc((size_t)len, sizeof(float)) : NULL;
    return buf_adopt(owner, nch, len, rate, c0, c1);
}

static buf_t *buf_get(int id) {
    int i = id & 2047;
    if (i <= 0 || i >= MAX_BUFS || !bufs[i].used || bufs[i].gen != (id >> 11)) return NULL;
    return &bufs[i];
}

static void buf_unref(int id) {
    buf_t *b = buf_get(id);
    if (!b || --b->refs > 0) return;
    free(b->ch[0]);
    free(b->ch[1]);
    b->ch[0] = b->ch[1] = NULL;
    b->used = 0;
}

/* ---------- Kontekst va tugunlar ---------- */
enum { N_DEST, N_OSC, N_GAIN, N_BUFSRC, N_CONST, N_PAN, N_BIQUAD, N_DELAY, N_ANALYSER, N_COMP, N_SHAPER, N_MEDIA, N_PANNER, N_COUNT,
       N_LISTENER /* har kontekstda bitta, JS'dan yaratilmaydi */ };
enum { D_LINEAR, D_INVERSE, D_EXPONENTIAL };
enum { S_IDLE, S_SCHED, S_DONE };
enum { EV_SET, EV_LIN, EV_EXP, EV_TARGET };
enum { W_SINE, W_SQUARE, W_SAW, W_TRI, W_CUSTOM };
enum { F_LOWPASS, F_HIGHPASS, F_BANDPASS, F_LOWSHELF, F_HIGHSHELF, F_PEAKING, F_NOTCH, F_ALLPASS };

typedef struct { int type; double t, v, tc, t0; } pev_t;

typedef struct {
    double base, minv, maxv;
    pev_t ev[MAX_EV];
    int nev;
    int in[MAX_PIN];
    int nin;
    float val[BLOCK];
} param_t;

typedef struct {
    int used, gen;
    const void *owner;
    int state;             /* 0 suspended, 1 running, 2 closed */
    int offline;
    double rate;
    long long bclock;      /* keyingi render bloki boshlanadigan kadr */
    long long out;         /* chiqishga berilgan kadrlar */
    float blk[2][BLOCK];
    int bpos;
    int dest;
    int listener;          /* N_LISTENER tuguni: joylashuv, oldinga, tepaga (9 parametr) */
    long long tail_until;
} ctx_t;

typedef struct node {
    int gen, type, ctx;
    int orphan;
    int *in;               /* kirishlar (dinamik) */
    int nin, cap_in;
    param_t *p;            /* np ta (turga qarab ajratiladi) */
    int np;
    unsigned stamp;
    int busy;
    int mono;
    float out[2][BLOCK];
    /* manbalar */
    int st;
    long long start_f, stop_f, finished_at;
    int ended_sent;
    double phase;
    int wave;
    float *table;          /* W_CUSTOM: 2048 namuna */
    int buf;
    double pos, off, dur;
    int begun, loop;
    double loop_s, loop_e;
    double step_last;
    /* biquad */
    int ftype;
    double z1[2], z2[2];
    /* kechikish */
    float *dl[2];
    int dlen, dpos;
    /* analizator */
    float *ring;
    int rpos, fft;
    double smooth, mindb, maxdb;
    float *mag;
    /* kompressor */
    double env, reduction;
    int media;             /* N_MEDIA: brauzer <audio> elementi (baud id) */
    /* 3D panorama */
    int dmodel;
    double ref_d, max_d, rolloff, cone_in, cone_out, cone_gain;
    /* waveshaper */
    float *curve;
    int ncurve;
} node_t;

static ctx_t ctxs[MAX_CTX];
static node_t *nodes[MAX_NODES];
static int node_gens[MAX_NODES];
static unsigned stamp_ctr;

#define ID_IDX(id) ((id) & 4095)
#define ID_GEN(id) ((id) >> 12)

static node_t *node_get(int id) {
    int i = ID_IDX(id);
    if (i <= 0 || i >= MAX_NODES || !nodes[i] || nodes[i]->gen != ID_GEN(id)) return NULL;
    return nodes[i];
}

static ctx_t *ctx_get(int id) {
    int i = id & 63;
    if (i <= 0 || i >= MAX_CTX || !ctxs[i].used || ctxs[i].gen != (id >> 6)) return NULL;
    return &ctxs[i];
}

static int is_source(int t) { return t == N_OSC || t == N_BUFSRC || t == N_CONST; }

static void param_init(param_t *p, double v, double mn, double mx) {
    memset(p, 0, sizeof(*p));
    p->base = v;
    p->minv = mn;
    p->maxv = mx;
}

static int node_new(ctx_t *c, int cid, int type) {
    for (int i = 1; i < MAX_NODES; i++) {
        if (nodes[i]) continue;
        node_t *n = calloc(1, sizeof(*n));
        if (!n) return 0;
        n->p = calloc(type == N_LISTENER ? 9 : type == N_PANNER ? 6 : 5, sizeof(param_t));
        if (!n->p) { free(n); return 0; }
        node_gens[i] = (node_gens[i] + 1) & 0x7ffff;
        n->gen = node_gens[i];
        n->type = type;
        n->ctx = cid;
        n->stamp = 0;
        n->start_f = n->stop_f = -1;
        n->ftype = F_LOWPASS;
        double ny = c->rate / 2;
        switch (type) {
        case N_OSC: n->np = 2; param_init(&n->p[0], 440, -ny, ny); param_init(&n->p[1], 0, -153600, 153600); n->mono = 1; break;
        case N_GAIN: n->np = 1; param_init(&n->p[0], 1, -3.4e38, 3.4e38); break;
        case N_BUFSRC: n->np = 2; param_init(&n->p[0], 1, -3.4e38, 3.4e38); param_init(&n->p[1], 0, -3.4e38, 3.4e38); break;
        case N_CONST: n->np = 1; param_init(&n->p[0], 1, -3.4e38, 3.4e38); n->mono = 1; break;
        case N_PAN: n->np = 1; param_init(&n->p[0], 0, -1, 1); break;
        case N_BIQUAD:
            n->np = 4;
            param_init(&n->p[0], 350, 0, ny);
            param_init(&n->p[1], 1, -3.4e38, 3.4e38);
            param_init(&n->p[2], 0, -3.4e38, 1541);
            param_init(&n->p[3], 0, -153600, 153600);
            break;
        case N_DELAY: n->np = 1; param_init(&n->p[0], 0, 0, 1); break;
        case N_PANNER:
            n->np = 6;
            for (int k = 0; k < 6; k++) param_init(&n->p[k], k == 3 ? 1 : 0, -3.4e38, 3.4e38);
            n->dmodel = D_INVERSE; n->ref_d = 1; n->max_d = 10000; n->rolloff = 1;
            n->cone_in = 360; n->cone_out = 360; n->cone_gain = 0;
            break;
        case N_LISTENER: /* positionXYZ, forwardXYZ (0,0,-1), upXYZ (0,1,0) */
            n->np = 9;
            for (int k = 0; k < 9; k++) param_init(&n->p[k], k == 5 ? -1 : k == 7 ? 1 : 0, -3.4e38, 3.4e38);
            break;
        case N_ANALYSER: n->fft = 2048; n->smooth = 0.8; n->mindb = -100; n->maxdb = -30; break;
        case N_COMP:
            n->np = 5;
            param_init(&n->p[0], -24, -100, 0);
            param_init(&n->p[1], 30, 0, 40);
            param_init(&n->p[2], 12, 1, 20);
            param_init(&n->p[3], 0.003, 0, 1);
            param_init(&n->p[4], 0.25, 0, 1);
            break;
        }
        nodes[i] = n;
        return i | n->gen << 12;
    }
    return 0;
}

static void node_free_idx(int i) {
    node_t *n = nodes[i];
    if (!n) return;
    if (n->buf) buf_unref(n->buf);
    free(n->in);
    free(n->table);
    free(n->dl[0]);
    free(n->dl[1]);
    free(n->ring);
    free(n->mag);
    free(n->curve);
    free(n->p);
    free(n);
    nodes[i] = NULL;
}

/* ---------- AudioParam ---------- */
static double clampd(double v, double a, double b) { return v < a ? a : v > b ? b : v; }

/* t vaqtdagi qiymat (avtomatsiya hodisalari bo'yicha) */
static double param_at(const param_t *p, double t) {
    double pv = p->base, pt = -1e300;
    for (int i = 0; i < p->nev; i++) {
        const pev_t *e = &p->ev[i];
        if (e->type == EV_SET) {
            if (e->t > t) break;
            pv = e->v;
            pt = e->t;
            continue;
        }
        if (e->type == EV_LIN || e->type == EV_EXP) {
            if (e->t <= t) { pv = e->v; pt = e->t; continue; }
            double s = pt > -1e299 ? pt : e->t0;
            if (s >= e->t || t < s) return pv;
            double f = (t - s) / (e->t - s);
            if (e->type == EV_LIN) return pv + (e->v - pv) * f;
            if (pv == 0 || e->v == 0 || (pv < 0) != (e->v < 0)) return pv;
            return pv * pow(e->v / pv, f);
        }
        /* EV_TARGET */
        if (e->t > t) break;
        double tend = (i + 1 < p->nev && p->ev[i + 1].t <= t) ? p->ev[i + 1].t : t;
        double tc = e->tc > 1e-9 ? e->tc : 1e-9;
        double v = e->v + (pv - e->v) * exp(-(tend - e->t) / tc);
        if (tend >= t) return v;
        pv = v;
        pt = e->t;
    }
    return pv;
}

/* now gacha to'liq o'tib bo'lgan hodisalarni bazaga yig'ib olib tashlaydi */
static void param_prune(param_t *p, double now) {
    while (p->nev >= 2 && p->ev[1].t <= now) {
        pev_t *e = &p->ev[0];
        double v;
        if (e->type == EV_TARGET) v = param_at(p, p->ev[1].t - 1e-9);
        else v = e->v;
        if (p->ev[1].type == EV_LIN || p->ev[1].type == EV_EXP) p->ev[1].t0 = e->t;
        p->base = v;
        memmove(p->ev, p->ev + 1, sizeof(pev_t) * (size_t)(p->nev - 1));
        p->nev--;
    }
    if (p->nev == 1 && p->ev[0].t <= now && p->ev[0].type != EV_TARGET) {
        p->base = p->ev[0].v;
        p->nev = 0;
    }
}

static void param_add(param_t *p, int type, double t, double v, double tc, double now) {
    param_prune(p, now);
    if (!(t == t)) return;
    if (t < 0) t = 0;
    /* bir xil vaqtli eski hodisa almashtiriladi */
    int i = 0;
    while (i < p->nev && p->ev[i].t <= t) i++;
    if (p->nev >= MAX_EV) {
        if (i == 0) return;
        memmove(p->ev, p->ev + 1, sizeof(pev_t) * (size_t)(p->nev - 1)); /* eng eskisi tashlanadi */
        p->nev--;
        i--;
    }
    memmove(p->ev + i + 1, p->ev + i, sizeof(pev_t) * (size_t)(p->nev - i));
    p->ev[i] = (pev_t){ type, t, v, tc, now };
    p->nev++;
}

static void param_cancel(param_t *p, double t, int hold, double now) {
    double hv = param_at(p, t);
    int k = 0;
    while (k < p->nev && p->ev[k].t < t) k++;
    p->nev = k;
    if (hold) { /* cancelAndHoldAtTime: t dagi qiymat saqlanadi */
        if (k && (p->ev[k - 1].type == EV_TARGET)) { p->nev = k; }
        param_add(p, EV_SET, t, hv, 0, now);
    }
}

static int param_input_live(param_t *p);
static float *render(int id, int depth);

/* blok uchun qiymatlar (a-rate) */
static void param_block(ctx_t *c, param_t *p, long long f0, int depth) {
    double t0 = (double)f0 / c->rate;
    int constant = p->nev == 0 || (p->ev[p->nev - 1].t <= t0 && p->ev[p->nev - 1].type != EV_TARGET);
    if (constant) {
        float v = (float)clampd(param_at(p, t0), p->minv, p->maxv);
        for (int i = 0; i < BLOCK; i++) p->val[i] = v;
    } else
        for (int i = 0; i < BLOCK; i++) p->val[i] = (float)param_at(p, (double)(f0 + i) / c->rate);
    if (p->nin) {
        int k = 0;
        for (int j = 0; j < p->nin; j++) {
            node_t *s = node_get(p->in[j]);
            if (!s) continue;
            p->in[k++] = p->in[j];
            float *o = render(p->in[j], depth + 1);
            if (!o) continue;
            for (int i = 0; i < BLOCK; i++) p->val[i] += 0.5f * (o[i] + o[BLOCK + i]);
        }
        p->nin = k;
        for (int i = 0; i < BLOCK; i++) p->val[i] = (float)clampd(p->val[i], p->minv, p->maxv);
    } else if (!constant)
        for (int i = 0; i < BLOCK; i++) p->val[i] = (float)clampd(p->val[i], p->minv, p->maxv);
}

static int param_input_live(param_t *p) {
    for (int j = 0; j < p->nin; j++)
        if (node_get(p->in[j])) return 1;
    return 0;
}

/* ---------- Render ---------- */
static float polyblep(double t, double dt) {
    if (t < dt) { t /= dt; return (float)(t + t - t * t - 1.0); }
    if (t > 1.0 - dt) { t = (t - 1.0) / dt; return (float)(t * t + t + t + 1.0); }
    return 0;
}

static void src_window(node_t *n, long long f, int *active, int *finish) {
    *active = n->st == S_SCHED && f >= n->start_f && (n->stop_f < 0 || f < n->stop_f);
    *finish = n->st == S_SCHED && n->stop_f >= 0 && f >= n->stop_f;
}

static void finish_src(ctx_t *c, node_t *n, long long f) {
    (void)c;
    if (n->st == S_DONE) return;
    n->st = S_DONE;
    n->finished_at = f;
}

static void biquad_coef(node_t *n, double rate, double f, double q, double g, double *b, double *a) {
    double ny = rate / 2;
    f = clampd(f, 0, ny);
    double w0 = 2 * M_PI * f / rate, cw = cos(w0), sw = sin(w0);
    double A = pow(10, g / 40), alpha;
    double b0 = 1, b1 = 0, b2 = 0, a0 = 1, a1 = 0, a2 = 0;
    switch (n->ftype) {
    case F_LOWPASS:
        alpha = sw / (2 * pow(10, q / 20));
        b0 = (1 - cw) / 2; b1 = 1 - cw; b2 = (1 - cw) / 2; a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha;
        break;
    case F_HIGHPASS:
        alpha = sw / (2 * pow(10, q / 20));
        b0 = (1 + cw) / 2; b1 = -(1 + cw); b2 = (1 + cw) / 2; a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha;
        break;
    case F_BANDPASS:
        alpha = sw / (2 * (q > 1e-4 ? q : 1e-4));
        b0 = alpha; b1 = 0; b2 = -alpha; a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha;
        break;
    case F_NOTCH:
        alpha = sw / (2 * (q > 1e-4 ? q : 1e-4));
        b0 = 1; b1 = -2 * cw; b2 = 1; a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha;
        break;
    case F_ALLPASS:
        alpha = sw / (2 * (q > 1e-4 ? q : 1e-4));
        b0 = 1 - alpha; b1 = -2 * cw; b2 = 1 + alpha; a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha;
        break;
    case F_PEAKING:
        alpha = sw / (2 * (q > 1e-4 ? q : 1e-4));
        b0 = 1 + alpha * A; b1 = -2 * cw; b2 = 1 - alpha * A; a0 = 1 + alpha / A; a1 = -2 * cw; a2 = 1 - alpha / A;
        break;
    case F_LOWSHELF: {
        double s = 2 * sqrt(A) * sw / 2 * sqrt(2);
        b0 = A * ((A + 1) - (A - 1) * cw + s); b1 = 2 * A * ((A - 1) - (A + 1) * cw); b2 = A * ((A + 1) - (A - 1) * cw - s);
        a0 = (A + 1) + (A - 1) * cw + s; a1 = -2 * ((A - 1) + (A + 1) * cw); a2 = (A + 1) + (A - 1) * cw - s;
        break;
    }
    case F_HIGHSHELF: {
        double s = 2 * sqrt(A) * sw / 2 * sqrt(2);
        b0 = A * ((A + 1) + (A - 1) * cw + s); b1 = -2 * A * ((A - 1) + (A + 1) * cw); b2 = A * ((A + 1) + (A - 1) * cw - s);
        a0 = (A + 1) - (A - 1) * cw + s; a1 = 2 * ((A - 1) - (A + 1) * cw); a2 = (A + 1) - (A - 1) * cw - s;
        break;
    }
    }
    if (f <= 0 && (n->ftype == F_LOWPASS)) { b0 = b1 = b2 = 0; a0 = 1; a1 = a2 = 0; }
    if (f >= ny && n->ftype == F_LOWPASS) { b0 = 1; b1 = b2 = 0; a0 = 1; a1 = a2 = 0; }
    b[0] = b0 / a0; b[1] = b1 / a0; b[2] = b2 / a0; a[1] = a1 / a0; a[2] = a2 / a0;
}

/* ---------- 3D panorama (Web Audio 6.24: azimut, masofa, konus) ---------- */
typedef struct { double x, y, z; } v3;
static v3 v3sub(v3 a, v3 b) { return (v3){ a.x - b.x, a.y - b.y, a.z - b.z }; }
static double v3dot(v3 a, v3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static v3 v3cross(v3 a, v3 b) { return (v3){ a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
static double v3len(v3 a) { return sqrt(v3dot(a, a)); }
static v3 v3norm(v3 a) { double l = v3len(a); return l > 0 ? (v3){ a.x / l, a.y / l, a.z / l } : (v3){ 0, 0, 0 }; }
static double acos_deg(double x) { return acos(clampd(x, -1, 1)) * 180 / M_PI; }

static void panner_gains(const node_t *n, const node_t *L, int i, double *az_out, double *dgain, double *cgain) {
    v3 sp = { n->p[0].val[i], n->p[1].val[i], n->p[2].val[i] }, so = { n->p[3].val[i], n->p[4].val[i], n->p[5].val[i] };
    v3 lp = { 0, 0, 0 }, lf = { 0, 0, -1 }, lu = { 0, 1, 0 };
    if (L) {
        lp = (v3){ L->p[0].val[i], L->p[1].val[i], L->p[2].val[i] };
        lf = (v3){ L->p[3].val[i], L->p[4].val[i], L->p[5].val[i] };
        lu = (v3){ L->p[6].val[i], L->p[7].val[i], L->p[8].val[i] };
    }
    /* azimut */
    double az = 0;
    v3 sl = v3sub(sp, lp);
    double dist = v3len(sl);
    if (dist > 0) {
        sl = v3norm(sl);
        v3 right = v3norm(v3cross(lf, lu)), fwd = v3norm(lf);
        v3 up = v3cross(right, fwd);
        double upp = v3dot(sl, up);
        v3 proj = v3norm((v3){ sl.x - upp * up.x, sl.y - upp * up.y, sl.z - upp * up.z });
        az = acos_deg(v3dot(proj, right));
        if (v3dot(proj, fwd) < 0) az = 360 - az;
        az = (az >= 0 && az <= 270) ? 90 - az : 450 - az;
    }
    *az_out = clampd(az, -180, 180);
    /* masofa */
    double ref = n->ref_d, mx = n->max_d, ro = n->rolloff, g = 1;
    switch (n->dmodel) {
    case D_LINEAR: {
        double d = clampd(dist, ref < mx ? ref : mx, ref < mx ? mx : ref);
        double r = clampd(ro, 0, 1);
        g = mx == ref ? 1 - r : 1 - r * (d - ref) / (mx - ref);
        break;
    }
    case D_INVERSE: {
        double d = dist > ref ? dist : ref;
        double den = ref + ro * (d - ref);
        g = den > 0 ? ref / den : 1;
        break;
    }
    case D_EXPONENTIAL: {
        double d = dist > ref ? dist : ref;
        g = ref > 0 ? pow(d / ref, -ro) : 0;
        break;
    }
    }
    *dgain = g;
    /* konus */
    double cg = 1;
    if (v3len(so) > 0 && !(n->cone_in == 360 && n->cone_out == 360) && dist > 0) {
        double ang = acos_deg(v3dot(v3norm(v3sub(lp, sp)), v3norm(so)));
        double ai = fabs(n->cone_in) / 2, ao = fabs(n->cone_out) / 2;
        if (ang <= ai) cg = 1;
        else if (ang >= ao) cg = n->cone_gain;
        else { double x = (ang - ai) / (ao - ai); cg = (1 - x) + n->cone_gain * x; }
    }
    *cgain = cg;
}

static float *render(int id, int depth) {
    node_t *n = node_get(id);
    if (!n) return NULL;
    ctx_t *c = ctx_get(n->ctx);
    if (!c) return NULL;
    if (n->stamp == stamp_ctr) return &n->out[0][0];
    if (n->busy || depth > MAX_DEPTH) return &n->out[0][0]; /* aylana: oldingi blok */
    n->busy = 1;
    n->stamp = stamp_ctr;
    long long f0 = c->bclock;
    float in[2][BLOCK];
    memset(in, 0, sizeof(in));
    int in_mono = 1;
    if (!is_source(n->type)) {
        int k = 0;
        for (int j = 0; j < n->nin; j++) {
            node_t *s = node_get(n->in[j]);
            if (!s) continue;
            n->in[k++] = n->in[j];
            float *o = render(n->in[j], depth + 1);
            if (!o) continue;
            if (!s->mono) in_mono = 0;
            for (int i = 0; i < BLOCK; i++) { in[0][i] += o[i]; in[1][i] += o[BLOCK + i]; }
        }
        n->nin = k;
    }
    for (int i = 0; i < n->np; i++) param_block(c, &n->p[i], f0, depth);
    float (*out)[BLOCK] = n->out;
    double rate = c->rate;
    switch (n->type) {
    case N_DEST:
    case N_ANALYSER:
        memcpy(out, in, sizeof(in));
        n->mono = in_mono;
        if (n->type == N_ANALYSER) {
            if (!n->ring) n->ring = calloc(ANA_RING, sizeof(float));
            if (n->ring)
                for (int i = 0; i < BLOCK; i++) { n->ring[n->rpos] = n->mono ? in[0][i] : 0.5f * (in[0][i] + in[1][i]); n->rpos = (n->rpos + 1) & (ANA_RING - 1); }
        }
        break;
    case N_GAIN:
        for (int i = 0; i < BLOCK; i++) { out[0][i] = in[0][i] * n->p[0].val[i]; out[1][i] = in[1][i] * n->p[0].val[i]; }
        n->mono = in_mono;
        break;
    case N_PAN:
        for (int i = 0; i < BLOCK; i++) {
            double pan = clampd(n->p[0].val[i], -1, 1);
            if (in_mono) {
                double x = (pan + 1) / 2;
                out[0][i] = (float)(in[0][i] * cos(x * M_PI / 2));
                out[1][i] = (float)(in[0][i] * sin(x * M_PI / 2));
            } else if (pan <= 0) {
                double x = pan + 1;
                out[0][i] = (float)(in[0][i] + in[1][i] * cos(x * M_PI / 2));
                out[1][i] = (float)(in[1][i] * sin(x * M_PI / 2));
            } else {
                out[0][i] = (float)(in[0][i] * cos(pan * M_PI / 2));
                out[1][i] = (float)(in[1][i] + in[0][i] * sin(pan * M_PI / 2));
            }
        }
        n->mono = 0;
        break;
    case N_LISTENER:
        memset(out, 0, sizeof(n->out));
        break;
    case N_PANNER: {
        node_t *L = node_get(c->listener);
        if (L) render(c->listener, depth + 1); /* parametrlari shu blok uchun hisoblanadi */
        for (int i = 0; i < BLOCK; i++) {
            double az, dgain, cgain;
            panner_gains(n, L, i, &az, &dgain, &cgain);
            double g = dgain * cgain;
            if (az < -90) az = -180 - az; /* orqadagi manba oldinga akslanadi (equalpower) */
            else if (az > 90) az = 180 - az;
            double l = in[0][i] * g, r = in[1][i] * g;
            if (in_mono) {
                double x = (az + 90) / 180;
                out[0][i] = (float)(l * cos(x * M_PI / 2));
                out[1][i] = (float)(l * sin(x * M_PI / 2));
            } else if (az <= 0) {
                double x = (az + 90) / 90;
                out[0][i] = (float)(l + r * cos(x * M_PI / 2));
                out[1][i] = (float)(r * sin(x * M_PI / 2));
            } else {
                double x = az / 90;
                out[0][i] = (float)(l * cos(x * M_PI / 2));
                out[1][i] = (float)(r + l * sin(x * M_PI / 2));
            }
        }
        n->mono = 0;
        break;
    }
    case N_BIQUAD: {
        double f = n->p[0].val[0] * pow(2, n->p[3].val[0] / 1200.0), b[3], a[3];
        biquad_coef(n, rate, f, n->p[1].val[0], n->p[2].val[0], b, a);
        for (int ch = 0; ch < 2; ch++)
            for (int i = 0; i < BLOCK; i++) { /* transpozitsiyalangan II shakl */
                double x = in[ch][i], y = b[0] * x + n->z1[ch];
                n->z1[ch] = b[1] * x - a[1] * y + n->z2[ch];
                n->z2[ch] = b[2] * x - a[2] * y;
                if (!(fabs(n->z1[ch]) < 1e30)) n->z1[ch] = n->z2[ch] = 0;
                out[ch][i] = (float)y;
            }
        n->mono = in_mono;
        break;
    }
    case N_DELAY:
        if (!n->dl[0]) { memset(out, 0, sizeof(n->out)); break; }
        for (int i = 0; i < BLOCK; i++) {
            double d = clampd(n->p[0].val[i], 0, n->p[0].maxv) * rate;
            if (d > n->dlen - 2) d = n->dlen - 2;
            for (int ch = 0; ch < 2; ch++) n->dl[ch][n->dpos] = in[ch][i];
            double rp = n->dpos - d;
            while (rp < 0) rp += n->dlen;
            int i0 = (int)rp, i1 = (i0 + 1) % n->dlen;
            float fr = (float)(rp - i0);
            for (int ch = 0; ch < 2; ch++) out[ch][i] = n->dl[ch][i0] + (n->dl[ch][i1] - n->dl[ch][i0]) * fr;
            n->dpos = (n->dpos + 1) % n->dlen;
        }
        n->mono = in_mono;
        break;
    case N_COMP: {
        double th = n->p[0].val[0], knee = n->p[1].val[0], ratio = n->p[2].val[0];
        double att = exp(-1.0 / (rate * (n->p[3].val[0] > 1e-5 ? n->p[3].val[0] : 1e-5)));
        double rel = exp(-1.0 / (rate * (n->p[4].val[0] > 1e-5 ? n->p[4].val[0] : 1e-5)));
        double r = 0;
        for (int i = 0; i < BLOCK; i++) {
            double lv = fmax(fabs(in[0][i]), fabs(in[1][i]));
            n->env = lv > n->env ? att * n->env + (1 - att) * lv : rel * n->env + (1 - rel) * lv;
            double db = n->env > 1e-9 ? 20 * log10(n->env) : -180, gr;
            if (db < th - knee / 2) gr = 0;
            else if (db > th + knee / 2 || knee <= 0) gr = (db - th) * (1 - 1 / ratio);
            else { double x = db - th + knee / 2; gr = (1 - 1 / ratio) * x * x / (2 * knee); }
            double g = pow(10, -gr / 20);
            out[0][i] = (float)(in[0][i] * g);
            out[1][i] = (float)(in[1][i] * g);
            r = -gr;
        }
        n->reduction = r;
        n->mono = in_mono;
        break;
    }
    case N_MEDIA: { /* <audio> elementi: o'z dekoderidan 48 kHz da (balandligi bilan) */
        int32_t tmp[BLOCK * 2];
        memset(tmp, 0, sizeof(tmp));
        if (!c->offline) baud_pull_locked(n->media, tmp, BLOCK);
        for (int i = 0; i < BLOCK; i++) { out[0][i] = tmp[2 * i] / 32768.0f; out[1][i] = tmp[2 * i + 1] / 32768.0f; }
        n->mono = 0;
        break;
    }
    case N_SHAPER:
        for (int ch = 0; ch < 2; ch++)
            for (int i = 0; i < BLOCK; i++) {
                float x = in[ch][i];
                if (n->curve && n->ncurve > 1) {
                    double v = (x + 1) * 0.5 * (n->ncurve - 1);
                    if (v <= 0) x = n->curve[0];
                    else if (v >= n->ncurve - 1) x = n->curve[n->ncurve - 1];
                    else { int k = (int)v; x = n->curve[k] + (n->curve[k + 1] - n->curve[k]) * (float)(v - k); }
                }
                out[ch][i] = x;
            }
        n->mono = in_mono;
        break;
    case N_OSC:
    case N_CONST: {
        float dlast = NAN;
        double dmul = 1;
        for (int i = 0; i < BLOCK; i++) {
            long long f = f0 + i;
            int act, fin;
            src_window(n, f, &act, &fin);
            if (fin) finish_src(c, n, n->stop_f);
            if (!act) { out[0][i] = out[1][i] = 0; continue; }
            float v;
            if (n->type == N_CONST) v = n->p[0].val[i];
            else {
                if (n->p[1].val[i] != dlast) { dlast = n->p[1].val[i]; dmul = pow(2, dlast / 1200.0); }
                double fr = n->p[0].val[i] * dmul;
                double dt = fr / rate;
                double ph = n->phase;
                switch (n->wave) {
                case W_SQUARE: {
                    double adt = fabs(dt);
                    v = (ph < 0.5 ? 1.0f : -1.0f) + polyblep(ph, adt) - polyblep(fmod(ph + 0.5, 1.0), adt);
                    break;
                }
                case W_SAW: v = (float)(2 * ph - 1) - polyblep(ph, fabs(dt)); break;
                case W_TRI: v = (float)(ph < 0.5 ? 4 * ph - 1 : 3 - 4 * ph); break;
                case W_CUSTOM:
                    if (n->table) { double x = ph * 2048; int k = (int)x & 2047; v = n->table[k] + (n->table[(k + 1) & 2047] - n->table[k]) * (float)(x - floor(x)); }
                    else v = 0;
                    break;
                default: v = (float)sin(2 * M_PI * ph);
                }
                ph += dt;
                ph -= floor(ph);
                n->phase = ph;
            }
            out[0][i] = out[1][i] = v;
        }
        n->mono = 1;
        break;
    }
    case N_BUFSRC: {
        buf_t *b = buf_get(n->buf);
        double rr = n->p[0].val[0] * pow(2, n->p[1].val[0] / 1200.0);
        double step = b ? rr * b->rate / rate : 0;
        n->step_last = step;
        n->mono = !b || b->nch == 1;
        for (int i = 0; i < BLOCK; i++) {
            long long f = f0 + i;
            int act, fin;
            src_window(n, f, &act, &fin);
            if (fin) finish_src(c, n, n->stop_f);
            if (!act || !b) {
                out[0][i] = out[1][i] = 0;
                if (act && !b && n->dur >= 0 && f >= n->start_f + (long long)(n->dur * rate)) finish_src(c, n, f);
                continue;
            }
            if (!n->begun) { n->begun = 1; n->pos = n->off * b->rate; }
            double ls = n->loop_s * b->rate, le = n->loop_e > n->loop_s ? n->loop_e * b->rate : b->len;
            if (le > b->len) le = b->len;
            if (ls < 0 || ls >= le) { ls = 0; le = b->len; }
            if (n->loop) {
                if (n->pos >= le && le > ls) n->pos = ls + fmod(n->pos - ls, le - ls);
                if (n->pos < 0) n->pos = 0;
            } else if (n->pos >= b->len || n->pos < 0) {
                finish_src(c, n, f);
                out[0][i] = out[1][i] = 0;
                continue;
            }
            if (n->dur >= 0 && f >= n->start_f + (long long)(n->dur * rate)) {
                finish_src(c, n, f);
                out[0][i] = out[1][i] = 0;
                continue;
            }
            int k = (int)n->pos;
            float fr = (float)(n->pos - k);
            int k1 = k + 1;
            if (k1 >= b->len) k1 = n->loop ? (int)ls : k;
            float l = b->ch[0][k] + (b->ch[0][k1] - b->ch[0][k]) * fr;
            float r = b->nch > 1 ? b->ch[1][k] + (b->ch[1][k1] - b->ch[1][k]) * fr : l;
            out[0][i] = l;
            out[1][i] = r;
            n->pos += step;
        }
        break;
    }
    }
    n->busy = 0;
    return &n->out[0][0];
}

/* manba hali ovoz beryaptimi (yoki boshlanishini kutyaptimi) */
static int ctx_has_sources(int cid) {
    for (int i = 1; i < MAX_NODES; i++) {
        node_t *n = nodes[i];
        if (n && n->ctx == cid && is_source(n->type) && n->st == S_SCHED) return 1;
    }
    return 0;
}

static void render_block(ctx_t *c, int cid) {
    stamp_ctr++;
    float *o = render(c->dest, 0);
    if (o) {
        memcpy(c->blk[0], o, sizeof(float) * BLOCK);
        memcpy(c->blk[1], o + BLOCK, sizeof(float) * BLOCK);
    } else memset(c->blk, 0, sizeof(c->blk));
    /* ulanmagan manbalar ham vaqt bo'yicha tugashi kerak */
    for (int i = 1; i < MAX_NODES; i++) {
        node_t *n = nodes[i];
        if (!n || n->ctx != cid || n->stamp == stamp_ctr) continue;
        if (!(is_source(n->type) && n->st == S_SCHED) && n->type != N_ANALYSER && n->type != N_MEDIA) continue; /* analizator chiqishsiz ham ishlaydi; element ham vaqtida yuradi */
        render(i | n->gen << 12, 0);
    }
    c->bclock += BLOCK;
    c->bpos = 0;
}

/* ---------- Ovoz oqimi ---------- */
static double wall(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + ts.tv_nsec / 1e9;
}

static int ctx_live(int i) { return ctxs[i].used && !ctxs[i].offline && ctxs[i].state == 1; }

static int wa_active_l(void) {
    for (int i = 1; i < MAX_CTX; i++) {
        if (!ctx_live(i)) continue;
        ctx_t *c = &ctxs[i];
        if (ctx_has_sources(i | c->gen << 6)) { c->tail_until = c->out + (long long)(TAIL_SEC * c->rate); return 1; }
        if (c->out < c->tail_until) return 1;
    }
    return 0;
}

static long long rendered_since;

static void wa_render_l(int32_t *acc, int frames) {
    for (int i = 1; i < MAX_CTX; i++) {
        if (!ctx_live(i)) continue;
        ctx_t *c = &ctxs[i];
        int cid = i | c->gen << 6;
        for (int k = 0; k < frames; k++) {
            if (c->bpos >= BLOCK) render_block(c, cid);
            float l = c->blk[0][c->bpos], r = c->blk[1][c->bpos];
            c->bpos++;
            l = l > 1.5f ? 1.5f : l < -1.5f ? -1.5f : l;
            r = r > 1.5f ? 1.5f : r < -1.5f ? -1.5f : r;
            acc[2 * k] += (int32_t)(l * 32767.0f);
            acc[2 * k + 1] += (int32_t)(r * 32767.0f);
        }
        c->out += frames;
    }
    rendered_since += frames;
}

static void ctx_rewind(ctx_t *c, int cid, long long newout) {
    long long delta = c->bclock - newout;
    if (delta <= 0) return;
    for (int i = 1; i < MAX_NODES; i++) {
        node_t *n = nodes[i];
        if (!n || n->ctx != cid || !is_source(n->type)) continue;
        if (n->st == S_DONE && !n->ended_sent && n->finished_at > newout) n->st = S_SCHED;
        if (n->st != S_SCHED) continue;
        long long played = c->bclock - (n->start_f > newout ? c->bclock : n->start_f);
        long long back = delta < played ? delta : played;
        if (back < 0) back = 0;
        if (n->type == N_OSC) {
            double fr = n->p[0].base * pow(2, n->p[1].base / 1200.0);
            n->phase -= back * fr / c->rate;
            n->phase -= floor(n->phase);
        } else if (n->type == N_BUFSRC) {
            if (n->start_f >= newout) n->begun = 0;
            else n->pos -= back * n->step_last;
        }
    }
    c->bclock = newout;
    c->out = newout;
    c->bpos = BLOCK;
}

static void wa_rewind_l(int frames) {
    if (frames <= 0) return;
    for (int i = 1; i < MAX_CTX; i++)
        if (ctx_live(i)) ctx_rewind(&ctxs[i], i | ctxs[i].gen << 6, ctxs[i].out - frames);
}

static int queued_now;
static double last_poll;

static double heard_time(ctx_t *c) {
    long long h = c->out;
    if (!c->offline && c->state == 1) h -= queued_now;
    if (h < 0) h = 0;
    return (double)h / c->rate;
}

/* ---------- Hodisalar va tozalash ---------- */
#define MAXQ 256
typedef struct { const void *owner; int id; } evq_t;
static evq_t evq[MAXQ];
static int nevq;

static void gc_nodes(void) {
    for (int pass = 0; pass < 3; pass++) {
        int freed = 0;
        for (int i = 1; i < MAX_NODES; i++) {
            node_t *n = nodes[i];
            if (!n || !n->orphan) continue;
            if (is_source(n->type) && n->st == S_SCHED) continue;
            if (is_source(n->type) && n->st == S_DONE && !n->ended_sent) continue;
            int live = 0;
            for (int j = 0; j < n->nin && !live; j++) if (node_get(n->in[j])) live = 1;
            for (int p = 0; p < n->np && !live; p++) live = param_input_live(&n->p[p]);
            if (live) continue;
            node_free_idx(i);
            freed = 1;
        }
        if (!freed) break;
    }
}

static void wa_poll_l(int queued) {
    queued_now = queued;
    double t = wall();
    double dt = last_poll > 0 ? t - last_poll : 0;
    if (dt > 1) dt = 1;
    last_poll = t;
    for (int i = 1; i < MAX_CTX; i++) {
        if (!ctx_live(i)) continue;
        ctx_t *c = &ctxs[i];
        /* hech narsa yangramayotganda ham vaqt yuradi */
        if (queued == 0) {
            long long adv = (long long)(dt * c->rate) - rendered_since;
            if (adv > 0 && c->bpos >= BLOCK) { c->out += adv; c->bclock = c->out; }
        }
        long long heard = c->out - queued;
        int cid = i | c->gen << 6;
        for (int k = 1; k < MAX_NODES; k++) {
            node_t *n = nodes[k];
            if (!n || n->ctx != cid || !is_source(n->type) || n->st != S_DONE || n->ended_sent) continue;
            if (n->finished_at <= heard && nevq < MAXQ) {
                n->ended_sent = 1;
                evq[nevq++] = (evq_t){ c->owner, k | n->gen << 12 };
            }
        }
    }
    rendered_since = 0;
    gc_nodes();
}

static int wa_nodes_l(const void *owner) {
    int n = 0;
    for (int i = 1; i < MAX_CTX; i++) {
        if (!ctxs[i].used || ctxs[i].owner != owner) continue;
        int cid = i | ctxs[i].gen << 6;
        for (int k = 1; k < MAX_NODES; k++) if (nodes[k] && nodes[k]->ctx == cid) n++;
    }
    return n;
}

static int wa_pending_l(const void *owner) {
    for (int i = 0; i < nevq; i++)
        if (evq[i].owner == owner) return 1;
    return 0;
}

static void ctx_free_idx(int i) {
    int cid = i | ctxs[i].gen << 6;
    for (int k = 1; k < MAX_NODES; k++)
        if (nodes[k] && nodes[k]->ctx == cid) node_free_idx(k);
    ctxs[i].used = 0;
}

static void wa_drop_owner_l(const void *owner) {
    for (int i = 1; i < MAX_CTX; i++)
        if (ctxs[i].used && ctxs[i].owner == owner) ctx_free_idx(i);
    for (int i = 1; i < MAX_BUFS; i++)
        if (bufs[i].used && bufs[i].owner == owner) { bufs[i].refs = 1; buf_unref(i | bufs[i].gen << 11); }
    int k = 0;
    for (int i = 0; i < nevq; i++)
        if (evq[i].owner != owner) evq[k++] = evq[i];
    nevq = k;
}

/* ---------- Dekodlash ---------- */
static int decode_to_buf(const void *owner, const unsigned char *data, size_t len, double rate) {
    unsigned char *copy = malloc(len + 16);
    if (!copy) return 0;
    memcpy(copy, data, len);
    memset(copy + len, 0, 16);
    dec_t d;
    if (dec_open_buf(&d, MD_NONE, copy, len) < 0) return 0;
    int nch = d.ch > 1 ? 2 : 1;
    /* namunalar avval asl chastotada, so'ng kontekst chastotasiga */
    long long cap = MAX_BUF_FRAMES, n = 0, ca = d.total > 0 && d.total < cap ? d.total + 4096 : 1 << 20;
    int16_t *pcm = malloc((size_t)ca * 4);
    int16_t tmp[4096 * 2];
    while (pcm) {
        int got = dec_read(&d, tmp, 4096);
        if (got <= 0) break;
        if (n + got > ca) {
            if (ca >= cap) break;
            ca = ca * 2 > cap ? cap : ca * 2;
            int16_t *np = realloc(pcm, (size_t)ca * 4);
            if (!np) break;
            pcm = np;
        }
        if (n + got > ca) got = (int)(ca - n);
        memcpy(pcm + n * 2, tmp, (size_t)got * 4);
        n += got;
    }
    double src_rate = d.rate;
    dec_close(&d);
    if (!pcm || n <= 0) { free(pcm); return 0; }
    long long outn = (long long)((double)n * rate / src_rate);
    if (outn < 1) outn = 1;
    if (outn > MAX_BUF_FRAMES) outn = MAX_BUF_FRAMES;
    float *ch[2] = { calloc((size_t)outn, sizeof(float)), nch > 1 ? calloc((size_t)outn, sizeof(float)) : NULL };
    if (ch[0] && (nch == 1 || ch[1])) {
        double st = src_rate / rate;
        for (long long i = 0; i < outn; i++) {
            double p = i * st;
            long long k = (long long)p;
            float fr = (float)(p - k);
            long long k1 = k + 1 < n ? k + 1 : n - 1;
            if (k >= n) k = n - 1;
            for (int c = 0; c < nch; c++) {
                float a = pcm[k * 2 + c] / 32768.0f, c2 = pcm[k1 * 2 + c] / 32768.0f;
                ch[c][i] = a + (c2 - a) * fr;
            }
        }
    }
    free(pcm);
    LOCK(); /* faqat jadvalga yozish qulf ostida (dekodlash uzoq) */
    int id = buf_adopt(owner, nch, outn, rate, ch[0], ch[1]);
    UNLOCK();
    return id;
}

/* ---------- Analizator ---------- */
static void fft(float *re, float *im, int n) {
    for (int i = 1, j = 0; i < n; i++) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) { float t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; }
    }
    for (int len = 2; len <= n; len <<= 1) {
        double a = -2 * M_PI / len;
        float wr = (float)cos(a), wi = (float)sin(a);
        for (int i = 0; i < n; i += len) {
            float cr = 1, ci = 0;
            for (int j = 0; j < len / 2; j++) {
                float ur = re[i + j], ui = im[i + j];
                float vr = re[i + j + len / 2] * cr - im[i + j + len / 2] * ci;
                float vi = re[i + j + len / 2] * ci + im[i + j + len / 2] * cr;
                re[i + j] = ur + vr; im[i + j] = ui + vi;
                re[i + j + len / 2] = ur - vr; im[i + j + len / 2] = ui - vi;
                float nr = cr * wr - ci * wi;
                ci = cr * wi + ci * wr;
                cr = nr;
            }
        }
    }
}

/* kind: 0 — float vaqt, 1 — bayt vaqt, 2 — float chastota (dB), 3 — bayt chastota */
static JSValue analyser_data(JSContext *ctx, node_t *n, int kind) {
    int N = n->fft;
    float *tbuf = calloc((size_t)N, sizeof(float));
    if (!tbuf) return JS_NULL;
    if (n->ring)
        for (int i = 0; i < N; i++) tbuf[i] = n->ring[(n->rpos - N + i + ANA_RING) & (ANA_RING - 1)];
    JSValue r;
    if (kind <= 1) {
        if (kind == 0) r = JS_NewArrayBufferCopy(ctx, (uint8_t *)tbuf, (size_t)N * sizeof(float));
        else {
            uint8_t *bb = malloc((size_t)N);
            for (int i = 0; bb && i < N; i++) { double v = 128 * (1 + tbuf[i]); bb[i] = (uint8_t)clampd(v, 0, 255); }
            r = bb ? JS_NewArrayBufferCopy(ctx, bb, (size_t)N) : JS_NULL;
            free(bb);
        }
        free(tbuf);
        return r;
    }
    float *im = calloc((size_t)N, sizeof(float));
    if (!n->mag) n->mag = calloc(16384, sizeof(float));
    if (!im || !n->mag) { free(im); free(tbuf); return JS_NULL; }
    for (int i = 0; i < N; i++) { /* Blackman oynasi */
        double a = 0.16, a0 = (1 - a) / 2, a1 = 0.5, a2 = a / 2, x = (double)i / N;
        tbuf[i] *= (float)(a0 - a1 * cos(2 * M_PI * x) + a2 * cos(4 * M_PI * x));
    }
    fft(tbuf, im, N);
    int H = N / 2;
    float *db = malloc(sizeof(float) * (size_t)H);
    for (int k = 0; db && k < H; k++) {
        double m = sqrt((double)tbuf[k] * tbuf[k] + (double)im[k] * im[k]) / N;
        n->mag[k] = (float)(n->smooth * n->mag[k] + (1 - n->smooth) * m);
        db[k] = n->mag[k] > 0 ? (float)(20 * log10(n->mag[k])) : -INFINITY;
    }
    if (!db) r = JS_NULL;
    else if (kind == 2) r = JS_NewArrayBufferCopy(ctx, (uint8_t *)db, sizeof(float) * (size_t)H);
    else {
        uint8_t *bb = malloc((size_t)H);
        double span = n->maxdb - n->mindb;
        for (int k = 0; bb && k < H; k++) bb[k] = (uint8_t)clampd(255.0 * (db[k] - n->mindb) / (span > 0 ? span : 1), 0, 255);
        r = bb ? JS_NewArrayBufferCopy(ctx, bb, (size_t)H) : JS_NULL;
        free(bb);
    }
    free(db);
    free(im);
    free(tbuf);
    return r;
}

/* ---------- JS bog'lamasi ---------- */
static double argd(JSContext *ctx, int argc, JSValueConst *argv, int i, double def) {
    double v = def;
    if (i < argc && !JS_IsUndefined(argv[i])) JS_ToFloat64(ctx, &v, argv[i]);
    return v;
}
static int argi(JSContext *ctx, int argc, JSValueConst *argv, int i) {
    int v = 0;
    if (i < argc) JS_ToInt32(ctx, &v, argv[i]);
    return v;
}

/* typed array → float massiv nusxasi */
static float *floats_of(JSContext *ctx, JSValueConst v, int *n) {
    size_t off, len, bpe;
    JSValue ab = JS_GetTypedArrayBuffer(ctx, v, &off, &len, &bpe);
    if (JS_IsException(ab)) return NULL;
    size_t sz;
    uint8_t *p = JS_GetArrayBuffer(ctx, &sz, ab);
    float *r = NULL;
    if (p && bpe == 4 && off + len <= sz && len / 4 > 0) {
        r = malloc(len);
        if (r) { memcpy(r, p + off, len); *n = (int)(len / 4); }
    }
    JS_FreeValue(ctx, ab);
    return r;
}

static void mark_dirty(ctx_t *c, double t) {
    if (!c->offline && c->state == 1 && t * c->rate < (double)c->bclock) __atomic_store_n(&wa_need_resync, 1, __ATOMIC_RELEASE);
}

enum {
    OP_CTX_NEW = 1, OP_CTX_STATE, OP_CTX_TIME, OP_NODE_NEW, OP_CONNECT, OP_DISCONNECT, OP_PSET, OP_PGET, OP_PEV, OP_PCANCEL,
    OP_START, OP_STOP, OP_SETI, OP_SETN, OP_FREE, OP_BUF_UP, OP_BUF_REL, OP_SETBUF, OP_DECODE, OP_BUF_GET, OP_ANALYSER,
    OP_WAVE, OP_RENDER, OP_EVENTS, OP_GETN,
};

static JSValue js_wa_op(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    const void *owner = JS_GetContextOpaque(ctx);
    int op = argi(ctx, argc, argv, 0);
    switch (op) {
    case OP_CTX_NEW: { /* (offline, rate) → kontekst id */
        int off = argi(ctx, argc, argv, 1);
        double rate = argd(ctx, argc, argv, 2, AUDIO_RATE);
        if (!off) rate = AUDIO_RATE;
        if (!(rate >= 3000 && rate <= 384000)) return JS_ThrowRangeError(ctx, "sampleRate noto'g'ri");
        int n = 0;
        for (int i = 1; i < MAX_CTX; i++) if (ctxs[i].used && ctxs[i].owner == owner) n++;
        for (int i = 1; i < MAX_CTX && n >= 6; i++) /* joy yo'q: hisoblab bo'lingan offline kontekstlarni bo'shatamiz */
            if (ctxs[i].used && ctxs[i].owner == owner && ctxs[i].offline && ctxs[i].state == 2) { ctx_free_idx(i); n--; }
        if (n >= 6) return JS_ThrowRangeError(ctx, "AudioContext'lar juda ko'p");
        for (int i = 1; i < MAX_CTX; i++) {
            if (ctxs[i].used) continue;
            ctx_t *c = &ctxs[i];
            int gen = (c->gen + 1) & 0xffff;
            memset(c, 0, sizeof(*c));
            c->used = 1;
            c->gen = gen;
            c->owner = owner;
            c->offline = off;
            c->rate = rate;
            c->state = off ? 0 : 1;
            c->bpos = BLOCK;
            int cid = i | gen << 6;
            c->dest = node_new(c, cid, N_DEST);
            c->listener = c->dest ? node_new(c, cid, N_LISTENER) : 0;
            if (!c->listener) {
                if (c->dest) node_free_idx(ID_IDX(c->dest));
                c->used = 0;
                return JS_ThrowRangeError(ctx, "tugunlar uchun joy yo'q");
            }
            return JS_NewInt32(ctx, cid);
        }
        return JS_ThrowRangeError(ctx, "AudioContext'lar juda ko'p");
    }
    case OP_CTX_STATE: { /* (ctx, state) */
        ctx_t *c = ctx_get(argi(ctx, argc, argv, 1));
        if (!c) return JS_UNDEFINED;
        int s = argi(ctx, argc, argv, 2);
        if (c->state != s && !c->offline) __atomic_store_n(&wa_need_resync, 1, __ATOMIC_RELEASE); /* navbatdagi ovoz darhol to'xtaydi/boshlanadi */
        if (s == 3) { /* JS obyekti yig'ildi: ishlayotgan (eshitilayotgan) kontekst sahifa yopilguncha qoladi */
            if (c->offline || c->state != 1) ctx_free_idx(argi(ctx, argc, argv, 1) & 63);
            return JS_UNDEFINED;
        }
        c->state = s;
        if (s == 2) {
            int cid = argi(ctx, argc, argv, 1);
            for (int k = 1; k < MAX_NODES; k++)
                if (nodes[k] && nodes[k]->ctx == cid && is_source(nodes[k]->type) && nodes[k]->st == S_SCHED) nodes[k]->st = S_IDLE;
        }
        return JS_UNDEFINED;
    }
    case OP_CTX_TIME: {
        ctx_t *c = ctx_get(argi(ctx, argc, argv, 1));
        if (!c) return JS_NewFloat64(ctx, 0);
        if (argi(ctx, argc, argv, 2) == 1) return JS_NewInt32(ctx, c->dest);
        if (argi(ctx, argc, argv, 2) == 2) return JS_NewInt32(ctx, c->listener);
        return JS_NewFloat64(ctx, heard_time(c));
    }
    case OP_NODE_NEW: { /* (ctx, type, extra) */
        int cid = argi(ctx, argc, argv, 1);
        ctx_t *c = ctx_get(cid);
        int type = argi(ctx, argc, argv, 2);
        if (!c || type <= N_DEST || type >= N_COUNT) return JS_ThrowTypeError(ctx, "AudioContext yopilgan");
        int id = node_new(c, cid, type);
        if (!id) return JS_ThrowRangeError(ctx, "audio tugunlari juda ko'p");
        node_t *n = node_get(id);
        if (type == N_MEDIA) {
            if (c->offline) { node_free_idx(ID_IDX(id)); return JS_ThrowTypeError(ctx, "OfflineAudioContext'da MediaElementSource bo'lmaydi"); }
            n->media = argi(ctx, argc, argv, 3);
        }
        if (type == N_DELAY) {
            double mx = argd(ctx, argc, argv, 3, 1);
            if (!(mx > 0 && mx < 180)) { node_free_idx(ID_IDX(id)); return JS_ThrowRangeError(ctx, "maxDelayTime noto'g'ri"); }
            n->p[0].maxv = mx;
            n->dlen = (int)(mx * c->rate) + BLOCK + 4;
            n->dl[0] = calloc((size_t)n->dlen, sizeof(float));
            n->dl[1] = calloc((size_t)n->dlen, sizeof(float));
            if (!n->dl[0] || !n->dl[1]) { node_free_idx(ID_IDX(id)); return JS_ThrowRangeError(ctx, "xotira yetmadi"); }
        }
        return JS_NewInt32(ctx, id);
    }
    case OP_CONNECT: { /* (src, dst, param) */
        node_t *s = node_get(argi(ctx, argc, argv, 1)), *d = node_get(argi(ctx, argc, argv, 2));
        int pi = argi(ctx, argc, argv, 3);
        if (!s || !d) return JS_FALSE;
        if (s->ctx != d->ctx) return JS_ThrowTypeError(ctx, "tugunlar boshqa AudioContext'dan");
        int sid = argi(ctx, argc, argv, 1);
        int *list, *cnt, cap;
        if (pi >= 0) {
            if (pi >= d->np) return JS_FALSE;
            list = d->p[pi].in; cnt = &d->p[pi].nin; cap = MAX_PIN;
        } else {
            if (d->nin >= d->cap_in && d->cap_in < MAX_IN) {
                int nc = d->cap_in ? d->cap_in * 2 : 8;
                int *nl = realloc(d->in, sizeof(int) * (size_t)nc);
                if (nl) { d->in = nl; d->cap_in = nc; }
            }
            list = d->in; cnt = &d->nin; cap = d->cap_in;
        }
        for (int j = 0; j < *cnt; j++) if (list[j] == sid) return JS_TRUE;
        if (*cnt >= cap) { /* o'chgan kirishlarni tozalash */
            int k = 0;
            for (int j = 0; j < *cnt; j++) if (node_get(list[j])) list[k++] = list[j];
            *cnt = k;
        }
        if (*cnt >= cap) return JS_ThrowRangeError(ctx, "kirishlar juda ko'p");
        list[(*cnt)++] = sid;
        return JS_TRUE;
    }
    case OP_DISCONNECT: { /* (src, dst|0, param) */
        int sid = argi(ctx, argc, argv, 1), did = argi(ctx, argc, argv, 2), pi = argi(ctx, argc, argv, 3);
        if (!node_get(sid)) return JS_UNDEFINED;
        for (int k = 1; k < MAX_NODES; k++) {
            node_t *d = nodes[k];
            if (!d || (did && (k | d->gen << 12) != did)) continue;
            if (!did || pi < 0) {
                int m = 0;
                for (int j = 0; j < d->nin; j++) if (d->in[j] != sid) d->in[m++] = d->in[j];
                d->nin = m;
            }
            for (int p = 0; p < d->np; p++) {
                if (did && pi >= 0 && p != pi) continue;
                if (did && pi < 0) continue;
                int m = 0;
                for (int j = 0; j < d->p[p].nin; j++) if (d->p[p].in[j] != sid) d->p[p].in[m++] = d->p[p].in[j];
                d->p[p].nin = m;
            }
        }
        return JS_UNDEFINED;
    }
    case OP_PSET: case OP_PGET: case OP_PEV: case OP_PCANCEL: {
        node_t *n = node_get(argi(ctx, argc, argv, 1));
        int pi = argi(ctx, argc, argv, 2);
        if (!n || pi < 0 || pi >= n->np) return op == OP_PGET ? JS_NewFloat64(ctx, 0) : JS_UNDEFINED;
        ctx_t *c = ctx_get(n->ctx);
        if (!c) return JS_UNDEFINED;
        param_t *p = &n->p[pi];
        double now = heard_time(c);
        if (op == OP_PGET) return JS_NewFloat64(ctx, clampd(param_at(p, now), p->minv, p->maxv));
        if (op == OP_PSET) {
            double v = argd(ctx, argc, argv, 3, NAN);
            if (!(v == v)) return JS_UNDEFINED;
            if (p->nev == 0) p->base = v;
            else param_add(p, EV_SET, now, v, 0, now);
            return JS_UNDEFINED;
        }
        if (op == OP_PCANCEL) {
            double t = argd(ctx, argc, argv, 3, 0);
            param_cancel(p, t, argi(ctx, argc, argv, 4), now);
            mark_dirty(c, t);
            return JS_UNDEFINED;
        }
        int type = argi(ctx, argc, argv, 3);
        double v = argd(ctx, argc, argv, 4, NAN), t = argd(ctx, argc, argv, 5, NAN), tc = argd(ctx, argc, argv, 6, 0);
        if (!(v == v) || !(t == t) || t < 0) return JS_ThrowRangeError(ctx, "AudioParam: noto'g'ri qiymat yoki vaqt");
        if (type == EV_EXP && (v == 0 || !(fabs(v) < 3.4e38))) return JS_ThrowRangeError(ctx, "exponentialRamp: qiymat 0 bo'lmasligi kerak");
        if (type == EV_TARGET && !(tc >= 0)) return JS_ThrowRangeError(ctx, "timeConstant manfiy");
        param_add(p, type, t, v, tc, now);
        mark_dirty(c, type == EV_SET || type == EV_TARGET ? t : now);
        return JS_UNDEFINED;
    }
    case OP_START: case OP_STOP: { /* (node, when, offset, duration) */
        node_t *n = node_get(argi(ctx, argc, argv, 1));
        if (!n || !is_source(n->type)) return JS_UNDEFINED;
        ctx_t *c = ctx_get(n->ctx);
        if (!c) return JS_UNDEFINED;
        double when = argd(ctx, argc, argv, 2, 0);
        if (!(when >= 0)) return JS_ThrowRangeError(ctx, "vaqt manfiy bo'lmasligi kerak");
        double now = heard_time(c);
        if (when < now) when = now;
        long long f = (long long)llround(when * c->rate);
        if (op == OP_START) {
            if (n->st != S_IDLE) return JS_ThrowTypeError(ctx, "start() faqat bir marta chaqiriladi");
            n->st = S_SCHED;
            n->start_f = f;
            n->off = argd(ctx, argc, argv, 3, 0);
            if (!(n->off >= 0)) n->off = 0;
            n->dur = argd(ctx, argc, argv, 4, -1);
            if (!(n->dur >= 0)) n->dur = -1;
            n->begun = 0;
            n->phase = 0;
        } else {
            if (n->st == S_IDLE) return JS_ThrowTypeError(ctx, "stop() start()dan oldin");
            if (n->st == S_DONE) return JS_UNDEFINED;
            n->stop_f = f < n->start_f ? n->start_f : f;
        }
        mark_dirty(c, when);
        return JS_UNDEFINED;
    }
    case OP_SETI: case OP_SETN: { /* (node, key, val) */
        node_t *n = node_get(argi(ctx, argc, argv, 1));
        if (!n) return JS_UNDEFINED;
        int key = argi(ctx, argc, argv, 2);
        double v = argd(ctx, argc, argv, 3, 0);
        switch (key) {
        case 1: n->wave = (int)v; break;
        case 2: n->ftype = (int)v; break;
        case 3: n->loop = v != 0; break;
        case 4: n->loop_s = v >= 0 ? v : 0; break;
        case 5: n->loop_e = v >= 0 ? v : 0; break;
        case 6: { int f = (int)v; if (f < 32 || f > 32768 || (f & (f - 1))) return JS_ThrowRangeError(ctx, "fftSize 32..32768, 2 ning darajasi"); n->fft = f; if (n->mag) memset(n->mag, 0, 16384 * sizeof(float)); break; }
        case 7: if (!(v >= 0 && v <= 1)) return JS_ThrowRangeError(ctx, "smoothingTimeConstant 0..1"); n->smooth = v; break;
        case 8: n->mindb = v; break;
        case 9: n->maxdb = v; break;
        /* PannerNode (qiymatlar JS'da tekshiriladi) */
        case 20: n->dmodel = (int)v; break;
        case 21: n->ref_d = v; break;
        case 22: n->max_d = v; break;
        case 23: n->rolloff = v; break;
        case 24: n->cone_in = v; break;
        case 25: n->cone_out = v; break;
        case 26: n->cone_gain = v; break;
        }
        return JS_UNDEFINED;
    }
    case OP_GETN: { /* kompressor reduction */
        node_t *n = node_get(argi(ctx, argc, argv, 1));
        return JS_NewFloat64(ctx, n ? n->reduction : 0);
    }
    case OP_FREE: { /* JS obyekti yig'ildi: tugun ishi tugagach o'chadi */
        node_t *n = node_get(argi(ctx, argc, argv, 1));
        if (n && n->type != N_DEST && n->type != N_LISTENER) n->orphan = 1;
        return JS_UNDEFINED;
    }
    case OP_BUF_UP: { /* (rate, ch0, ch1?) → bufer id (nusxa) */
        double rate = argd(ctx, argc, argv, 1, AUDIO_RATE);
        int n0 = 0, n1 = 0;
        float *c0 = argc > 2 ? floats_of(ctx, argv[2], &n0) : NULL;
        float *c1 = argc > 3 && !JS_IsUndefined(argv[3]) && !JS_IsNull(argv[3]) ? floats_of(ctx, argv[3], &n1) : NULL;
        if (!c0) { free(c1); return JS_NewInt32(ctx, 0); }
        int nch = c1 ? 2 : 1, len = c1 && n1 < n0 ? n1 : n0;
        int id = buf_new(owner, nch, len, rate);
        buf_t *b = buf_get(id);
        if (b) {
            memcpy(b->ch[0], c0, sizeof(float) * (size_t)len);
            if (c1) memcpy(b->ch[1], c1, sizeof(float) * (size_t)len);
            for (int ch = 0; ch < nch; ch++) /* NaN/Inf ovozni buzmasin */
                for (int i = 0; i < len; i++) if (!(fabsf(b->ch[ch][i]) < 1e9f)) b->ch[ch][i] = 0;
        }
        free(c0);
        free(c1);
        if (!id) return JS_ThrowRangeError(ctx, "AudioBuffer uchun xotira yetmadi");
        return JS_NewInt32(ctx, id);
    }
    case OP_BUF_REL: buf_unref(argi(ctx, argc, argv, 1)); return JS_UNDEFINED;
    case OP_SETBUF: { /* (node, buf) */
        node_t *n = node_get(argi(ctx, argc, argv, 1));
        if (!n || n->type != N_BUFSRC) return JS_UNDEFINED;
        int id = argi(ctx, argc, argv, 2);
        buf_t *b = buf_get(id);
        if (n->buf) buf_unref(n->buf);
        n->buf = 0;
        if (b) { b->refs++; n->buf = id; }
        return JS_UNDEFINED;
    }
    case OP_DECODE: { /* (ArrayBuffer, rate) → [id, len, rate, nch] */
        size_t sz;
        uint8_t *p = argc > 1 ? JS_GetArrayBuffer(ctx, &sz, argv[1]) : NULL;
        if (!p) { JS_FreeValue(ctx, JS_GetException(ctx)); return JS_NULL; }
        double rate = argd(ctx, argc, argv, 2, AUDIO_RATE);
        int id = decode_to_buf(owner, p, sz, rate); /* qulfsiz: o'zi faqat jadvalga yozishda oladi */
        LOCK();
        buf_t *b = buf_get(id);
        int bl = b ? b->len : 0, bn = b ? b->nch : 0;
        double br = b ? b->rate : 0;
        UNLOCK();
        if (!bl) return JS_NULL;
        JSValue a = JS_NewArray(ctx);
        JS_SetPropertyUint32(ctx, a, 0, JS_NewInt32(ctx, id));
        JS_SetPropertyUint32(ctx, a, 1, JS_NewInt32(ctx, bl));
        JS_SetPropertyUint32(ctx, a, 2, JS_NewFloat64(ctx, br));
        JS_SetPropertyUint32(ctx, a, 3, JS_NewInt32(ctx, bn));
        return a;
    }
    case OP_BUF_GET: { /* (buf, ch) → ArrayBuffer (float32 nusxa) */
        buf_t *b = buf_get(argi(ctx, argc, argv, 1));
        int ch = argi(ctx, argc, argv, 2);
        if (!b || ch < 0 || ch >= b->nch) return JS_NULL;
        return JS_NewArrayBufferCopy(ctx, (uint8_t *)b->ch[ch], sizeof(float) * (size_t)b->len);
    }
    case OP_ANALYSER: {
        node_t *n = node_get(argi(ctx, argc, argv, 1));
        if (!n || n->type != N_ANALYSER) return JS_NULL;
        return analyser_data(ctx, n, argi(ctx, argc, argv, 2));
    }
    case OP_WAVE: { /* (node, Float32Array[2048]) */
        node_t *n = node_get(argi(ctx, argc, argv, 1));
        int cnt = 0;
        float *t = argc > 2 ? floats_of(ctx, argv[2], &cnt) : NULL;
        if (!n || !t) { free(t); return JS_UNDEFINED; }
        if (n->type == N_SHAPER) { free(n->curve); n->curve = t; n->ncurve = cnt; return JS_UNDEFINED; }
        if (n->type != N_OSC || cnt != 2048) { free(t); return JS_UNDEFINED; }
        free(n->table);
        n->table = t;
        n->wave = W_CUSTOM;
        return JS_UNDEFINED;
    }
    case OP_RENDER: { /* OfflineAudioContext: (ctx, length, nch) → bufer id */
        /* bo'laklab, har bo'lak qulf ostida: uzoq render ovoz oqimini to'xtatib qo'ymaydi */
        int cid = argi(ctx, argc, argv, 1);
        int len = argi(ctx, argc, argv, 2), nch = argi(ctx, argc, argv, 3) > 1 ? 2 : 1;
        LOCK();
        ctx_t *c = ctx_get(cid);
        if (!c || !c->offline || len <= 0) { UNLOCK(); return JS_NewInt32(ctx, 0); }
        int id = buf_new(owner, nch, len, c->rate);
        buf_t *b = buf_get(id);
        if (!b) { UNLOCK(); return JS_ThrowRangeError(ctx, "OfflineAudioContext: xotira yetmadi"); }
        c->state = 1;
        c->bclock = 0;
        for (int f = 0; f < len; f += BLOCK) {
            if (f && (f / BLOCK) % 32 == 0) { UNLOCK(); LOCK(); }
            render_block(c, cid);
            int k = len - f < BLOCK ? len - f : BLOCK;
            for (int i = 0; i < k; i++) {
                if (nch == 1) b->ch[0][f + i] = 0.5f * (c->blk[0][i] + c->blk[1][i]);
                else { b->ch[0][f + i] = c->blk[0][i]; b->ch[1][f + i] = c->blk[1][i]; }
            }
        }
        c->out = len;
        c->state = 2;
        for (int k = 1; k < MAX_NODES; k++) { /* tugagan manbalar uchun ended */
            node_t *n = nodes[k];
            if (!n || n->ctx != cid || !is_source(n->type) || n->ended_sent || n->st != S_DONE) continue;
            if (nevq < MAXQ) { n->ended_sent = 1; evq[nevq++] = (evq_t){ owner, k | n->gen << 12 }; }
        }
        UNLOCK();
        return JS_NewInt32(ctx, id);
    }
    case OP_EVENTS: { /* tugagan manbalar ro'yxati */
        JSValue a = JS_NewArray(ctx);
        int k = 0, m = 0;
        for (int i = 0; i < nevq; i++) {
            if (evq[i].owner == owner) JS_SetPropertyUint32(ctx, a, (uint32_t)k++, JS_NewInt32(ctx, evq[i].id));
            else evq[m++] = evq[i];
        }
        nevq = m;
        return a;
    }
    }
    return JS_UNDEFINED;
}

static JSValue js_wa(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    int op = argi(ctx, argc, argv, 0);
    if (op == OP_DECODE || op == OP_RENDER) return js_wa_op(ctx, this_val, argc, argv); /* o'zlari qulflaydi */
    LOCK();
    JSValue r = js_wa_op(ctx, this_val, argc, argv);
    UNLOCK();
    return r;
}

void wa_js_register(JSContext *ctx, JSValue dom_obj) {
    JS_SetPropertyStr(ctx, dom_obj, "wa", JS_NewCFunction(ctx, js_wa, "wa", 6));
}

/* ---------- Ochiq funksiyalar (qulf bilan) ---------- */
int wa_active(void) { LOCK(); int r = wa_active_l(); UNLOCK(); return r; }
void wa_render(int32_t *acc, int frames) { LOCK(); wa_render_l(acc, frames); UNLOCK(); }
void wa_rewind(int frames) { LOCK(); wa_rewind_l(frames); UNLOCK(); }
void wa_poll(int queued) { LOCK(); wa_poll_l(queued); UNLOCK(); }
int wa_nodes(const void *owner) { LOCK(); int r = wa_nodes_l(owner); UNLOCK(); return r; }
int wa_pending(const void *owner) { LOCK(); int r = wa_pending_l(owner); UNLOCK(); return r; }
void wa_drop_owner(const void *owner) { LOCK(); wa_drop_owner_l(owner); UNLOCK(); }
