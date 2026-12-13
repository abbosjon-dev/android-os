/* Nur OS — <canvas> 2D rasterizatori. Tavsif: canvas.h */
#include "canvas.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "font.h"
#include "gfx.h"

#define SS 5             /* har piksel qatoriga qo'shimcha qatorlar (vertikal anti-aliasing) */
#define MAX_SIDE 4096    /* buferning eng katta tomoni (piksel) */
#define MAX_PTS (1 << 20)
#define MAX_STACK 64

typedef struct { float x, y; } pt_t;
typedef struct { int start, n, closed; } sub_t;
typedef struct { float x0, y0, x1, y1, dxdy; int dir; } edge_t;
typedef struct { edge_t *e; int n, cap; } ebuf_t;

typedef struct {
    double m[6];              /* a b c d e f: x' = a*x + c*y + e, y' = b*x + d*y + f (CSS px) */
    cv_paint_t fill, stroke;
    double lw, miter, alpha;
    int cap, join, op;
    double font_px;
    int weight, align, base;
    uint8_t *clip;            /* NULL — kesish yo'q */
} cvstate_t;

struct canvas {
    int cw, ch, w, h;
    float k;
    uint32_t *px;
    unsigned gen;
    cvstate_t st;
    cvstate_t stack[MAX_STACK];
    int nstack;
    pt_t *pts;
    int npts, cpts;
    sub_t *subs;
    int nsub, csub;
    float *acc, *dif;         /* qator qoplamasi */
    ebuf_t eb;
};

/* ---------- asos ---------- */
static void state_default(cvstate_t *s) {
    memset(s, 0, sizeof(*s));
    s->m[0] = s->m[3] = 1;
    s->fill.kind = s->stroke.kind = CV_PAINT_COLOR;
    s->fill.color = s->stroke.color = 0xFF000000u;
    s->lw = 1;
    s->miter = 10;
    s->alpha = 1;
    s->font_px = 10;
    s->weight = FONT_REGULAR;
    s->base = CV_BASE_ALPHABETIC;
}

static int alloc_px(canvas_t *c) {
    float k = c->k;
    if (c->cw * k > MAX_SIDE) k = (float)MAX_SIDE / c->cw;
    if (c->ch * k > MAX_SIDE) k = (float)MAX_SIDE / c->ch;
    if (k < 0.05f) k = 0.05f;
    c->k = k;
    c->w = (int)ceilf(c->cw * k);
    c->h = (int)ceilf(c->ch * k);
    if (c->w < 1) c->w = 1;
    if (c->h < 1) c->h = 1;
    c->px = calloc((size_t)c->w * c->h, 4);
    c->acc = calloc((size_t)c->w + 2, sizeof(float));
    c->dif = calloc((size_t)c->w + 2, sizeof(float));
    return c->px && c->acc && c->dif;
}

static void free_states(canvas_t *c) {
    free(c->st.clip);
    c->st.clip = NULL;
    for (int i = 0; i < c->nstack; i++) free(c->stack[i].clip);
    c->nstack = 0;
}

canvas_t *canvas_new(int cw, int ch, float k) {
    canvas_t *c = calloc(1, sizeof(*c));
    if (!c) return NULL;
    c->cw = cw < 1 ? 1 : cw > 16384 ? 16384 : cw;
    c->ch = ch < 1 ? 1 : ch > 16384 ? 16384 : ch;
    c->k = k > 0 ? k : 1;
    state_default(&c->st);
    if (!alloc_px(c)) { canvas_free(c); return NULL; }
    return c;
}

void canvas_free(canvas_t *c) {
    if (!c) return;
    free_states(c);
    free(c->px);
    free(c->acc);
    free(c->dif);
    free(c->pts);
    free(c->subs);
    free(c->eb.e);
    free(c);
}

void canvas_resize(canvas_t *c, int cw, int ch) {
    free(c->px);
    free(c->acc);
    free(c->dif);
    c->cw = cw < 1 ? 1 : cw > 16384 ? 16384 : cw;
    c->ch = ch < 1 ? 1 : ch > 16384 ? 16384 : ch;
    free_states(c);
    state_default(&c->st);
    c->npts = c->nsub = 0;
    if (!alloc_px(c)) { c->w = c->h = 0; }
    c->gen++;
}

const uint32_t *canvas_pixels(const canvas_t *c, int *w, int *h) {
    *w = c->w;
    *h = c->h;
    return c->px;
}
unsigned canvas_gen(const canvas_t *c) { return c->gen; }
int canvas_css_w(const canvas_t *c) { return c->cw; }
int canvas_css_h(const canvas_t *c) { return c->ch; }

/* ---------- holat ---------- */
void cv_save(canvas_t *c) {
    if (c->nstack >= MAX_STACK) return;
    cvstate_t *s = &c->stack[c->nstack++];
    *s = c->st;
    if (c->st.clip) {
        s->clip = malloc((size_t)c->w * c->h);
        if (s->clip) memcpy(s->clip, c->st.clip, (size_t)c->w * c->h);
    }
}

void cv_restore(canvas_t *c) {
    if (!c->nstack) return;
    free(c->st.clip);
    c->st = c->stack[--c->nstack];
}

static int finite6(const double m[6]) {
    for (int i = 0; i < 6; i++)
        if (!isfinite(m[i])) return 0;
    return 1;
}

void cv_transform(canvas_t *c, const double m[6], int reset) {
    if (!finite6(m)) return;
    if (reset) { memcpy(c->st.m, m, sizeof(c->st.m)); return; }
    double *a = c->st.m, r[6];
    r[0] = a[0] * m[0] + a[2] * m[1];
    r[1] = a[1] * m[0] + a[3] * m[1];
    r[2] = a[0] * m[2] + a[2] * m[3];
    r[3] = a[1] * m[2] + a[3] * m[3];
    r[4] = a[0] * m[4] + a[2] * m[5] + a[4];
    r[5] = a[1] * m[4] + a[3] * m[5] + a[5];
    memcpy(a, r, sizeof(r));
}

void cv_get_transform(const canvas_t *c, double m[6]) { memcpy(m, c->st.m, sizeof(c->st.m)); }

static int stop_cmp(const void *a, const void *b) { (void)a; (void)b; return 0; }

