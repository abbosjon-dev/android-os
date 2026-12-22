/* Nur OS — SVG rasmlarini chizish. Qarang: svg.h. */
#include "svg.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "canvas.h"
#include "css.h"
#include "font.h"

#define MAX_NODES 20000
#define MAX_ATTRS 32
#define MAX_RULES 256
#define MAX_DEPTH 48

/* ---------- XML daraxti ---------- */
typedef struct {
    const char *tag;
    int parent, first, last, next;
    int na;
    const char *an[MAX_ATTRS], *av[MAX_ATTRS];
    char *text;   /* matn (text/tspan/style uchun), malloc */
    int tlen;
} node_t;

typedef struct {
    char sel[64];        /* "tag", ".cls", "#id" */
    char decl[512];
} rule_t;

typedef struct {
    char *buf;
    node_t *n;
    int nn, cn;
    rule_t *rules;
    int nrules;
    uint32_t color;      /* currentColor (tashqaridan) */
    canvas_t *cv;
    int depth;
    float vw, vh;        /* joriy viewport (% uchun) */
} doc_t;

static int add_node(doc_t *d, const char *tag, int parent) {
    if (d->nn >= MAX_NODES) return -1;
    if (d->nn == d->cn) {
        int nc = d->cn ? d->cn * 2 : 64;
        node_t *nn = realloc(d->n, sizeof(node_t) * (size_t)nc);
        if (!nn) return -1;
        d->n = nn;
        d->cn = nc;
    }
    node_t *x = &d->n[d->nn];
    memset(x, 0, sizeof(*x));
    x->tag = tag;
    x->parent = parent;
    x->first = x->last = x->next = -1;
    if (parent >= 0) {
        node_t *p = &d->n[parent];
        if (p->last >= 0) d->n[p->last].next = d->nn;
        else p->first = d->nn;
        p->last = d->nn;
    }
    return d->nn++;
}

/* &amp; va boshqalarni joyida ochadi; yangi uzunlik */
static int unescape(char *s, int n) {
    int o = 0;
    for (int i = 0; i < n; i++) {
        if (s[i] != '&') { s[o++] = s[i]; continue; }
        const char *e = memchr(s + i, ';', (size_t)(n - i > 12 ? 12 : n - i));
        if (!e) { s[o++] = s[i]; continue; }
        int k = (int)(e - (s + i));
        unsigned long cp = 0;
        if (k == 4 && !strncmp(s + i, "&amp", 4)) cp = '&';
        else if (k == 3 && !strncmp(s + i, "&lt", 3)) cp = '<';
        else if (k == 3 && !strncmp(s + i, "&gt", 3)) cp = '>';
        else if (k == 5 && !strncmp(s + i, "&quot", 5)) cp = '"';
        else if (k == 5 && !strncmp(s + i, "&apos", 5)) cp = '\'';
        else if (k == 5 && !strncmp(s + i, "&nbsp", 5)) cp = 0xA0;
        else if (k > 2 && s[i + 1] == '#') {
            char tmp[16];
            memcpy(tmp, s + i + 2, (size_t)(k - 2));
            tmp[k - 2] = 0;
            cp = (tmp[0] == 'x' || tmp[0] == 'X') ? strtoul(tmp + 1, NULL, 16) : strtoul(tmp, NULL, 10);
            if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp < 0xE000)) cp = 0xFFFD;
        } else { s[o++] = s[i]; continue; }
        if (cp < 0x80) s[o++] = (char)cp;
        else if (cp < 0x800) { s[o++] = (char)(0xC0 | cp >> 6); s[o++] = (char)(0x80 | (cp & 63)); }
        else if (cp < 0x10000) {
            s[o++] = (char)(0xE0 | cp >> 12); s[o++] = (char)(0x80 | ((cp >> 6) & 63)); s[o++] = (char)(0x80 | (cp & 63));
        } else {
            s[o++] = (char)(0xF0 | cp >> 18); s[o++] = (char)(0x80 | ((cp >> 12) & 63));
            s[o++] = (char)(0x80 | ((cp >> 6) & 63)); s[o++] = (char)(0x80 | (cp & 63));
        }
        i += k;
    }
    return o;
}

static void append_text(node_t *x, const char *s, int n) {
    if (n <= 0 || x->tlen > 65536) return;
    char *t = realloc(x->text, (size_t)x->tlen + (size_t)n + 1);
    if (!t) return;
    memcpy(t + x->tlen, s, (size_t)n);
    x->tlen += n;
    t[x->tlen] = 0;
    x->text = t;
}

static const char *strip_ns(const char *t) {
    const char *c = strchr(t, ':');
    return c && !strncmp(t, "svg:", 4) ? c + 1 : t;
}

static int text_holder(const char *tag) { return !strcmp(tag, "text") || !strcmp(tag, "tspan") || !strcmp(tag, "style"); }