void cv_set_paint(canvas_t *c, int stroke, const cv_paint_t *p) {
    cv_paint_t q = *p;
    if (q.nstop > CV_MAX_STOPS) q.nstop = CV_MAX_STOPS;
    if (q.nstop < 0) q.nstop = 0;
    /* to'xtash nuqtalari tartiblangan bo'lishi kerak (barqaror qo'yish orqali) */
    for (int i = 1; i < q.nstop; i++) {
        float o = q.off[i];
        uint32_t col = q.col[i];
        int j = i;
        while (j > 0 && q.off[j - 1] > o) { q.off[j] = q.off[j - 1]; q.col[j] = q.col[j - 1]; j--; }
        q.off[j] = o;
        q.col[j] = col;
    }
    (void)stop_cmp;
    if (stroke) c->st.stroke = q;
    else c->st.fill = q;
}

void cv_set_line(canvas_t *c, double width, int cap, int join, double miter) {
    if (isfinite(width) && width > 0) c->st.lw = width > 1e5 ? 1e5 : width;
    if (cap >= 0 && cap <= 2) c->st.cap = cap;
    if (join >= 0 && join <= 2) c->st.join = join;
    if (isfinite(miter) && miter > 0) c->st.miter = miter;
}

void cv_set_alpha(canvas_t *c, double a) {
    if (isfinite(a) && a >= 0 && a <= 1) c->st.alpha = a;
}

void cv_set_op(canvas_t *c, int op) {
    if (op >= 0 && op <= CV_OP_LIGHTER) c->st.op = op;
}

void cv_set_font(canvas_t *c, double px, int weight, int align, int baseline) {
    if (isfinite(px) && px > 0) c->st.font_px = px > 1000 ? 1000 : px;
    if (weight >= 0 && weight < FONT_COUNT) c->st.weight = weight;
    if (align >= 0 && align <= 2) c->st.align = align;
    if (baseline >= 0 && baseline <= 3) c->st.base = baseline;
}

/* ---------- yo'l (qurilma pikselida saqlanadi) ---------- */
static void to_dev(const canvas_t *c, double x, double y, float *ox, float *oy) {
    const double *m = c->st.m;
    double X = (m[0] * x + m[2] * y + m[4]) * c->k, Y = (m[1] * x + m[3] * y + m[5]) * c->k;
    if (!(X > -1e7)) X = -1e7;
    if (!(X < 1e7)) X = 1e7;
    if (!(Y > -1e7)) Y = -1e7;
    if (!(Y < 1e7)) Y = 1e7;
    *ox = (float)X;
    *oy = (float)Y;
}

/* qurilma → foydalanuvchi (joriy transformatsiya bilan). 0 — teskari matritsa yo'q */
static int inv_m(const canvas_t *c, double im[6]) {
    const double *m = c->st.m;
    double k = c->k;
    double a = m[0] * k, b = m[1] * k, cc = m[2] * k, d = m[3] * k, e = m[4] * k, f = m[5] * k;
    double det = a * d - b * cc;
    if (fabs(det) < 1e-12) return 0;
    im[0] = d / det;
    im[1] = -b / det;
    im[2] = -cc / det;
    im[3] = a / det;
    im[4] = -(im[0] * e + im[2] * f);
    im[5] = -(im[1] * e + im[3] * f);
    return 1;
}

static double dev_scale(const canvas_t *c) {
    const double *m = c->st.m;
    double det = fabs(m[0] * m[3] - m[1] * m[2]);
    return sqrt(det) * c->k;
}

void cv_begin(canvas_t *c) {
    c->npts = 0;
    c->nsub = 0;
}

static sub_t *cur_sub(canvas_t *c) { return c->nsub ? &c->subs[c->nsub - 1] : NULL; }

static void new_sub(canvas_t *c) {
    if (c->nsub >= c->csub) {
        int n = c->csub ? c->csub * 2 : 16;
        sub_t *s = realloc(c->subs, sizeof(sub_t) * (size_t)n);
        if (!s) return;
        c->subs = s;
        c->csub = n;
    }
    c->subs[c->nsub++] = (sub_t){ c->npts, 0, 0 };
}

static void add_dev(canvas_t *c, float x, float y) {
    if (!c->nsub || c->subs[c->nsub - 1].closed) {
        new_sub(c);
        if (!c->nsub) return;
    }
    if (c->npts >= MAX_PTS) return;
    if (c->npts >= c->cpts) {
        int n = c->cpts ? c->cpts * 2 : 64;
        pt_t *p = realloc(c->pts, sizeof(pt_t) * (size_t)n);
        if (!p) return;
        c->pts = p;
        c->cpts = n;
    }
    c->pts[c->npts++] = (pt_t){ x, y };
    c->subs[c->nsub - 1].n++;
}

static int have_point(canvas_t *c, pt_t *last) {
    sub_t *s = cur_sub(c);
    if (!s || !s->n) return 0;
    *last = c->pts[s->start + s->n - 1];
    return 1;
}

void cv_move(canvas_t *c, double x, double y) {
    float X, Y;
    to_dev(c, x, y, &X, &Y);
    sub_t *s = cur_sub(c);
    if (s && s->n == 1 && !s->closed) { c->pts[s->start] = (pt_t){ X, Y }; return; } /* ketma-ket moveTo */
    new_sub(c);
    add_dev(c, X, Y);
}

void cv_line(canvas_t *c, double x, double y) {
    float X, Y;
    to_dev(c, x, y, &X, &Y);
    add_dev(c, X, Y);
}

void cv_close(canvas_t *c) {
    sub_t *s = cur_sub(c);
    if (!s || !s->n || s->closed) return;
    pt_t p0 = c->pts[s->start];
    s->closed = 1;
    new_sub(c); /* keyingi chiziq boshlang'ich nuqtadan davom etadi */
    add_dev(c, p0.x, p0.y);
}

static int seg_count(float len) {
    int n = (int)(sqrtf(len) * 1.4f) + 2;
    return n > 200 ? 200 : n;
}

void cv_quad(canvas_t *c, double cx, double cy, double x, double y) {
    pt_t p0;
    float X1, Y1, X2, Y2;
    to_dev(c, cx, cy, &X1, &Y1);
    to_dev(c, x, y, &X2, &Y2);
    if (!have_point(c, &p0)) { add_dev(c, X1, Y1); p0 = (pt_t){ X1, Y1 }; }
    float len = hypotf(X1 - p0.x, Y1 - p0.y) + hypotf(X2 - X1, Y2 - Y1);
    int n = seg_count(len);
    for (int i = 1; i <= n; i++) {
        float t = (float)i / n, u = 1 - t;
        add_dev(c, u * u * p0.x + 2 * u * t * X1 + t * t * X2, u * u * p0.y + 2 * u * t * Y1 + t * t * Y2);
    }
}