/* buf — o'zgartiriladigan nusxa (NUL bilan). Ildiz — birinchi <svg>. */
static int parse_xml(doc_t *d) {
    char *p = d->buf;
    int cur = -1, root = -1;
    while (*p) {
        if (*p != '<') {
            char *e = strchr(p, '<');
            int n = e ? (int)(e - p) : (int)strlen(p);
            if (cur >= 0 && text_holder(d->n[cur].tag)) {
                n = unescape(p, n);
                /* tspan matni ota text ga ham qo'shiladi */
                int t = cur;
                while (t >= 0 && text_holder(d->n[t].tag)) {
                    if (!strcmp(d->n[t].tag, "text") || !strcmp(d->n[t].tag, "style")) { append_text(&d->n[t], p, n); break; }
                    t = d->n[t].parent;
                }
            }
            if (!e) break;
            p = e;
            continue;
        }
        if (!strncmp(p, "<!--", 4)) { char *e = strstr(p + 4, "-->"); if (!e) break; p = e + 3; continue; }
        if (!strncmp(p, "<![CDATA[", 9)) {
            char *s = p + 9, *e = strstr(s, "]]>");
            if (!e) break;
            if (cur >= 0 && (!strcmp(d->n[cur].tag, "style") || !strcmp(d->n[cur].tag, "text"))) append_text(&d->n[cur], s, (int)(e - s));
            p = e + 3;
            continue;
        }
        if (p[1] == '?' || p[1] == '!') { char *e = strchr(p, '>'); if (!e) break; p = e + 1; continue; }
        if (p[1] == '/') {
            char *e = strchr(p, '>');
            if (!e) break;
            *e = 0;
            const char *nm = strip_ns(p + 2);
            int k = cur;
            while (k >= 0 && strcmp(d->n[k].tag, nm)) k = d->n[k].parent;
            if (k >= 0) cur = d->n[k].parent;
            p = e + 1;
            if (k == root && root >= 0) break;
            continue;
        }
        /* ochuvchi teg */
        char *q = p + 1;
        char *nm = q;
        while (*q && !isspace((unsigned char)*q) && *q != '>' && *q != '/') q++;
        char endc = *q;
        *q = 0;
        nm = (char *)strip_ns(nm);
        if (root < 0 && strcmp(nm, "svg")) { /* svg dan oldingi narsalar */
            *q = endc;
            char *e = strchr(q, '>');
            if (!e) break;
            p = e + 1;
            continue;
        }
        int id = add_node(d, nm, cur);
        if (id < 0) return root;
        if (root < 0) root = id;
        if (endc) q++;
        else { p = q; break; }
        int self = endc == '/';
        if (endc == '>') { cur = id; p = q; continue; }
        /* atributlar */
        node_t *x = &d->n[id];
        for (;;) {
            while (*q && isspace((unsigned char)*q)) q++;
            if (!*q) { p = q; goto done; }
            if (*q == '>') { q++; break; }
            if (*q == '/') { self = 1; q++; continue; }
            char *an = q;
            while (*q && !isspace((unsigned char)*q) && *q != '=' && *q != '>' && *q != '/') q++;
            char *ae = q;
            while (*q && isspace((unsigned char)*q)) q++;
            char *av = NULL;
            if (ae == an) { if (*q && *q != '>' && *q != '/') q++; continue; }
            if (*q != '=') continue; /* qiymatsiz atribut — SVG da ahamiyatsiz */
            {
                q++;
                while (*q && isspace((unsigned char)*q)) q++;
                if (*q == '"' || *q == '\'') {
                    char qc = *q++;
                    av = q;
                    char *e = strchr(q, qc);
                    if (!e) { p = q + strlen(q); goto done; }
                    int n = unescape(av, (int)(e - av));
                    av[n] = 0;
                    q = e + 1;
                } else {
                    av = q;
                    while (*q && !isspace((unsigned char)*q) && *q != '>') q++;
                    if (*q == '>') { *q = 0; q++; *ae = 0; if (x->na < MAX_ATTRS) { x->an[x->na] = an; x->av[x->na++] = av; } goto tag_end; }
                    if (*q) *q++ = 0;
                }
            }
            *ae = 0;
            if (x->na < MAX_ATTRS) {
                const char *nn = an;
                if (!strncmp(nn, "xlink:", 6)) nn += 6;
                x->an[x->na] = nn;
                x->av[x->na++] = av ? av : "";
            }
        }
    tag_end:
        if (!self) cur = id;
        p = q;
    }
done:
    return root;
}

static const char *attr(const node_t *x, const char *name) {
    for (int i = 0; i < x->na; i++)
        if (!strcmp(x->an[i], name)) return x->av[i];
    return NULL;
}

static int find_id(doc_t *d, const char *id) {
    if (!id) return -1;
    for (int i = 0; i < d->nn; i++) {
        const char *v = attr(&d->n[i], "id");
        if (v && !strcmp(v, id)) return i;
    }
    return -1;
}

/* url(#id) yoki #id → id (buf ga) */
static int ref_id(const char *v, char *buf, int n) {
    if (!v) return 0;
    while (isspace((unsigned char)*v)) v++;
    if (!strncmp(v, "url(", 4)) {
        v += 4;
        while (*v == ' ' || *v == '\'' || *v == '"') v++;
    }
    if (*v != '#') return 0;
    v++;
    int k = 0;
    while (*v && *v != ')' && *v != '\'' && *v != '"' && !isspace((unsigned char)*v) && k < n - 1) buf[k++] = *v++;
    buf[k] = 0;
    return k > 0;
}

/* ---------- <style> qoidalari ---------- */
static void parse_style_sheet(doc_t *d, const char *s) {
    while (s && *s && d->nrules < MAX_RULES) {
        const char *ob = strchr(s, '{');
        if (!ob) break;
        const char *cb = strchr(ob, '}');
        if (!cb) break;
        if (*s == '@') { s = cb + 1; continue; } /* @media va h.k. — o'tkazib yuboriladi */
        const char *a = s;
        while (a < ob) {
            const char *c = memchr(a, ',', (size_t)(ob - a));
            const char *e = c ? c : ob;
            const char *x0 = a, *x1 = e;
            while (x0 < x1 && isspace((unsigned char)*x0)) x0++;
            while (x1 > x0 && isspace((unsigned char)x1[-1])) x1--;
            /* oxirgi oddiy selektor (avlod selektorlari soddalashtiriladi) */
            const char *sp = x1;
            while (sp > x0 && !isspace((unsigned char)sp[-1]) && sp[-1] != '>') sp--;
            int n = (int)(x1 - sp);
            if (n > 0 && n < 64 && d->nrules < MAX_RULES) {
                rule_t *r = &d->rules[d->nrules++];
                memcpy(r->sel, sp, (size_t)n);
                r->sel[n] = 0;
                int dl = (int)(cb - ob - 1);
                if (dl > 511) dl = 511;
                memcpy(r->decl, ob + 1, (size_t)dl);
                r->decl[dl] = 0;
            }
            if (!c) break;
            a = c + 1;
        }
        s = cb + 1;
    }
}

static int rule_match(const rule_t *r, const node_t *x) {
    const char *s = r->sel;
    if (s[0] == '*' && !s[1]) return 1;
    /* tag.cls yoki .cls.cls2 yoki #id */
    const char *p = s;
    if (*p != '.' && *p != '#') {
        int n = (int)strcspn(p, ".#");
        if ((int)strlen(x->tag) != n || strncmp(x->tag, p, (size_t)n)) return 0;
        p += n;
    }
    while (*p) {
        char k = *p++;
        int n = (int)strcspn(p, ".#");
        if (n <= 0) return 0;
        if (k == '#') {
            const char *id = attr(x, "id");
            if (!id || (int)strlen(id) != n || strncmp(id, p, (size_t)n)) return 0;
        } else if (k == '.') {
            const char *cl = attr(x, "class");
            int ok = 0;
            while (cl && *cl) {
                while (isspace((unsigned char)*cl)) cl++;
                int m = (int)strcspn(cl, " \t\n\r");
                if (m == n && !strncmp(cl, p, (size_t)n)) { ok = 1; break; }
                cl += m;
            }
            if (!ok) return 0;
        } else return 0;
        p += n;
    }
    return 1;
}

/* ---------- Uslub ---------- */
enum { P_NONE, P_COLOR, P_URL, P_CURRENT };
typedef struct {
    int kind;
    uint32_t color;
    char ref[64];
} paint_t;

typedef struct {
    paint_t fill, stroke;
    float sw, miter, fop, sop, font_size;
    int cap, join, evenodd, weight, anchor, hidden, visible;
    uint32_t color;
} style_t;

static float num(const char **pp) {
    const char *p = *pp;
    while (*p && (isspace((unsigned char)*p) || *p == ',')) p++;
    char *e;
    float v = strtof(p, &e);
    if (e == p) { *pp = p; return NAN; }
    *pp = e;
    return v;
}

/* uzunlik: px, %, em, pt, mm, cm, in; ref — % uchun */
static float length(const char *v, float ref, float em, float def) {
    if (!v) return def;
    const char *p = v;
    float x = num(&p);
    if (!isfinite(x)) return def;
    while (*p == ' ') p++;
    if (*p == '%') return x * ref / 100.0f;
    if (!strncmp(p, "em", 2)) return x * em;
    if (!strncmp(p, "rem", 3)) return x * 16;
    if (!strncmp(p, "pt", 2)) return x * 4.0f / 3.0f;
    if (!strncmp(p, "pc", 2)) return x * 16;
    if (!strncmp(p, "mm", 2)) return x * 3.7795f;
    if (!strncmp(p, "cm", 2)) return x * 37.795f;
    if (!strncmp(p, "in", 2)) return x * 96;
    return x;
}

static void parse_paint(paint_t *pt, const char *v, const style_t *st) {
    while (isspace((unsigned char)*v)) v++;
    if (!strncasecmp(v, "none", 4) || !strncasecmp(v, "transparent", 11)) { pt->kind = P_NONE; return; }
    if (!strncasecmp(v, "currentColor", 12)) { pt->kind = P_CURRENT; return; }
    if (!strncasecmp(v, "inherit", 7)) return;
    if (!strncmp(v, "url(", 4)) {
        if (ref_id(v, pt->ref, sizeof(pt->ref))) pt->kind = P_URL;
        /* zaxira rang: url(#x) red */
        const char *c = strchr(v, ')');
        if (c) {
            c++;
            while (isspace((unsigned char)*c)) c++;
            uint32_t col;
            if (*c && css_color(c, (int)strlen(c), &col)) { pt->color = col; if (pt->kind != P_URL) pt->kind = P_COLOR; }
        }
        return;
    }
    uint32_t col;
    if (css_color(v, (int)strlen(v), &col)) { pt->kind = P_COLOR; pt->color = col; }
    (void)st;
}

static float clamp01(float v) { return !(v > 0) ? 0 : v > 1 ? 1 : v; }

static float opacity_val(const char *v) {
    const char *p = v;
    float x = num(&p);
    if (!isfinite(x)) return 1;
    if (*p == '%') x /= 100;
    return clamp01(x);
}

/* bitta xususiyat; op — element opacity sini yig'ish uchun */
static void prop(style_t *st, float *op, const char *k, int kn, const char *v) {
#define K(s) (kn == (int)strlen(s) && !strncmp(k, s, (size_t)kn))
    if (K("fill")) parse_paint(&st->fill, v, st);
    else if (K("stroke")) parse_paint(&st->stroke, v, st);
    else if (K("stroke-width")) { float w = length(v, 100, st->font_size, -1); if (w >= 0 && w < 1e5f) st->sw = w; }
    else if (K("stroke-linecap")) st->cap = !strncmp(v, "round", 5) ? CV_CAP_ROUND : !strncmp(v, "square", 6) ? CV_CAP_SQUARE : CV_CAP_BUTT;
    else if (K("stroke-linejoin")) st->join = !strncmp(v, "round", 5) ? CV_JOIN_ROUND : !strncmp(v, "bevel", 5) ? CV_JOIN_BEVEL : CV_JOIN_MITER;
    else if (K("stroke-miterlimit")) { const char *p = v; float m = num(&p); if (m >= 1 && m < 1000) st->miter = m; }
    else if (K("fill-opacity")) st->fop = opacity_val(v);
    else if (K("stroke-opacity")) st->sop = opacity_val(v);
    else if (K("opacity")) { if (op) *op *= opacity_val(v); }
    else if (K("fill-rule")) st->evenodd = !strncmp(v, "evenodd", 7);
    else if (K("color")) { uint32_t c; if (css_color(v, (int)strlen(v), &c)) st->color = c; }
    else if (K("display")) { if (!strncmp(v, "none", 4)) st->hidden = 1; }
    else if (K("visibility")) st->visible = strncmp(v, "hidden", 6) && strncmp(v, "collapse", 8);
    else if (K("font-size")) { float f = length(v, st->font_size, st->font_size, -1); if (f > 0 && f < 2000) st->font_size = f; }
    else if (K("font-weight")) {
        int w = !strncmp(v, "bold", 4) ? 700 : !strncmp(v, "normal", 6) ? 400 : atoi(v);
        st->weight = w >= 650 ? FONT_SEMIBOLD : w >= 550 ? FONT_MEDIUM : w > 0 && w <= 300 ? FONT_LIGHT : FONT_REGULAR;
    } else if (K("text-anchor")) st->anchor = !strncmp(v, "middle", 6) ? CV_ALIGN_CENTER : !strncmp(v, "end", 3) ? CV_ALIGN_END : CV_ALIGN_START;
#undef K
}

static void decls(style_t *st, float *op, const char *s) {
    while (s && *s) {
        const char *c = strchr(s, ':');
        if (!c) break;
        const char *e = strchr(c, ';');
        const char *k0 = s, *k1 = c;
        while (k0 < k1 && isspace((unsigned char)*k0)) k0++;
        while (k1 > k0 && isspace((unsigned char)k1[-1])) k1--;
        char v[256];
        int n = e ? (int)(e - c - 1) : (int)strlen(c + 1);
        if (n > 255) n = 255;
        memcpy(v, c + 1, (size_t)n);
        v[n] = 0;
        char *vs = v;
        while (isspace((unsigned char)*vs)) vs++;
        char *imp = strstr(vs, "!important");
        if (imp) *imp = 0;
        prop(st, op, k0, (int)(k1 - k0), vs);
        if (!e) break;
        s = e + 1;
    }
}

static const char *const pres_attrs[] = { "fill", "stroke", "stroke-width", "stroke-linecap", "stroke-linejoin",
                                          "stroke-miterlimit", "fill-opacity", "stroke-opacity", "opacity", "fill-rule",
                                          "color", "display", "visibility", "font-size", "font-weight", "text-anchor" };

static void compute_style(doc_t *d, const node_t *x, style_t *st, float *op) {
    for (int i = 0; i < x->na; i++)
        for (size_t k = 0; k < sizeof(pres_attrs) / sizeof(pres_attrs[0]); k++)
            if (!strcmp(x->an[i], pres_attrs[k])) prop(st, op, x->an[i], (int)strlen(x->an[i]), x->av[i]);
    for (int i = 0; i < d->nrules; i++)
        if (rule_match(&d->rules[i], x)) decls(st, op, d->rules[i].decl);
    const char *s = attr(x, "style");
    if (s) decls(st, op, s);
}