void cv_bezier(canvas_t *c, double c1x, double c1y, double c2x, double c2y, double x, double y) {
    pt_t p0;
    float X1, Y1, X2, Y2, X3, Y3;
    to_dev(c, c1x, c1y, &X1, &Y1);
    to_dev(c, c2x, c2y, &X2, &Y2);
    to_dev(c, x, y, &X3, &Y3);
    if (!have_point(c, &p0)) { add_dev(c, X1, Y1); p0 = (pt_t){ X1, Y1 }; }
    float len = hypotf(X1 - p0.x, Y1 - p0.y) + hypotf(X2 - X1, Y2 - Y1) + hypotf(X3 - X2, Y3 - Y2);
    int n = seg_count(len);
    for (int i = 1; i <= n; i++) {
        float t = (float)i / n, u = 1 - t;
        float a = u * u * u, b = 3 * u * u * t, cc = 3 * u * t * t, d = t * t * t;
        add_dev(c, a * p0.x + b * X1 + cc * X2 + d * X3, a * p0.y + b * Y1 + cc * Y2 + d * Y3);
    }
}

void cv_ellipse(canvas_t *c, double x, double y, double rx, double ry, double rot, double a0, double a1, int ccw) {
    if (!isfinite(x) || !isfinite(y) || !isfinite(rx) || !isfinite(ry) || !isfinite(a0) || !isfinite(a1) || !isfinite(rot)) return;
    if (rx < 0 || ry < 0) return;
    double tau = 2 * M_PI, sweep;
    if (!ccw) {
        if (a1 - a0 >= tau) sweep = tau;
        else { sweep = fmod(a1 - a0, tau); if (sweep < 0) sweep += tau; }
    } else {
        if (a0 - a1 >= tau) sweep = -tau;
        else { sweep = -fmod(a0 - a1, tau); if (sweep > 0) sweep -= tau; }
    }
    double r = (rx > ry ? rx : ry) * dev_scale(c);
    int n = (int)(fabs(sweep) / tau * (r < 2 ? 8 : sqrt(r) * 6 + 8));
    if (n < 2) n = 2;
    if (n > 720) n = 720;
    double cr = cos(rot), sr = sin(rot);
    for (int i = 0; i <= n; i++) {
        double t = a0 + sweep * i / n;
        double ex = rx * cos(t), ey = ry * sin(t);
        float X, Y;
        to_dev(c, x + ex * cr - ey * sr, y + ex * sr + ey * cr, &X, &Y);
        add_dev(c, X, Y);
    }
}

void cv_arc(canvas_t *c, double x, double y, double r, double a0, double a1, int ccw) {
    cv_ellipse(c, x, y, r, r, 0, a0, a1, ccw);
}

void cv_arc_to(canvas_t *c, double x1, double y1, double x2, double y2, double r) {
    pt_t p0d;
    if (!have_point(c, &p0d)) { cv_move(c, x1, y1); return; }
    double im[6];
    if (!inv_m(c, im) || !(r >= 0)) { cv_line(c, x1, y1); return; }
    double x0 = im[0] * p0d.x + im[2] * p0d.y + im[4], y0 = im[1] * p0d.x + im[3] * p0d.y + im[5];
    double ux = x0 - x1, uy = y0 - y1, vx = x2 - x1, vy = y2 - y1;
    double lu = hypot(ux, uy), lv = hypot(vx, vy);
    if (lu < 1e-9 || lv < 1e-9 || r == 0) { cv_line(c, x1, y1); return; }
    ux /= lu; uy /= lu; vx /= lv; vy /= lv;
    double cosang = ux * vx + uy * vy;
    if (fabs(cosang) > 0.999999) { cv_line(c, x1, y1); return; }
    double ang = acos(cosang), dist = r / tan(ang / 2);
    double tx0 = x1 + ux * dist, ty0 = y1 + uy * dist, tx1 = x1 + vx * dist, ty1 = y1 + vy * dist;
    double bx = ux + vx, by = uy + vy, bl = hypot(bx, by);
    double cd = r / sin(ang / 2);
    double cx = x1 + bx / bl * cd, cy = y1 + by / bl * cd;
    double s0 = atan2(ty0 - cy, tx0 - cx), s1 = atan2(ty1 - cy, tx1 - cx);
    int ccw = (ux * vy - uy * vx) > 0;
    cv_line(c, tx0, ty0);
    cv_arc(c, cx, cy, r, s0, s1, ccw);
}

void cv_rect(canvas_t *c, double x, double y, double w, double h) {
    cv_move(c, x, y);
    cv_line(c, x + w, y);
    cv_line(c, x + w, y + h);
    cv_line(c, x, y + h);
    cv_close(c);
}

void cv_round_rect(canvas_t *c, double x, double y, double w, double h, double r) {
    if (w < 0) { x += w; w = -w; }
    if (h < 0) { y += h; h = -h; }
    if (!(r > 0)) { cv_rect(c, x, y, w, h); return; }
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    cv_move(c, x + r, y);
    cv_arc(c, x + w - r, y + r, r, -M_PI / 2, 0, 0);
    cv_arc(c, x + w - r, y + h - r, r, 0, M_PI / 2, 0);
    cv_arc(c, x + r, y + h - r, r, M_PI / 2, M_PI, 0);
    cv_arc(c, x + r, y + r, r, M_PI, M_PI * 1.5, 0);
    cv_close(c);
}

/* ---------- qirralar ---------- */
static void eb_add(ebuf_t *b, float x0, float y0, float x1, float y1, int dir) {
    if (y0 == y1) return;
    if (y0 > y1) {
        float t = x0; x0 = x1; x1 = t;
        t = y0; y0 = y1; y1 = t;
        dir = -dir;
    }
    if (b->n >= b->cap) {
        if (b->cap >= (1 << 22)) return;
        int n = b->cap ? b->cap * 2 : 256;
        edge_t *e = realloc(b->e, sizeof(edge_t) * (size_t)n);
        if (!e) return;
        b->e = e;
        b->cap = n;
    }
    b->e[b->n++] = (edge_t){ x0, y0, x1, y1, (x1 - x0) / (y1 - y0), dir };
}

/* Yopiq ko'pburchak; oriented=1 — musbat yo'nalishga keltiriladi (chiziqlar birlashmasi uchun). */
static void eb_poly(ebuf_t *b, const pt_t *p, int n, int oriented) {
    if (n < 2) return;
    int dir = 1;
    if (oriented) {
        double area = 0;
        for (int i = 0; i < n; i++) {
            const pt_t *a = &p[i], *q = &p[(i + 1) % n];
            area += (double)a->x * q->y - (double)q->x * a->y;
        }
        if (area < 0) dir = -1;
        if (area == 0) return;
    }
    for (int i = 0; i < n; i++) {
        const pt_t *a = &p[i], *q = &p[(i + 1) % n];
        eb_add(b, a->x, a->y, q->x, q->y, dir);
    }
}

static void path_edges(canvas_t *c, ebuf_t *b) {
    b->n = 0;
    for (int s = 0; s < c->nsub; s++) {
        const sub_t *u = &c->subs[s];
        if (u->n >= 2) eb_poly(b, c->pts + u->start, u->n, 0);
    }
}

/* ---------- bo'yash ---------- */
typedef struct {
    const cv_paint_t *p;
    double im[6];
    float alpha;
    int op;
    uint8_t *mask_out;        /* NULL emas — faqat qoplama yoziladi (clip) */
    int ok;
} pctx_t;

static uint32_t lerp_col(uint32_t a, uint32_t b, float t) {
    float aa = (a >> 24) / 255.0f, ba = (b >> 24) / 255.0f;
    float oa = aa + (ba - aa) * t;
    if (oa <= 0) return 0;
    uint32_t r = 0;
    for (int sh = 0; sh <= 16; sh += 8) {
        float ca = ((a >> sh) & 255) * aa, cb = ((b >> sh) & 255) * ba;
        float v = (ca + (cb - ca) * t) / oa;
        r |= (uint32_t)(v > 255 ? 255 : v < 0 ? 0 : v + 0.5f) << sh;
    }
    return r | (uint32_t)(oa * 255 + 0.5f) << 24;
}

static uint32_t grad_at(const cv_paint_t *p, float t) {
    if (p->nstop <= 0) return 0;
    if (!(t > p->off[0])) return p->col[0];
    if (t >= p->off[p->nstop - 1]) return p->col[p->nstop - 1];
    for (int i = 1; i < p->nstop; i++)
        if (t < p->off[i]) {
            float d = p->off[i] - p->off[i - 1];
            return lerp_col(p->col[i - 1], p->col[i], d > 0 ? (t - p->off[i - 1]) / d : 1);
        }
    return p->col[p->nstop - 1];
}

static uint32_t paint_at(const pctx_t *x, int px, int py) {
    const cv_paint_t *p = x->p;
    if (p->kind == CV_PAINT_COLOR) return p->color;
    double X = px + 0.5, Y = py + 0.5;
    double ux = x->im[0] * X + x->im[2] * Y + x->im[4], uy = x->im[1] * X + x->im[3] * Y + x->im[5];
    float t;
    if (p->kind == CV_PAINT_LINEAR) {
        double dx = p->x1 - p->x0, dy = p->y1 - p->y0, l2 = dx * dx + dy * dy;
        if (l2 <= 0) return 0;
        t = (float)(((ux - p->x0) * dx + (uy - p->y0) * dy) / l2);
    } else {
        double dr = p->r1 - p->r0;
        double dist = hypot(ux - p->x1, uy - p->y1);
        if (fabs(dr) < 1e-9) return dist <= p->r1 ? grad_at(p, 1) : 0;
        t = (float)((dist - p->r0) / dr);
    }
    return grad_at(p, t);
}

static inline void comp(uint32_t *d, uint32_t s, float a, int op) {
    float sa = (s >> 24) / 255.0f * a;
    uint32_t dv = *d;
    float da = (dv >> 24) / 255.0f;
    if (op == CV_OP_DEST_OUT) {
        float oa = da * (1 - sa);
        *d = (dv & 0xFFFFFFu) | (uint32_t)(oa * 255 + 0.5f) << 24;
        if (oa <= 0) *d = 0;
        return;
    }
    if (op == CV_OP_COPY) {
        /* shakl ichida manba bilan almashtiriladi (chetida qoplama bo'yicha aralashtiriladi) */
        uint32_t full = (s & 0xFFFFFFu) | (uint32_t)(((s >> 24) / 255.0f) * 255 + 0.5f) << 24;
        *d = a >= 0.999f ? full : lerp_col(dv, full, a);
        return;
    }
    if (sa <= 0) return;
    float oa;
    uint32_t r = 0;
    if (op == CV_OP_DEST_OVER) {
        oa = da + sa * (1 - da);
        for (int sh = 0; sh <= 16; sh += 8) {
            float v = (((dv >> sh) & 255) * da + ((s >> sh) & 255) * sa * (1 - da)) / oa;
            r |= (uint32_t)(v > 255 ? 255 : v + 0.5f) << sh;
        }
    } else if (op == CV_OP_LIGHTER) {
        oa = da + sa > 1 ? 1 : da + sa;
        for (int sh = 0; sh <= 16; sh += 8) {
            float v = (((dv >> sh) & 255) * da + ((s >> sh) & 255) * sa) / oa;
            r |= (uint32_t)(v > 255 ? 255 : v + 0.5f) << sh;
        }
    } else {
        if (sa >= 0.999f) { *d = s | 0xFF000000u; return; }
        oa = sa + da * (1 - sa);
        for (int sh = 0; sh <= 16; sh += 8) {
            float v = (((s >> sh) & 255) * sa + ((dv >> sh) & 255) * da * (1 - sa)) / oa;
            r |= (uint32_t)(v > 255 ? 255 : v + 0.5f) << sh;
        }
    }
    *d = r | (uint32_t)(oa * 255 + 0.5f) << 24;
}

static int ecmp_y(const void *a, const void *b) {
    const edge_t *x = a, *y = b;
    return x->y0 < y->y0 ? -1 : x->y0 > y->y0;
}

typedef struct { float x; int dir; } xing_t;
static int xcmp(const void *a, const void *b) {
    const xing_t *x = a, *y = b;
    return x->x < y->x ? -1 : x->x > y->x;
}