/* ---------- transform ---------- */
static void mat_mul(double a[6], const double m[6]) {
    double r[6] = { a[0] * m[0] + a[2] * m[1], a[1] * m[0] + a[3] * m[1], a[0] * m[2] + a[2] * m[3],
                    a[1] * m[2] + a[3] * m[3], a[0] * m[4] + a[2] * m[5] + a[4], a[1] * m[4] + a[3] * m[5] + a[5] };
    memcpy(a, r, sizeof(r));
}

static void parse_transform(const char *s, double out[6]) {
    double m[6] = { 1, 0, 0, 1, 0, 0 };
    while (s && *s) {
        while (*s && (isspace((unsigned char)*s) || *s == ',')) s++;
        const char *nm = s;
        while (isalpha((unsigned char)*s)) s++;
        int nl = (int)(s - nm);
        while (isspace((unsigned char)*s)) s++;
        if (*s != '(' || nl == 0) break;
        s++;
        float a[6];
        int n = 0;
        while (n < 6) {
            float v = num(&s);
            if (!isfinite(v)) break;
            a[n++] = v;
        }
        const char *e = strchr(s, ')');
        if (!e) break;
        s = e + 1;
        double t[6] = { 1, 0, 0, 1, 0, 0 };
        if (nl == 6 && !strncmp(nm, "matrix", 6) && n == 6) for (int i = 0; i < 6; i++) t[i] = a[i];
        else if (nl == 9 && !strncmp(nm, "translate", 9) && n >= 1) { t[4] = a[0]; t[5] = n > 1 ? a[1] : 0; }
        else if (nl == 5 && !strncmp(nm, "scale", 5) && n >= 1) { t[0] = a[0]; t[3] = n > 1 ? a[1] : a[0]; }
        else if (nl == 6 && !strncmp(nm, "rotate", 6) && n >= 1) {
            double r = a[0] * M_PI / 180, c = cos(r), sn = sin(r);
            double cx = n >= 3 ? a[1] : 0, cy = n >= 3 ? a[2] : 0;
            t[0] = c; t[1] = sn; t[2] = -sn; t[3] = c;
            t[4] = cx - c * cx + sn * cy;
            t[5] = cy - sn * cx - c * cy;
        } else if (nl == 5 && !strncmp(nm, "skewX", 5) && n >= 1) t[2] = tan(a[0] * M_PI / 180);
        else if (nl == 5 && !strncmp(nm, "skewY", 5) && n >= 1) t[1] = tan(a[0] * M_PI / 180);
        mat_mul(m, t);
    }
    for (int i = 0; i < 6; i++)
        if (!isfinite(m[i]) || fabs(m[i]) > 1e7) { memcpy(out, (double[6]){ 1, 0, 0, 1, 0, 0 }, sizeof(double) * 6); return; }
    memcpy(out, m, sizeof(m));
}

/* ---------- yo'l chegaralari (gradient objectBoundingBox uchun) ---------- */
typedef struct { float x0, y0, x1, y1; int any; } bbox_t;
static __thread bbox_t bb;
static void bb_add(float x, float y) {
    if (!isfinite(x) || !isfinite(y)) return;
    if (!bb.any) { bb.x0 = bb.x1 = x; bb.y0 = bb.y1 = y; bb.any = 1; return; }
    if (x < bb.x0) bb.x0 = x;
    if (x > bb.x1) bb.x1 = x;
    if (y < bb.y0) bb.y0 = y;
    if (y > bb.y1) bb.y1 = y;
}
static void P_move(canvas_t *c, double x, double y) { cv_move(c, x, y); bb_add((float)x, (float)y); }
static void P_line(canvas_t *c, double x, double y) { cv_line(c, x, y); bb_add((float)x, (float)y); }

/* SVG yoyi (endpoint) → markaz parametrlari */
static void arc_to(canvas_t *c, double x0, double y0, double rx, double ry, double phi_deg, int large, int sweep, double x, double y) {
    if (x0 == x && y0 == y) return;
    rx = fabs(rx);
    ry = fabs(ry);
    if (rx < 1e-9 || ry < 1e-9) { P_line(c, x, y); return; }
    double phi = phi_deg * M_PI / 180, cp = cos(phi), sp = sin(phi);
    double dx = (x0 - x) / 2, dy = (y0 - y) / 2;
    double x1 = cp * dx + sp * dy, y1 = -sp * dx + cp * dy;
    double lam = x1 * x1 / (rx * rx) + y1 * y1 / (ry * ry);
    if (lam > 1) { double s = sqrt(lam); rx *= s; ry *= s; }
    double num_ = rx * rx * ry * ry - rx * rx * y1 * y1 - ry * ry * x1 * x1;
    double den = rx * rx * y1 * y1 + ry * ry * x1 * x1;
    double co = den > 0 ? sqrt(fmax(0, num_ / den)) : 0;
    if (large == sweep) co = -co;
    double cx1 = co * rx * y1 / ry, cy1 = -co * ry * x1 / rx;
    double cx = cp * cx1 - sp * cy1 + (x0 + x) / 2, cy = sp * cx1 + cp * cy1 + (y0 + y) / 2;
    double a0 = atan2((y1 - cy1) / ry, (x1 - cx1) / rx);
    double a1 = atan2((-y1 - cy1) / ry, (-x1 - cx1) / rx);
    double da = a1 - a0;
    if (sweep && da < 0) da += 2 * M_PI;
    if (!sweep && da > 0) da -= 2 * M_PI;
    cv_ellipse(c, cx, cy, rx, ry, phi, a0, a0 + da, !sweep);
    bb_add((float)(cx - rx), (float)(cy - ry));
    bb_add((float)(cx + rx), (float)(cy + ry));
}

static int path_flag(const char **pp) {
    const char *p = *pp;
    while (*p && (isspace((unsigned char)*p) || *p == ',')) p++;
    if (*p == '0' || *p == '1') { *pp = p + 1; return *p - '0'; }
    *pp = p;
    return -1;
}