/* Qirralarni qatorma-qator bo'yaydi. */
static void raster(canvas_t *c, ebuf_t *b, int evenodd, pctx_t *x) {
    if (!b->n || !c->px) return;
    qsort(b->e, (size_t)b->n, sizeof(edge_t), ecmp_y);
    float ymin = b->e[0].y0, ymax = ymin;
    for (int i = 0; i < b->n; i++) if (b->e[i].y1 > ymax) ymax = b->e[i].y1;
    int y0 = (int)floorf(ymin), y1 = (int)ceilf(ymax);
    if (y0 < 0) y0 = 0;
    if (y1 > c->h) y1 = c->h;
    int *act = malloc(sizeof(int) * (size_t)b->n);
    xing_t *xs = malloc(sizeof(xing_t) * (size_t)b->n);
    if (!act || !xs) { free(act); free(xs); return; }
    int nact = 0, next = 0, W = c->w;
    float *acc = c->acc, *dif = c->dif;
    const float wgt = 1.0f / SS;
    const uint8_t *clip = c->st.clip;
    for (int y = y0; y < y1; y++) {
        int minx = W, maxx = -1;
        for (int s = 0; s < SS; s++) {
            float sy = y + (s + 0.5f) / SS;
            while (next < b->n && b->e[next].y0 <= sy) act[nact++] = next++;
            int nx = 0;
            for (int i = 0; i < nact;) {
                edge_t *e = &b->e[act[i]];
                if (e->y1 <= sy) { act[i] = act[--nact]; continue; }
                if (e->y0 <= sy) xs[nx++] = (xing_t){ e->x0 + (sy - e->y0) * e->dxdy, e->dir };
                i++;
            }
            if (nx < 2) continue;
            qsort(xs, (size_t)nx, sizeof(xing_t), xcmp);
            int wind = 0;
            for (int i = 0; i < nx - 1; i++) {
                wind += xs[i].dir;
                int in = evenodd ? (wind & 1) : wind != 0;
                if (!in) continue;
                float xa = xs[i].x, xb = xs[i + 1].x;
                if (xa < 0) xa = 0;
                if (xb > W) xb = (float)W;
                if (xb <= xa) continue;
                int ia = (int)xa, ib = (int)xb;
                if (ia < minx) minx = ia;
                if (ib > maxx) maxx = ib;
                if (ia == ib) { acc[ia] += (xb - xa) * wgt; continue; }
                acc[ia] += (ia + 1 - xa) * wgt;
                dif[ia + 1] += wgt;
                dif[ib] -= wgt;
                if (ib < W) acc[ib] += (xb - ib) * wgt;
            }
        }
        if (maxx < 0) continue;
        if (maxx >= W) maxx = W - 1;
        float run = 0;
        uint32_t *row = c->px + (size_t)y * W;
        const uint8_t *crow = clip ? clip + (size_t)y * W : NULL;
        uint8_t *mrow = x->mask_out ? x->mask_out + (size_t)y * W : NULL;
        for (int px = minx; px <= maxx + 1 && px <= W; px++) {
            run += dif[px];
            float cv = acc[px] + run;
            dif[px] = 0;
            acc[px] = 0;
            if (px >= W) break;
            if (cv <= 0.001f) continue;
            if (cv > 1) cv = 1;
            if (mrow) { mrow[px] = (uint8_t)(cv * 255 + 0.5f); continue; }
            float a = cv * x->alpha;
            if (crow) a *= crow[px] / 255.0f;
            if (a <= 0.001f && x->op != CV_OP_COPY) continue;
            comp(&row[px], paint_at(x, px, y), a, x->op);
        }
        for (int px = maxx + 1; px <= W; px++) { if (!dif[px] && !acc[px]) break; dif[px] = acc[px] = 0; }
    }
    free(act);
    free(xs);
    c->gen++;
}

static void fill_edges(canvas_t *c, ebuf_t *b, int evenodd, const cv_paint_t *p) {
    pctx_t x = { .p = p, .alpha = (float)c->st.alpha, .op = c->st.op };
    if (p->kind != CV_PAINT_COLOR && !inv_m(c, x.im)) return;
    raster(c, b, evenodd, &x);
}

void cv_fill(canvas_t *c, int evenodd) {
    path_edges(c, &c->eb);
    fill_edges(c, &c->eb, evenodd, &c->st.fill);
}

/* ---------- chiziq (stroke) ---------- */
static void circle_poly(ebuf_t *b, float cx, float cy, float r) {
    int n = (int)(r * 1.2f) + 8;
    if (n > 96) n = 96;
    pt_t p[96];
    for (int i = 0; i < n; i++) {
        double t = 2 * M_PI * i / n;
        p[i] = (pt_t){ cx + r * (float)cos(t), cy + r * (float)sin(t) };
    }
    eb_poly(b, p, n, 1);
}