static void path_data(canvas_t *c, const char *p) {
    double cx = 0, cy = 0, sx = 0, sy = 0, lcx = 0, lcy = 0;
    char cmd = 0, prev = 0;
    int guard = 0;
    while (*p && guard++ < 200000) {
        while (*p && (isspace((unsigned char)*p) || *p == ',')) p++;
        if (!*p) break;
        if (isalpha((unsigned char)*p)) cmd = *p++;
        else if (!cmd) break;
        int rel = islower((unsigned char)cmd);
        char C = (char)toupper((unsigned char)cmd);
        double ox = rel ? cx : 0, oy = rel ? cy : 0;
        if (C == 'Z') {
            cv_close(c);
            cx = sx; cy = sy;
            prev = 'Z';
            cmd = 0;
            continue;
        }
        if (C == 'M' || C == 'L' || C == 'T') {
            float x = num(&p), y = num(&p);
            if (!isfinite(x) || !isfinite(y)) break;
            double X = ox + x, Y = oy + y;
            if (C == 'M') { P_move(c, X, Y); sx = X; sy = Y; cmd = rel ? 'l' : 'L'; }
            else if (C == 'T') {
                double qx = (prev == 'Q' || prev == 'T') ? 2 * cx - lcx : cx, qy = (prev == 'Q' || prev == 'T') ? 2 * cy - lcy : cy;
                cv_quad(c, qx, qy, X, Y);
                bb_add((float)qx, (float)qy);
                bb_add((float)X, (float)Y);
                lcx = qx; lcy = qy;
            } else P_line(c, X, Y);
            cx = X; cy = Y;
            prev = C == 'M' ? 'L' : C;
        } else if (C == 'H') {
            float x = num(&p);
            if (!isfinite(x)) break;
            cx = ox + x;
            P_line(c, cx, cy);
            prev = 'L';
        } else if (C == 'V') {
            float y = num(&p);
            if (!isfinite(y)) break;
            cy = (rel ? cy : 0) + y;
            P_line(c, cx, cy);
            prev = 'L';
        } else if (C == 'C' || C == 'S') {
            double x1, y1;
            if (C == 'C') {
                float a = num(&p), b = num(&p);
                if (!isfinite(a) || !isfinite(b)) break;
                x1 = ox + a; y1 = oy + b;
            } else {
                x1 = (prev == 'C' || prev == 'S') ? 2 * cx - lcx : cx;
                y1 = (prev == 'C' || prev == 'S') ? 2 * cy - lcy : cy;
            }
            float a = num(&p), b = num(&p), e = num(&p), f = num(&p);
            if (!isfinite(a) || !isfinite(b) || !isfinite(e) || !isfinite(f)) break;
            double x2 = ox + a, y2 = oy + b, X = ox + e, Y = oy + f;
            cv_bezier(c, x1, y1, x2, y2, X, Y);
            bb_add((float)x1, (float)y1); bb_add((float)x2, (float)y2); bb_add((float)X, (float)Y);
            lcx = x2; lcy = y2;
            cx = X; cy = Y;
            prev = C;
        } else if (C == 'Q') {
            float a = num(&p), b = num(&p), e = num(&p), f = num(&p);
            if (!isfinite(a) || !isfinite(b) || !isfinite(e) || !isfinite(f)) break;
            double qx = ox + a, qy = oy + b, X = ox + e, Y = oy + f;
            cv_quad(c, qx, qy, X, Y);
            bb_add((float)qx, (float)qy); bb_add((float)X, (float)Y);
            lcx = qx; lcy = qy;
            cx = X; cy = Y;
            prev = 'Q';
        } else if (C == 'A') {
            float rx = num(&p), ry = num(&p), rot = num(&p);
            int la = path_flag(&p), sw = path_flag(&p);
            float x = num(&p), y = num(&p);
            if (!isfinite(rx) || !isfinite(ry) || !isfinite(rot) || la < 0 || sw < 0 || !isfinite(x) || !isfinite(y)) break;
            double X = ox + x, Y = oy + y;
            arc_to(c, cx, cy, rx, ry, rot, la, sw, X, Y);
            cx = X; cy = Y;
            prev = 'A';
        } else break;
    }
}

static void points(canvas_t *c, const char *p, int close) {
    int first = 1;
    for (int g = 0; g < 100000; g++) {
        float x = num(&p), y = num(&p);
        if (!isfinite(x) || !isfinite(y)) break;
        if (first) P_move(c, x, y);
        else P_line(c, x, y);
        first = 0;
    }
    if (close && !first) cv_close(c);
}

/* ---------- gradientlar ---------- */
static float grad_coord(const char *v, float def, int bbox, float ref) {
    if (!v) return def;
    const char *p = v;
    float x = num(&p);
    if (!isfinite(x)) return def;
    if (*p == '%') return bbox ? x / 100 : x * ref / 100;
    return x;
}

/* href orqali meros: atribut topilmasa, havola qilingan gradientdan */
static const char *gattr(doc_t *d, int g, const char *name) {
    for (int k = 0; k < 8 && g >= 0; k++) {
        const char *v = attr(&d->n[g], name);
        if (v) return v;
        char id[64];
        if (!ref_id(attr(&d->n[g], "href"), id, sizeof(id))) return NULL;
        g = find_id(d, id);
    }
    return NULL;
}

static int stops_of(doc_t *d, int g, cv_paint_t *pt, float alpha) {
    for (int k = 0; k < 8 && g >= 0; k++) {
        int n = 0;
        for (int ch = d->n[g].first; ch >= 0 && n < CV_MAX_STOPS; ch = d->n[ch].next) {
            const node_t *s = &d->n[ch];
            if (strcmp(s->tag, "stop")) continue;
            const char *o = attr(s, "offset");
            float off = o ? opacity_val(o) : 0;
            if (o && !strchr(o, '%')) { const char *q = o; float v = num(&q); off = clamp01(v); }
            uint32_t col = 0xFF000000u;
            float so = 1;
            const char *sc = attr(s, "stop-color"), *sop = attr(s, "stop-opacity");
            char buf[128];
            const char *st = attr(s, "style");
            if (st) { /* style="stop-color:…;stop-opacity:…" */
                const char *q = strstr(st, "stop-color");
                if (q && (q = strchr(q, ':'))) {
                    int m = (int)strcspn(q + 1, ";");
                    if (m > 127) m = 127;
                    memcpy(buf, q + 1, (size_t)m);
                    buf[m] = 0;
                    sc = buf;
                }
                q = strstr(st, "stop-opacity");
                if (q && (q = strchr(q, ':'))) so = opacity_val(q + 1);
            }
            if (sc) {
                while (isspace((unsigned char)*sc)) sc++;
                if (!strncasecmp(sc, "currentColor", 12)) col = d->color | 0xFF000000u;
                else css_color(sc, (int)strlen(sc), &col);
            }
            if (sop) so = opacity_val(sop);
            uint32_t a = (uint32_t)((col >> 24) * so * alpha + 0.5f);
            pt->off[n] = n && off < pt->off[n - 1] ? pt->off[n - 1] : off;
            pt->col[n++] = (col & 0xFFFFFFu) | a << 24;
        }
        if (n) { pt->nstop = n; return n; }
        char id[64];
        if (!ref_id(attr(&d->n[g], "href"), id, sizeof(id))) return 0;
        g = find_id(d, id);
    }
    return 0;
}

static void apply_xf(const double m[6], float *x, float *y) {
    float X = (float)(m[0] * *x + m[2] * *y + m[4]), Y = (float)(m[1] * *x + m[3] * *y + m[5]);
    *x = X;
    *y = Y;
}

/* paint → cv_paint; 0 — bo'yalmaydi */
static int make_paint(doc_t *d, const paint_t *p, const style_t *st, float alpha, cv_paint_t *out) {
    memset(out, 0, sizeof(*out));
    if (p->kind == P_NONE) return 0;
    if (p->kind == P_COLOR || p->kind == P_CURRENT) {
        uint32_t c = p->kind == P_CURRENT ? st->color : p->color;
        uint32_t a = (uint32_t)((c >> 24) * alpha + 0.5f);
        if (!a) return 0;
        out->kind = CV_PAINT_COLOR;
        out->color = (c & 0xFFFFFFu) | a << 24;
        return 1;
    }
    int g = find_id(d, p->ref);
    if (g < 0 || (strcmp(d->n[g].tag, "linearGradient") && strcmp(d->n[g].tag, "radialGradient"))) {
        if (p->color >> 24) { out->kind = CV_PAINT_COLOR; out->color = p->color; return 1; }
        return 0;
    }
    if (!stops_of(d, g, out, alpha)) return 0;
    if (out->nstop == 1) { out->kind = CV_PAINT_COLOR; out->color = out->col[0]; return 1; }
    const char *units = gattr(d, g, "gradientUnits");
    int obb = !units || strcmp(units, "userSpaceOnUse");
    float bw = bb.x1 - bb.x0, bh = bb.y1 - bb.y0;
    if (obb && (!bb.any || bw <= 0 || bh <= 0)) { out->kind = CV_PAINT_COLOR; out->color = out->col[out->nstop - 1]; return 1; }
    double gt[6] = { 1, 0, 0, 1, 0, 0 };
    const char *gts = gattr(d, g, "gradientTransform");
    if (gts) parse_transform(gts, gt);
    if (obb) {
        double bm[6] = { bw, 0, 0, bh, bb.x0, bb.y0 };
        mat_mul(bm, gt);
        memcpy(gt, bm, sizeof(gt));
    }
    if (!strcmp(d->n[g].tag, "linearGradient")) {
        out->kind = CV_PAINT_LINEAR;
        out->x0 = grad_coord(gattr(d, g, "x1"), 0, obb, d->vw);
        out->y0 = grad_coord(gattr(d, g, "y1"), 0, obb, d->vh);
        out->x1 = grad_coord(gattr(d, g, "x2"), obb ? 1 : d->vw, obb, d->vw);
        out->y1 = grad_coord(gattr(d, g, "y2"), 0, obb, d->vh);
        apply_xf(gt, &out->x0, &out->y0);
        apply_xf(gt, &out->x1, &out->y1);
    } else {
        out->kind = CV_PAINT_RADIAL;
        float diag = sqrtf((d->vw * d->vw + d->vh * d->vh) / 2);
        float cx = grad_coord(gattr(d, g, "cx"), obb ? 0.5f : d->vw / 2, obb, d->vw);
        float cy = grad_coord(gattr(d, g, "cy"), obb ? 0.5f : d->vh / 2, obb, d->vh);
        float r = grad_coord(gattr(d, g, "r"), obb ? 0.5f : diag / 2, obb, diag);
        float fx = grad_coord(gattr(d, g, "fx"), cx, obb, d->vw), fy = grad_coord(gattr(d, g, "fy"), cy, obb, d->vh);
        /* radiusni transform bilan masshtablaymiz (o'rtacha) */
        float sx = sqrtf((float)(gt[0] * gt[0] + gt[1] * gt[1])), sy = sqrtf((float)(gt[2] * gt[2] + gt[3] * gt[3]));
        float rr = r * (sx + sy) / 2;
        apply_xf(gt, &cx, &cy);
        apply_xf(gt, &fx, &fy);
        out->x0 = fx; out->y0 = fy; out->r0 = 0;
        out->x1 = cx; out->y1 = cy; out->r1 = rr > 0 ? rr : 0;
    }
    return 1;
}

/* ---------- chizish ---------- */
static void render_node(doc_t *d, int id, style_t st, float alpha);

static void render_children(doc_t *d, int id, const style_t *st, float alpha) {
    for (int ch = d->n[id].first; ch >= 0; ch = d->n[ch].next) render_node(d, ch, *st, alpha);
}

/* viewBox → viewport (preserveAspectRatio: xMidYMid meet / none / slice, tekislash) */
static void viewbox_xf(const char *vb, const char *par, float W, float H, double m[6], float *vw, float *vh) {
    m[0] = 1; m[1] = 0; m[2] = 0; m[3] = 1; m[4] = 0; m[5] = 0;
    if (!vb) return;
    const char *p = vb;
    float x = num(&p), y = num(&p), w = num(&p), h = num(&p);
    if (!isfinite(x) || !isfinite(y) || !(w > 0) || !(h > 0)) return;
    *vw = w;
    *vh = h;
    float sx = W / w, sy = H / h;
    int none = par && strstr(par, "none"), slice = par && strstr(par, "slice");
    float ax = 0.5f, ay = 0.5f;
    if (par && !none) {
        if (strstr(par, "xMin")) ax = 0;
        if (strstr(par, "xMax")) ax = 1;
        if (strstr(par, "YMin")) ay = 0;
        if (strstr(par, "YMax")) ay = 1;
    }
    if (!none) {
        float s = slice ? (sx > sy ? sx : sy) : (sx < sy ? sx : sy);
        sx = sy = s;
    }
    m[0] = sx;
    m[3] = sy;
    m[4] = -x * sx + (W - w * sx) * ax;
    m[5] = -y * sy + (H - h * sy) * ay;
}

static void draw_shape(doc_t *d, const style_t *st, float alpha) {
    cv_paint_t p;
    if (!st->visible) return;
    if (make_paint(d, &st->fill, st, alpha * st->fop, &p)) {
        cv_set_paint(d->cv, 0, &p);
        cv_fill(d->cv, st->evenodd);
    }
    if (st->sw > 0 && make_paint(d, &st->stroke, st, alpha * st->sop, &p)) {
        cv_set_paint(d->cv, 1, &p);
        cv_set_line(d->cv, st->sw, st->cap, st->join, st->miter);
        cv_stroke(d->cv);
    }
}

static int skip_tag(const char *t) {
    static const char *const s[] = { "defs", "symbol", "linearGradient", "radialGradient", "clipPath", "mask", "pattern",
                                     "marker", "filter", "style", "title", "desc", "metadata", "foreignObject", "script",
                                     "image", "stop", "switch_" };
    for (size_t i = 0; i < sizeof(s) / sizeof(s[0]); i++)
        if (!strcmp(t, s[i])) return 1;
    return 0;
}