static void stroke_sub(canvas_t *c, ebuf_t *b, const pt_t *src, int n, int closed, float hw) {
    /* takrorlangan nuqtalarsiz */
    pt_t *p = malloc(sizeof(pt_t) * (size_t)(n + 1));
    if (!p) return;
    int m = 0;
    for (int i = 0; i < n; i++)
        if (!m || fabsf(src[i].x - p[m - 1].x) > 1e-4f || fabsf(src[i].y - p[m - 1].y) > 1e-4f) p[m++] = src[i];
    if (closed && m > 2 && fabsf(p[0].x - p[m - 1].x) < 1e-4f && fabsf(p[0].y - p[m - 1].y) < 1e-4f) m--;
    if (m < 2) { free(p); return; }
    int nseg = closed ? m : m - 1;
    int cap = c->st.cap, join = c->st.join;
    for (int i = 0; i < nseg; i++) {
        pt_t a = p[i], q = p[(i + 1) % m];
        float dx = q.x - a.x, dy = q.y - a.y, l = hypotf(dx, dy);
        if (l <= 0) continue;
        float ux = dx / l, uy = dy / l, nx = -uy * hw, ny = ux * hw;
        if (!closed && cap == CV_CAP_SQUARE) {
            if (i == 0) { a.x -= ux * hw; a.y -= uy * hw; }
            if (i == nseg - 1) { q.x += ux * hw; q.y += uy * hw; }
        }
        pt_t quad[4] = { { a.x + nx, a.y + ny }, { q.x + nx, q.y + ny }, { q.x - nx, q.y - ny }, { a.x - nx, a.y - ny } };
        eb_poly(b, quad, 4, 1);
    }
    /* ulanishlar */
    int j0 = closed ? 0 : 1, j1 = closed ? m : m - 1;
    for (int j = j0; j < j1; j++) {
        pt_t v = p[j], a = p[(j - 1 + m) % m], q = p[(j + 1) % m];
        float d1x = v.x - a.x, d1y = v.y - a.y, d2x = q.x - v.x, d2y = q.y - v.y;
        float l1 = hypotf(d1x, d1y), l2 = hypotf(d2x, d2y);
        if (l1 <= 0 || l2 <= 0) continue;
        d1x /= l1; d1y /= l1; d2x /= l2; d2y /= l2;
        float cross = d1x * d2y - d1y * d2x, dot = d1x * d2x + d1y * d2y;
        if (fabsf(cross) < 1e-6f && dot > 0) continue; /* to'g'ri chiziq */
        if (join == CV_JOIN_ROUND) { circle_poly(b, v.x, v.y, hw); continue; }
        float s = cross > 0 ? -1.0f : 1.0f; /* tashqi tomon */
        pt_t n1 = { -d1y * hw * s, d1x * hw * s }, n2 = { -d2y * hw * s, d2x * hw * s };
        pt_t tri[4] = { v, { v.x + n1.x, v.y + n1.y }, { 0, 0 }, { v.x + n2.x, v.y + n2.y } };
        float cosphi = (n1.x * n2.x + n1.y * n2.y) / (hw * hw);
        float ratio = 1 + cosphi > 1e-6f ? sqrtf(2 / (1 + cosphi)) : 1e9f;
        if (join == CV_JOIN_MITER && ratio <= c->st.miter) {
            float f = 1 / (1 + cosphi);
            tri[2] = (pt_t){ v.x + (n1.x + n2.x) * f, v.y + (n1.y + n2.y) * f };
            eb_poly(b, tri, 4, 1);
        } else {
            pt_t t3[3] = { tri[0], tri[1], tri[3] };
            eb_poly(b, t3, 3, 1);
        }
    }
    if (!closed && cap == CV_CAP_ROUND) {
        circle_poly(b, p[0].x, p[0].y, hw);
        circle_poly(b, p[m - 1].x, p[m - 1].y, hw);
    }
    free(p);
}

static void stroke_edges(canvas_t *c, ebuf_t *b) {
    b->n = 0;
    float hw = (float)(c->st.lw * 0.5 * dev_scale(c));
    if (hw < 0.25f) hw = 0.25f; /* juda ingichka chiziqlar ham ko'rinadi (shaffofroq) */
    for (int s = 0; s < c->nsub; s++) {
        const sub_t *u = &c->subs[s];
        if (u->n >= 2) stroke_sub(c, b, c->pts + u->start, u->n, u->closed, hw);
    }
}

void cv_stroke(canvas_t *c) {
    stroke_edges(c, &c->eb);
    fill_edges(c, &c->eb, 0, &c->st.stroke);
}

/* ---------- kesish ---------- */
void cv_clip(canvas_t *c, int evenodd) {
    size_t n = (size_t)c->w * c->h;
    uint8_t *m = calloc(n, 1);
    if (!m) return;
    path_edges(c, &c->eb);
    pctx_t x = { .mask_out = m };
    unsigned g = c->gen;
    raster(c, &c->eb, evenodd, &x);
    c->gen = g;
    if (c->st.clip)
        for (size_t i = 0; i < n; i++) m[i] = (uint8_t)((m[i] * c->st.clip[i] + 127) / 255);
    free(c->st.clip);
    c->st.clip = m;
}

int cv_in_path(canvas_t *c, double x, double y, int evenodd) {
    /* nuqta CSS px da, transformatsiyasiz (spetsifikatsiya bo'yicha) */
    float X = (float)(x * c->k), Y = (float)(y * c->k);
    int wind = 0;
    for (int s = 0; s < c->nsub; s++) {
        const sub_t *u = &c->subs[s];
        for (int i = 0; i < u->n && u->n >= 2; i++) {
            pt_t a = c->pts[u->start + i], b = c->pts[u->start + (i + 1) % u->n];
            if ((a.y <= Y) != (b.y <= Y)) {
                float xi = a.x + (Y - a.y) * (b.x - a.x) / (b.y - a.y);
                if (xi > X) wind += b.y > a.y ? 1 : -1;
            }
        }
    }
    return evenodd ? (wind & 1) : wind != 0;
}

/* to'rtburchak — joriy yo'lga tegmasdan */
static void rect_edges(canvas_t *c, ebuf_t *b, double x, double y, double w, double h) {
    pt_t p[4];
    to_dev(c, x, y, &p[0].x, &p[0].y);
    to_dev(c, x + w, y, &p[1].x, &p[1].y);
    to_dev(c, x + w, y + h, &p[2].x, &p[2].y);
    to_dev(c, x, y + h, &p[3].x, &p[3].y);
    b->n = 0;
    eb_poly(b, p, 4, 0);
}

void cv_fill_rect(canvas_t *c, double x, double y, double w, double h) {
    if (!isfinite(x) || !isfinite(y) || !isfinite(w) || !isfinite(h)) return;
    rect_edges(c, &c->eb, x, y, w, h);
    fill_edges(c, &c->eb, 0, &c->st.fill);
}

void cv_stroke_rect(canvas_t *c, double x, double y, double w, double h) {
    if (!isfinite(x) || !isfinite(y) || !isfinite(w) || !isfinite(h)) return;
    int np = c->npts, ns = c->nsub;
    pt_t *sp = c->pts;
    sub_t *ss = c->subs;
    int cp = c->cpts, cs = c->csub;
    c->pts = NULL; c->subs = NULL; c->npts = c->nsub = c->cpts = c->csub = 0;
    cv_rect(c, x, y, w, h);
    cv_stroke(c);
    free(c->pts);
    free(c->subs);
    c->pts = sp; c->subs = ss; c->npts = np; c->nsub = ns; c->cpts = cp; c->csub = cs;
}

void cv_clear_rect(canvas_t *c, double x, double y, double w, double h) {
    if (!isfinite(x) || !isfinite(y) || !isfinite(w) || !isfinite(h)) return;
    const double *m = c->st.m;
    if (m[1] == 0 && m[2] == 0 && !c->st.clip) { /* tez yo'l */
        float x0, y0, x1, y1;
        to_dev(c, x, y, &x0, &y0);
        to_dev(c, x + w, y + h, &x1, &y1);
        if (x0 > x1) { float t = x0; x0 = x1; x1 = t; }
        if (y0 > y1) { float t = y0; y0 = y1; y1 = t; }
        int X0 = (int)floorf(x0 + 0.5f), Y0 = (int)floorf(y0 + 0.5f), X1 = (int)floorf(x1 + 0.5f), Y1 = (int)floorf(y1 + 0.5f);
        if (X0 < 0) X0 = 0;
        if (Y0 < 0) Y0 = 0;
        if (X1 > c->w) X1 = c->w;
        if (Y1 > c->h) Y1 = c->h;
        for (int yy = Y0; yy < Y1; yy++) memset(c->px + (size_t)yy * c->w + X0, 0, (size_t)(X1 > X0 ? X1 - X0 : 0) * 4);
        c->gen++;
        return;
    }
    cv_paint_t black = { .kind = CV_PAINT_COLOR, .color = 0xFF000000u };
    rect_edges(c, &c->eb, x, y, w, h);
    pctx_t px = { .p = &black, .alpha = 1, .op = CV_OP_DEST_OUT };
    raster(c, &c->eb, 0, &px);
}

/* ---------- affin nusxalash (rasm va matn) ---------- */
typedef uint32_t (*sampler_t)(const void *ud, float u, float v, float *cov);

typedef struct { const uint32_t *px; int w, h; float sx, sy, sw, sh; } img_samp_t;
typedef struct { const uint8_t *m; int w, h; uint32_t color; } mask_samp_t;
typedef struct { const uint8_t *m; int w, h; pctx_t *pc; } mask_paint_t;

static uint32_t samp_img(const void *ud, float u, float v, float *cov) {
    const img_samp_t *s = ud;
    float fx = s->sx + u * s->sw - 0.5f, fy = s->sy + v * s->sh - 0.5f;
    int x0 = (int)floorf(fx), y0 = (int)floorf(fy);
    float tx = fx - x0, ty = fy - y0;
    float acc[4] = { 0, 0, 0, 0 }, wsum = 0;
    for (int k = 0; k < 4; k++) {
        int xx = x0 + (k & 1), yy = y0 + (k >> 1);
        if (xx < 0) xx = 0;
        if (yy < 0) yy = 0;
        if (xx >= s->w) xx = s->w - 1;
        if (yy >= s->h) yy = s->h - 1;
        float w = ((k & 1) ? tx : 1 - tx) * ((k >> 1) ? ty : 1 - ty);
        uint32_t p = s->px[(size_t)yy * s->w + xx];
        float a = (p >> 24) / 255.0f * w;
        acc[0] += ((p >> 16) & 255) * a;
        acc[1] += ((p >> 8) & 255) * a;
        acc[2] += (p & 255) * a;
        acc[3] += a;
        wsum += w;
    }
    (void)wsum;
    *cov = 1;
    if (acc[3] <= 0) return 0;
    uint32_t r = (uint32_t)(acc[0] / acc[3] + 0.5f), g = (uint32_t)(acc[1] / acc[3] + 0.5f), b = (uint32_t)(acc[2] / acc[3] + 0.5f);
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    return (uint32_t)(acc[3] * 255 + 0.5f) << 24 | r << 16 | g << 8 | b;
}

static float mask_at(const uint8_t *m, int w, int h, float fx, float fy) {
    fx -= 0.5f;
    fy -= 0.5f;
    int x0 = (int)floorf(fx), y0 = (int)floorf(fy);
    float tx = fx - x0, ty = fy - y0, r = 0;
    for (int k = 0; k < 4; k++) {
        int xx = x0 + (k & 1), yy = y0 + (k >> 1);
        if (xx < 0 || yy < 0 || xx >= w || yy >= h) continue;
        r += m[(size_t)yy * w + xx] * ((k & 1) ? tx : 1 - tx) * ((k >> 1) ? ty : 1 - ty);
    }
    return r / 255.0f;
}

/* Foydalanuvchi to'rtburchagi (ux, uy, uw, uh) ni ekranga akslantiradi; har piksel uchun
 * samp (u, v ∈ [0,1)) rang va qoplamani beradi. color_from_paint — rang bo'yoqdan olinadi. */
static void blit_affine(canvas_t *c, double ux, double uy, double uw, double uh, sampler_t samp, const void *ud,
                        pctx_t *paint) {
    if (!(uw > 0) || !(uh > 0) || !c->px) return;
    double im[6];
    if (!inv_m(c, im)) return;
    float xs[4], ys[4];
    to_dev(c, ux, uy, &xs[0], &ys[0]);
    to_dev(c, ux + uw, uy, &xs[1], &ys[1]);
    to_dev(c, ux + uw, uy + uh, &xs[2], &ys[2]);
    to_dev(c, ux, uy + uh, &xs[3], &ys[3]);
    float mnx = xs[0], mxx = xs[0], mny = ys[0], mxy = ys[0];
    for (int i = 1; i < 4; i++) {
        if (xs[i] < mnx) mnx = xs[i];
        if (xs[i] > mxx) mxx = xs[i];
        if (ys[i] < mny) mny = ys[i];
        if (ys[i] > mxy) mxy = ys[i];
    }
    int X0 = (int)floorf(mnx), X1 = (int)ceilf(mxx), Y0 = (int)floorf(mny), Y1 = (int)ceilf(mxy);
    if (X0 < 0) X0 = 0;
    if (Y0 < 0) Y0 = 0;
    if (X1 > c->w) X1 = c->w;
    if (Y1 > c->h) Y1 = c->h;
    float ga = (float)c->st.alpha;
    for (int y = Y0; y < Y1; y++) {
        uint32_t *row = c->px + (size_t)y * c->w;
        const uint8_t *crow = c->st.clip ? c->st.clip + (size_t)y * c->w : NULL;
        for (int x = X0; x < X1; x++) {
            double X = x + 0.5, Y = y + 0.5;
            double px = im[0] * X + im[2] * Y + im[4], py = im[1] * X + im[3] * Y + im[5];
            double u = (px - ux) / uw, v = (py - uy) / uh;
            if (u < 0 || v < 0 || u >= 1 || v >= 1) continue;
            float cov;
            uint32_t col = samp(ud, (float)u, (float)v, &cov);
            if (paint) col = paint_at(paint, x, y);
            float a = cov * ga;
            if (crow) a *= crow[x] / 255.0f;
            if (a <= 0.001f) continue;
            comp(&row[x], col, a, c->st.op);
        }
    }
    c->gen++;
}