/* matnni joyidagi bo'shliqlarni siqib, chizish */
static void draw_text(doc_t *d, const node_t *x, const style_t *st, float alpha) {
    if (!x->text || !st->visible) return;
    char buf[1024];
    int o = 0, sp = 1;
    for (const char *s = x->text; *s && o < (int)sizeof(buf) - 1; s++) {
        if (isspace((unsigned char)*s)) { if (!sp) buf[o++] = ' '; sp = 1; }
        else { buf[o++] = *s; sp = 0; }
    }
    while (o > 0 && buf[o - 1] == ' ') o--;
    buf[o] = 0;
    if (!o) return;
    /* birinchi tspan koordinatalari (text da bo'lmasa) */
    const char *xs = attr(x, "x"), *ys = attr(x, "y");
    for (int ch = x->first; ch >= 0 && (!xs || !ys); ch = d->n[ch].next)
        if (!strcmp(d->n[ch].tag, "tspan")) {
            if (!xs) xs = attr(&d->n[ch], "x");
            if (!ys) ys = attr(&d->n[ch], "y");
            break;
        }
    float tx = length(xs, d->vw, st->font_size, 0), ty = length(ys, d->vh, st->font_size, 0);
    float dx = length(attr(x, "dx"), d->vw, st->font_size, 0), dy = length(attr(x, "dy"), d->vh, st->font_size, 0);
    cv_set_font(d->cv, st->font_size, st->weight, st->anchor, CV_BASE_ALPHABETIC);
    cv_paint_t p;
    if (make_paint(d, &st->fill, st, alpha * st->fop, &p)) {
        cv_set_paint(d->cv, 0, &p);
        cv_text(d->cv, buf, tx + dx, ty + dy, 0, 0);
    }
}

static void render_node(doc_t *d, int id, style_t st, float alpha) {
    if (d->depth > MAX_DEPTH) return;
    const node_t *x = &d->n[id];
    const char *t = x->tag;
    if (skip_tag(t)) return;
    float op = 1;
    compute_style(d, x, &st, &op);
    if (st.hidden) return;
    alpha *= op;
    if (alpha < 0.004f) return;
    d->depth++;
    canvas_t *c = d->cv;
    cv_save(c);
    const char *tr = attr(x, "transform");
    if (tr) {
        double m[6];
        parse_transform(tr, m);
        cv_transform(c, m, 0);
    }
    float em = st.font_size, vw = d->vw, vh = d->vh, diag = sqrtf((vw * vw + vh * vh) / 2);
#define L(name, ref, def) length(attr(x, name), ref, em, def)
    bb.any = 0;
    if (!strcmp(t, "g") || !strcmp(t, "a")) render_children(d, id, &st, alpha);
    else if (!strcmp(t, "svg")) { /* ichki svg */
        float X = L("x", vw, 0), Y = L("y", vh, 0), W = L("width", vw, vw), H = L("height", vh, vh);
        if (W > 0 && H > 0) {
            double m[6] = { 1, 0, 0, 1, X, Y }, v[6];
            float nvw = W, nvh = H;
            viewbox_xf(attr(x, "viewBox"), attr(x, "preserveAspectRatio"), W, H, v, &nvw, &nvh);
            mat_mul(m, v);
            cv_transform(c, m, 0);
            float ow = d->vw, oh = d->vh;
            d->vw = nvw;
            d->vh = nvh;
            render_children(d, id, &st, alpha);
            d->vw = ow;
            d->vh = oh;
        }
    } else if (!strcmp(t, "use")) {
        char rid[64];
        int r = ref_id(attr(x, "href"), rid, sizeof(rid)) ? find_id(d, rid) : -1;
        if (r >= 0 && r != id) {
            /* tsikl: ota-bobolarda bo'lsa chizilmaydi */
            int cyc = 0;
            for (int a = d->n[id].parent; a >= 0; a = d->n[a].parent) if (a == r) cyc = 1;
            if (!cyc) {
                double m[6] = { 1, 0, 0, 1, L("x", vw, 0), L("y", vh, 0) };
                cv_transform(c, m, 0);
                if (!strcmp(d->n[r].tag, "symbol")) {
                    float W = L("width", vw, vw), H = L("height", vh, vh);
                    double v[6];
                    float nvw = W, nvh = H;
                    viewbox_xf(attr(&d->n[r], "viewBox"), attr(&d->n[r], "preserveAspectRatio"), W, H, v, &nvw, &nvh);
                    cv_transform(c, v, 0);
                    float ow = d->vw, oh = d->vh;
                    d->vw = nvw;
                    d->vh = nvh;
                    style_t s2 = st;
                    float op2 = 1;
                    compute_style(d, &d->n[r], &s2, &op2);
                    render_children(d, r, &s2, alpha * op2);
                    d->vw = ow;
                    d->vh = oh;
                } else {
                    /* defs ichidagi element ham chiziladi: skip_tag ni chetlab o'tmaymiz, faqat ota defs */
                    render_node(d, r, st, alpha);
                }
            }
        }
    } else if (!strcmp(t, "rect")) {
        float X = L("x", vw, 0), Y = L("y", vh, 0), W = L("width", vw, 0), H = L("height", vh, 0);
        const char *rxs = attr(x, "rx"), *rys = attr(x, "ry");
        float rx = length(rxs, vw, em, -1), ry = length(rys, vh, em, -1);
        if (rx < 0) rx = ry;
        if (ry < 0) ry = rx;
        if (rx < 0) rx = ry = 0;
        if (rx > W / 2) rx = W / 2;
        if (ry > H / 2) ry = H / 2;
        if (W > 0 && H > 0) {
            cv_begin(c);
            if (rx > 0 && ry > 0) {
                P_move(c, X + rx, Y);
                P_line(c, X + W - rx, Y);
                cv_ellipse(c, X + W - rx, Y + ry, rx, ry, 0, -M_PI / 2, 0, 0);
                P_line(c, X + W, Y + H - ry);
                cv_ellipse(c, X + W - rx, Y + H - ry, rx, ry, 0, 0, M_PI / 2, 0);
                P_line(c, X + rx, Y + H);
                cv_ellipse(c, X + rx, Y + H - ry, rx, ry, 0, M_PI / 2, M_PI, 0);
                P_line(c, X, Y + ry);
                cv_ellipse(c, X + rx, Y + ry, rx, ry, 0, M_PI, M_PI * 1.5, 0);
                cv_close(c);
            } else {
                P_move(c, X, Y); P_line(c, X + W, Y); P_line(c, X + W, Y + H); P_line(c, X, Y + H);
                cv_close(c);
            }
            draw_shape(d, &st, alpha);
        }
    } else if (!strcmp(t, "circle") || !strcmp(t, "ellipse")) {
        float cx = L("cx", vw, 0), cy = L("cy", vh, 0), rx, ry;
        if (t[0] == 'c') rx = ry = L("r", diag, 0);
        else { rx = L("rx", vw, -1); ry = L("ry", vh, -1); if (rx < 0) rx = ry; if (ry < 0) ry = rx; }
        if (rx > 0 && ry > 0) {
            cv_begin(c);
            P_move(c, cx + rx, cy);
            cv_ellipse(c, cx, cy, rx, ry, 0, 0, 2 * M_PI, 0);
            cv_close(c);
            bb_add(cx - rx, cy - ry);
            bb_add(cx + rx, cy + ry);
            draw_shape(d, &st, alpha);
        }
    } else if (!strcmp(t, "line")) {
        cv_begin(c);
        P_move(c, L("x1", vw, 0), L("y1", vh, 0));
        P_line(c, L("x2", vw, 0), L("y2", vh, 0));
        style_t s2 = st;
        s2.fill.kind = P_NONE;
        draw_shape(d, &s2, alpha);
    } else if (!strcmp(t, "polyline") || !strcmp(t, "polygon")) {
        const char *pts = attr(x, "points");
        if (pts) {
            cv_begin(c);
            points(c, pts, t[4] == 'g');
            draw_shape(d, &st, alpha);
        }
    } else if (!strcmp(t, "path")) {
        const char *pd = attr(x, "d");
        if (pd) {
            cv_begin(c);
            path_data(c, pd);
            draw_shape(d, &st, alpha);
        }
    } else if (!strcmp(t, "text")) draw_text(d, x, &st, alpha);
#undef L
    cv_restore(c);
    d->depth--;
}