void cv_draw_image(canvas_t *c, const uint32_t *src, int sw, int sh, double sx, double sy, double sww, double shh,
                   double dx, double dy, double dw, double dh) {
    if (!src || sw <= 0 || sh <= 0) return;
    if (!isfinite(sx) || !isfinite(sy) || !isfinite(sww) || !isfinite(shh) || !isfinite(dx) || !isfinite(dy) ||
        !isfinite(dw) || !isfinite(dh))
        return;
    if (dw < 0) { dx += dw; dw = -dw; }
    if (dh < 0) { dy += dh; dh = -dh; }
    if (sww < 0) { sx += sww; sww = -sww; }
    if (shh < 0) { sy += shh; shh = -shh; }
    img_samp_t s = { src, sw, sh, (float)sx, (float)sy, (float)sww, (float)shh };
    blit_affine(c, dx, dy, dw, dh, samp_img, &s, NULL);
}

static uint32_t samp_mask(const void *ud, float u, float v, float *cov) {
    const mask_samp_t *s = ud;
    *cov = mask_at(s->m, s->w, s->h, u * s->w, v * s->h);
    return 0xFF000000u;
}

static int text_px(canvas_t *c, double *scale) {
    double sc = dev_scale(c);
    if (sc < 0.01) sc = 0.01;
    double size = c->st.font_px * sc;
    if (size > 400) size = 400;
    if (size < 1) size = 1;
    *scale = size / c->st.font_px;
    return (int)(size + 0.5);
}

double cv_measure(canvas_t *c, const char *s) {
    if (!s) return 0;
    int size = (int)(c->st.font_px * 4 + 0.5); /* aniqlik uchun katta o'lchamda */
    if (size > 1000) size = 1000;
    if (size < 1) size = 1;
    return text_width((font_weight_t)c->st.weight, size, s) * c->st.font_px / size;
}

void cv_text(canvas_t *c, const char *str, double x, double y, double max_w, int stroke) {
    if (!str || !*str || !isfinite(x) || !isfinite(y)) return;
    (void)stroke;
    double scale;
    int size = text_px(c, &scale);
    font_weight_t f = (font_weight_t)c->st.weight;
    int tw = text_width(f, size, str);
    int asc, desc, bo = text_baseline(f, size, &asc, &desc);
    int th = (int)(size * 1.2f) + 2;
    if (tw <= 0 || tw > 16384) return;
    surface_t s = { tw + 2, th, tw + 2, calloc((size_t)(tw + 2) * th, 4), { 0, 0, tw + 2, th } };
    if (!s.px) return;
    text_draw(&s, f, size, 1, 0, 0xFFFFFFFFu, str);
    uint8_t *m = malloc((size_t)s.w * th);
    if (!m) { free(s.px); return; }
    for (int i = 0; i < s.w * th; i++) m[i] = (uint8_t)((s.px[i] >> 16) & 255);
    free(s.px);
    double uw = s.w / scale, uh = th / scale;
    double tw_u = tw / scale;
    if (max_w > 0 && tw_u > max_w) { uw *= max_w / tw_u; tw_u = max_w; }
    double x0 = x;
    if (c->st.align == CV_ALIGN_CENTER) x0 -= tw_u / 2;
    else if (c->st.align == CV_ALIGN_END) x0 -= tw_u;
    double base_y = y;
    double a_u = asc / scale, d_u = desc / scale;
    if (c->st.base == CV_BASE_TOP) base_y = y + a_u;
    else if (c->st.base == CV_BASE_MIDDLE) base_y = y + (a_u - d_u) / 2;
    else if (c->st.base == CV_BASE_BOTTOM) base_y = y - d_u;
    double top = base_y - bo / scale;
    mask_samp_t ms = { m, s.w, th, 0 };
    pctx_t pc = { .p = stroke ? &c->st.stroke : &c->st.fill, .alpha = 1, .op = c->st.op };
    if (pc.p->kind != CV_PAINT_COLOR) inv_m(c, pc.im);
    blit_affine(c, x0 - 1 / scale * (uw / (s.w / scale)), top, uw, uh, samp_mask, &ms, &pc);
    free(m);
}

/* ---------- piksellar ---------- */
void cv_get_image(const canvas_t *c, int x, int y, int w, int h, uint8_t *out) {
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) {
            uint8_t *o = out + ((size_t)j * w + i) * 4;
            long cx = x + i, cy = y + j;
            if (cx < 0 || cy < 0 || cx >= c->cw || cy >= c->ch || !c->px) { memset(o, 0, 4); continue; }
            int bx = (int)((cx + 0.5) * c->k), by = (int)((cy + 0.5) * c->k);
            if (bx >= c->w) bx = c->w - 1;
            if (by >= c->h) by = c->h - 1;
            uint32_t p = c->px[(size_t)by * c->w + bx];
            o[0] = (uint8_t)(p >> 16);
            o[1] = (uint8_t)(p >> 8);
            o[2] = (uint8_t)p;
            o[3] = (uint8_t)(p >> 24);
        }
}

void cv_put_image(canvas_t *c, const uint8_t *rgba, int w, int h, int dx, int dy) {
    if (!c->px) return;
    for (int j = 0; j < h; j++) {
        long cy = (long)dy + j;
        if (cy < 0 || cy >= c->ch) continue;
        int by0 = (int)(cy * c->k), by1 = (int)((cy + 1) * c->k);
        if (by1 <= by0) by1 = by0 + 1;
        if (by1 > c->h) by1 = c->h;
        for (int i = 0; i < w; i++) {
            long cx = (long)dx + i;
            if (cx < 0 || cx >= c->cw) continue;
            const uint8_t *s = rgba + ((size_t)j * w + i) * 4;
            uint32_t p = s[3] ? (uint32_t)s[3] << 24 | (uint32_t)s[0] << 16 | (uint32_t)s[1] << 8 | s[2] : 0;
            int bx0 = (int)(cx * c->k), bx1 = (int)((cx + 1) * c->k);
            if (bx1 <= bx0) bx1 = bx0 + 1;
            if (bx1 > c->w) bx1 = c->w;
            for (int yy = by0; yy < by1; yy++)
                for (int xx = bx0; xx < bx1; xx++) c->px[(size_t)yy * c->w + xx] = p;
        }
    }
    c->gen++;
}