/* ---------- ommaviy ---------- */
int svg_is(const unsigned char *data, size_t len) {
    size_t n = len < 2048 ? len : 2048;
    size_t i = 0;
    if (n >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF) i = 3;
    while (i < n) {
        while (i < n && isspace(data[i])) i++;
        if (i + 4 <= n && !memcmp(data + i, "<svg", 4)) return 1;
        if (i + 4 <= n && !memcmp(data + i, "<!--", 4)) {
            const unsigned char *e = NULL;
            for (size_t k = i + 4; k + 2 < n; k++) if (data[k] == '-' && data[k + 1] == '-' && data[k + 2] == '>') { e = data + k; break; }
            if (!e) return 0;
            i = (size_t)(e - data) + 3;
            continue;
        }
        if (i + 2 <= n && data[i] == '<' && (data[i + 1] == '?' || data[i + 1] == '!')) {
            while (i < n && data[i] != '>') i++;
            i++;
            continue;
        }
        return 0;
    }
    return 0;
}

uint32_t *svg_render(const char *src, size_t len, float scale, int max_w, int max_px, uint32_t color, int *w, int *h,
                     int *iw, int *ih) {
    if (!src || len == 0 || len > (8u << 20)) return NULL;
    doc_t d;
    memset(&d, 0, sizeof(d));
    d.buf = malloc(len + 1);
    d.rules = calloc(MAX_RULES, sizeof(rule_t));
    if (!d.buf || !d.rules) { free(d.buf); free(d.rules); return NULL; }
    memcpy(d.buf, src, len);
    d.buf[len] = 0;
    for (size_t i = 0; i < len; i++) if (!d.buf[i]) d.buf[i] = ' ';
    d.color = color ? color : 0xFF000000u;
    uint32_t *out = NULL;
    int root = parse_xml(&d);
    if (root < 0) goto fin;
    for (int i = 0; i < d.nn; i++)
        if (!strcmp(d.n[i].tag, "style") && d.n[i].text) parse_style_sheet(&d, d.n[i].text);
    const node_t *r = &d.n[root];
    const char *vb = attr(r, "viewBox");
    float vbw = 0, vbh = 0;
    if (vb) {
        const char *p = vb;
        num(&p); num(&p);
        vbw = num(&p);
        vbh = num(&p);
        if (!(vbw > 0) || !(vbh > 0)) vbw = vbh = 0;
    }
    const char *ws = attr(r, "width"), *hs = attr(r, "height");
    float W = ws && !strchr(ws, '%') ? length(ws, 0, 16, -1) : -1;
    float H = hs && !strchr(hs, '%') ? length(hs, 0, 16, -1) : -1;
    if (W <= 0 && H <= 0) { W = vbw > 0 ? vbw : 300; H = vbh > 0 ? vbh : 150; }
    else if (W <= 0) W = vbw > 0 ? H * vbw / vbh : 300;
    else if (H <= 0) H = vbh > 0 ? W * vbh / vbw : 150;
    if (!(W >= 1)) W = 1;
    if (!(H >= 1)) H = 1;
    if (W > 8192) W = 8192;
    if (H > 8192) H = 8192;
    *iw = (int)(W + 0.5f);
    *ih = (int)(H + 0.5f);
    if (*iw < 1) *iw = 1;
    if (*ih < 1) *ih = 1;
    float k = scale > 0 && isfinite(scale) ? scale : 1;
    if (max_w > 0 && W * k > max_w) k = max_w / W;
    if (max_px > 0 && W * k * H * k > max_px) k = sqrtf(max_px / (W * H));
    if (W * k > 8192) k = 8192 / W;
    if (H * k > 8192) k = 8192 / H;
    if (W * k < 1 || H * k < 1) k = 1 / (W < H ? W : H);
    d.cv = canvas_new(*iw, *ih, k * W / *iw);
    if (!d.cv) goto fin;
    style_t st;
    memset(&st, 0, sizeof(st));
    st.fill.kind = P_COLOR;
    st.fill.color = 0xFF000000u;
    st.stroke.kind = P_NONE;
    st.sw = 1;
    st.miter = 4;
    st.fop = st.sop = 1;
    st.font_size = 16;
    st.weight = FONT_REGULAR;
    st.visible = 1;
    st.color = d.color;
    d.vw = W;
    d.vh = H;
    double m[6];
    float nvw = W, nvh = H;
    viewbox_xf(vb, attr(r, "preserveAspectRatio"), W, H, m, &nvw, &nvh);
    cv_transform(d.cv, m, 0);
    d.vw = nvw;
    d.vh = nvh;
    {
        float op = 1;
        compute_style(&d, r, &st, &op);
        if (!st.hidden) render_children(&d, root, &st, op);
    }
    int pw, ph;
    const uint32_t *px = canvas_pixels(d.cv, &pw, &ph);
    if (px && pw > 0 && ph > 0) {
        out = malloc((size_t)pw * ph * 4);
        if (out) {
            memcpy(out, px, (size_t)pw * ph * 4);
            *w = pw;
            *h = ph;
        }
    }
    canvas_free(d.cv);
fin:
    for (int i = 0; i < d.nn; i++) free(d.n[i].text);
    free(d.n);
    free(d.rules);
    free(d.buf);
    return out;
}
