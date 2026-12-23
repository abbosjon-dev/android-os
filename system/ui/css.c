/* Nur OS — brauzer uchun kichik CSS dvijogi (css.h ga qarang). */
#include "css.h"

#include <ctype.h>
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MAX_RULES 20000
#define MAX_COMP  12
#define MAX_CLS   8
#define VIEW_PX   400  /* @media uchun ekran kengligi (CSS px) — telefon */

/* Atribut selektori: [nom], [nom=q], ~= |= ^= $= *= ; i — registrsiz */
typedef struct { char *name, *val; char op; char icase; } asel_t;
/* Psevdo-klass */
enum { PS_NTH, PS_NTH_LAST, PS_NTH_TYPE, PS_NTH_LAST_TYPE, PS_STATE, PS_NEVER, PS_NOT };
struct comp;
typedef struct { int kind, a, b; struct comp *sub; int nsub; } pseudo_t;

typedef struct comp {
    char *tag, *id;
    char *cls[MAX_CLS];
    int ncls;
    asel_t *as;
    int nas;
    pseudo_t *ps;
    int nps;
    int child; /* chapdagi bilan aloqa: 0 — avlod, 1 — bola (>), 2 — keyingi qo'shni (+), 3 — keyingi qo'shnilar (~) */
} comp_t;

typedef struct {
    comp_t c[MAX_COMP];
    int n;
    int spec, order, decl;
    int need;  /* CSS_NEED_* */
    int pe;    /* 0 — element, 1 — ::before, 2 — ::after */
} rule_t;

#define NBUCKET 2048

struct css_sheet {
    rule_t *rules;
    int nrules, crules;
    int *bhead, *bnext;     /* o'ngdagi selektor kaliti bo'yicha xesh (id, klass yoki teg) */
    int indexed;            /* nechta qoida indekslangan */
    css_decl_t *decls;
    int ndecls, cdecls;
    int order;
    css_kf_t *kfs;          /* @keyframes bosqichlari (to'plamlar ketma-ket) */
    int nkf, ckf;
    struct kset { uint32_t name; int start, n; } *ksets;
    int nks, cks;
    int need;               /* qoidalar talab qiladigan CSS_NEED_* */
    css_face_t *faces;
    int nface, cface;
    char *base;
};

css_sheet_t *css_new(void) { return calloc(1, sizeof(css_sheet_t)); }

static void comp_free(comp_t *c) {
    free(c->tag);
    free(c->id);
    for (int i = 0; i < c->ncls; i++) free(c->cls[i]);
    for (int i = 0; i < c->nas; i++) { free(c->as[i].name); free(c->as[i].val); }
    free(c->as);
    for (int i = 0; i < c->nps; i++) {
        for (int k = 0; k < c->ps[i].nsub; k++) comp_free(&c->ps[i].sub[k]);
        free(c->ps[i].sub);
    }
    free(c->ps);
    memset(c, 0, sizeof(*c));
}

void css_free(css_sheet_t *s) {
    if (!s) return;
    for (int i = 0; i < s->nrules; i++)
        for (int k = 0; k < s->rules[i].n; k++) comp_free(&s->rules[i].c[k]);
    free(s->rules);
    free(s->decls);
    free(s->kfs);
    free(s->ksets);
    free(s->bhead);
    free(s->bnext);
    for (int i = 0; i < s->nface; i++) { free(s->faces[i].url); free(s->faces[i].base); }
    free(s->faces);
    free(s->base);
    free(s);
}

int css_rule_count(const css_sheet_t *s) { return s ? s->nrules : 0; }

void css_set_base(css_sheet_t *s, const char *base) {
    if (!s) return;
    free(s->base);
    s->base = base ? strdup(base) : NULL;
}

int css_font_faces(const css_sheet_t *s, const css_face_t **out) {
    if (!s) return 0;
    *out = s->faces;
    return s->nface;
}

/* ---------- Yordamchilar ---------- */
static const char *skip_ws(const char *p, const char *e) {
    for (;;) {
        while (p < e && isspace((unsigned char)*p)) p++;
        if (p + 1 < e && p[0] == '/' && p[1] == '*') {
            const char *q = p + 2;
            while (q + 1 < e && !(q[0] == '*' && q[1] == '/')) q++;
            p = q + 1 < e ? q + 2 : e;
            continue;
        }
        return p;
    }
}

/* p — '{' dan keyin; mos '}' ni topadi (qo'shtirnoq va izohlarni hisobga olib). */
static const char *block_end(const char *p, const char *e) {
    int depth = 1;
    char q = 0;
    while (p < e) {
        char c = *p;
        if (q) {
            if (c == '\\' && p + 1 < e) p++;
            else if (c == q) q = 0;
        } else if (c == '"' || c == '\'') q = c;
        else if (c == '/' && p + 1 < e && p[1] == '*') {
            const char *z = p + 2;
            while (z + 1 < e && !(z[0] == '*' && z[1] == '/')) z++;
            p = z + 1 < e ? z + 1 : e;
        } else if (c == '{') depth++;
        else if (c == '}' && --depth == 0) return p;
        p++;
    }
    return e;
}

static int is_ident(char c) { return isalnum((unsigned char)c) || c == '-' || c == '_' || (unsigned char)c >= 0x80; }

static char *dupn(const char *s, int n) {
    char *r = malloc((size_t)n + 1);
    memcpy(r, s, (size_t)n);
    r[n] = 0;
    return r;
}

/* ---------- Ranglar ---------- */
static const struct { const char *n; uint32_t c; } named[] = {
    { "black", 0x000000 }, { "white", 0xffffff }, { "red", 0xff0000 }, { "green", 0x008000 },
    { "blue", 0x0000ff }, { "gray", 0x808080 }, { "grey", 0x808080 }, { "silver", 0xc0c0c0 },
    { "maroon", 0x800000 }, { "purple", 0x800080 }, { "fuchsia", 0xff00ff }, { "magenta", 0xff00ff },
    { "lime", 0x00ff00 }, { "olive", 0x808000 }, { "yellow", 0xffff00 }, { "navy", 0x000080 },
    { "teal", 0x008080 }, { "aqua", 0x00ffff }, { "cyan", 0x00ffff }, { "orange", 0xffa500 },
    { "darkgray", 0xa9a9a9 }, { "darkgrey", 0xa9a9a9 }, { "lightgray", 0xd3d3d3 }, { "lightgrey", 0xd3d3d3 },
    { "dimgray", 0x696969 }, { "darkred", 0x8b0000 }, { "darkgreen", 0x006400 }, { "darkblue", 0x00008b },
    { "pink", 0xffc0cb }, { "brown", 0xa52a2a }, { "gold", 0xffd700 }, { "crimson", 0xdc143c },
    { "whitesmoke", 0xf5f5f5 }, { "gainsboro", 0xdcdcdc }, { "beige", 0xf5f5dc }, { "ivory", 0xfffff0 },
    { "lightblue", 0xadd8e6 }, { "skyblue", 0x87ceeb }, { "steelblue", 0x4682b4 }, { "royalblue", 0x4169e1 },
    { "indigo", 0x4b0082 }, { "violet", 0xee82ee }, { "tomato", 0xff6347 }, { "coral", 0xff7f50 },
    { "salmon", 0xfa8072 }, { "khaki", 0xf0e68c }, { "tan", 0xd2b48c }, { "chocolate", 0xd2691e },
    { "seagreen", 0x2e8b57 }, { "forestgreen", 0x228b22 }, { "lightgreen", 0x90ee90 },
    { "lightyellow", 0xffffe0 }, { "aliceblue", 0xf0f8ff }, { "lavender", 0xe6e6fa }, { "slategray", 0x708090 },
    { "darkslategray", 0x2f4f4f }, { "darkorange", 0xff8c00 }, { "firebrick", 0xb22222 },
};

static int hexv(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    c = (char)tolower((unsigned char)c);
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

static int clamp255(float v) { return v < 0 ? 0 : v > 255 ? 255 : (int)(v + 0.5f); }

/* "rgb(" / "hsl(" ichidagi sonlar (vergul, bo'sh joy yoki / bilan ajratilgan). */
static int func_nums(const char *p, const char *e, float *v, int *pct, int max) {
    int n = 0;
    while (p < e && *p != ')' && n < max) {
        while (p < e && (isspace((unsigned char)*p) || *p == ',' || *p == '/')) p++;
        if (p >= e || *p == ')') break;
        char *end;
        char buf[32];
        int k = 0;
        while (p + k < e && k < 31 && p[k] != ')' && p[k] != ',' && p[k] != '/' && !isspace((unsigned char)p[k])) {
            buf[k] = p[k];
            k++;
        }
        buf[k] = 0;
        v[n] = strtof(buf, &end);
        if (end == buf) return -1;
        pct[n] = *end == '%';
        n++;
        p += k;
    }
    return n;
}

static float hue2rgb(float p, float q, float t) {
    if (t < 0) t += 1;
    if (t > 1) t -= 1;
    if (t < 1.0f / 6) return p + (q - p) * 6 * t;
    if (t < 0.5f) return q;
    if (t < 2.0f / 3) return p + (q - p) * (2.0f / 3 - t) * 6;
    return p;
}

int css_color(const char *v, int n, uint32_t *out) {
    while (n > 0 && isspace((unsigned char)*v)) { v++; n--; }
    while (n > 0 && isspace((unsigned char)v[n - 1])) n--;
    if (n <= 0) return 0;
    if (v[0] == '#') {
        int d[8], k = n - 1;
        if (k != 3 && k != 4 && k != 6 && k != 8) return 0;
        for (int i = 0; i < k; i++)
            if ((d[i] = hexv(v[1 + i])) < 0) return 0;
        unsigned r, g, b, a = 255;
        if (k <= 4) {
            r = (unsigned)d[0] * 17; g = (unsigned)d[1] * 17; b = (unsigned)d[2] * 17;
            if (k == 4) a = (unsigned)d[3] * 17;
        } else {
            r = (unsigned)(d[0] * 16 + d[1]); g = (unsigned)(d[2] * 16 + d[3]); b = (unsigned)(d[4] * 16 + d[5]);
            if (k == 8) a = (unsigned)(d[6] * 16 + d[7]);
        }
        *out = (a << 24) | (r << 16) | (g << 8) | b;
        return 1;
    }
    if (n > 4 && (!strncasecmp(v, "rgb(", 4) || !strncasecmp(v, "rgba(", 5))) {
        const char *p = (const char *)memchr(v, '(', (size_t)n) + 1;
        float x[4];
        int pc[4];
        int k = func_nums(p, v + n, x, pc, 4);
        if (k < 3) return 0;
        int c[3];
        for (int i = 0; i < 3; i++) c[i] = clamp255(pc[i] ? x[i] * 2.55f : x[i]);
        int a = k >= 4 ? clamp255(pc[3] ? x[3] * 2.55f : x[3] * 255) : 255;
        *out = ((uint32_t)a << 24) | ((uint32_t)c[0] << 16) | ((uint32_t)c[1] << 8) | (uint32_t)c[2];
        return 1;
    }
    if (n > 4 && (!strncasecmp(v, "hsl(", 4) || !strncasecmp(v, "hsla(", 5))) {
        const char *p = (const char *)memchr(v, '(', (size_t)n) + 1;
        float x[4];
        int pc[4];
        int k = func_nums(p, v + n, x, pc, 4);
        if (k < 3) return 0;
        float h = fmodf(x[0], 360) / 360, s = x[1] / 100, l = x[2] / 100, r, g, b;
        if (h < 0) h += 1;
        if (s <= 0) r = g = b = l;
        else {
            float q = l < 0.5f ? l * (1 + s) : l + s - l * s, pp = 2 * l - q;
            r = hue2rgb(pp, q, h + 1.0f / 3);
            g = hue2rgb(pp, q, h);
            b = hue2rgb(pp, q, h - 1.0f / 3);
        }
        int a = k >= 4 ? clamp255(pc[3] ? x[3] * 2.55f : x[3] * 255) : 255;
        *out = ((uint32_t)a << 24) | ((uint32_t)clamp255(r * 255) << 16) | ((uint32_t)clamp255(g * 255) << 8) |
               (uint32_t)clamp255(b * 255);
        return 1;
    }
    if (n == 11 && !strncasecmp(v, "transparent", 11)) { *out = 0; return 1; }
    for (size_t i = 0; i < sizeof(named) / sizeof(named[0]); i++)
        if ((int)strlen(named[i].n) == n && !strncasecmp(named[i].n, v, (size_t)n)) {
            *out = 0xFF000000u | named[i].c;
            return 1;
        }
    return 0;
}

/* ---------- Uzunliklar ---------- */
/* CSS px ga; em/rem — 16px deb. 0 — o'qib bo'lmadi (auto, % ...). */
static int weight_bold(const char *v, int n, int *bold);
static int length_px(const char *v, int n, float *out) {
    char buf[40];
    if (n <= 0 || n > 39) return 0;
    memcpy(buf, v, (size_t)n);
    buf[n] = 0;
    char *end;
    float x = strtof(buf, &end);
    if (end == buf) return 0;
    if (!*end) { if (x != 0) return 0; *out = 0; return 1; }
    if (!strcasecmp(end, "px")) *out = x;
    else if (!strcasecmp(end, "em") || !strcasecmp(end, "rem")) *out = x * 16;
    else if (!strcasecmp(end, "pt")) *out = x * 4 / 3;
    else return 0;
    return 1;
}

static int16_t clamp_margin(float px) { return (int16_t)(px < 0 ? 0 : px > 120 ? 120 : px); }
static uint8_t clamp_bw(float px) { return (uint8_t)(px < 0 ? 0 : px > 20 ? 20 : px + 0.5f); }

static int word_eq(const char *v, int n, const char *w);
static int split_tokens(const char *v, int n, const char **tok, int *tl, int max);
static int has_word(const char *v, int n, const char *w);

/* ---------- gradient va soya ---------- */
/* yuqori darajadagi vergullar bo'yicha bo'lish (qavslar ichidagisi hisobga olinmaydi) */
static int split_commas(const char *v, int n, const char **tok, int *tl, int max) {
    int k = 0, depth = 0;
    const char *s = v;
    for (int i = 0; i <= n && k < max; i++) {
        if (i < n && v[i] == '(') depth++;
        else if (i < n && v[i] == ')') depth--;
        if (i == n || (v[i] == ',' && depth == 0)) {
            const char *a = s, *b = v + i;
            while (a < b && isspace((unsigned char)*a)) a++;
            while (b > a && isspace((unsigned char)b[-1])) b--;
            tok[k] = a;
            tl[k++] = (int)(b - a);
            s = v + i + 1;
        }
    }
    return k;
}

static int parse_angle(const char *v, int n, float *deg) {
    char buf[32];
    if (n <= 0 || n > 31) return 0;
    memcpy(buf, v, (size_t)n);
    buf[n] = 0;
    char *e;
    float x = strtof(buf, &e);
    if (e == buf || !isfinite(x)) return 0;
    if (!strcasecmp(e, "deg")) *deg = x;
    else if (!strcasecmp(e, "turn")) *deg = x * 360;
    else if (!strcasecmp(e, "rad")) *deg = x * 57.29578f;
    else if (!strcasecmp(e, "grad")) *deg = x * 0.9f;
    else if (!*e && x == 0) *deg = 0;
    else return 0;
    return 1;
}

/* "to right bottom" va h.k. */
static int parse_to_dir(const char *v, int n, float *deg) {
    if (n < 3 || strncasecmp(v, "to", 2) || !isspace((unsigned char)v[2])) return 0;
    int t = has_word(v, n, "top"), b = has_word(v, n, "bottom"), l = has_word(v, n, "left"), r = has_word(v, n, "right");
    float a = 180;
    if (t && r) a = 45; else if (b && r) a = 135; else if (b && l) a = 225; else if (t && l) a = 315;
    else if (t) a = 0; else if (r) a = 90; else if (l) a = 270; else if (b) a = 180;
    *deg = a;
    return 1;
}

/* rang [foiz] — rang qismi va ixtiyoriy pozitsiya */
static int parse_stop(const char *v, int n, uint32_t *c, float *off) {
    *off = -1;
    /* oxirgi so'z foiz bo'lishi mumkin (rgb(...) ichidagi bo'shliqlarga e'tibor) */
    int depth = 0, sp = -1;
    for (int i = 0; i < n; i++) {
        if (v[i] == '(') depth++;
        else if (v[i] == ')') depth--;
        else if (depth == 0 && isspace((unsigned char)v[i])) sp = i;
    }
    int cn = n;
    if (sp > 0) {
        const char *q = v + sp + 1;
        int ql = n - sp - 1;
        char buf[24];
        if (ql > 0 && ql < 24) {
            memcpy(buf, q, (size_t)ql);
            buf[ql] = 0;
            char *e;
            float x = strtof(buf, &e);
            if (e != buf && *e == '%') { *off = x / 100; cn = sp; }
            else if (e != buf && (!strcasecmp(e, "px") || !*e)) cn = sp; /* px pozitsiyalar — taxminan e'tiborsiz */
        }
        /* "red 10% 30%" kabi ikki pozitsiya — birinchisi */
        int sp2 = -1;
        for (int i = 0; i < cn; i++) if (isspace((unsigned char)v[i])) sp2 = i;
        if (sp2 > 0 && cn != n) {
            char buf2[24];
            int l2 = cn - sp2 - 1;
            if (l2 > 0 && l2 < 24) {
                memcpy(buf2, v + sp2 + 1, (size_t)l2);
                buf2[l2] = 0;
                char *e;
                float x = strtof(buf2, &e);
                if (e != buf2 && *e == '%') { *off = x / 100; cn = sp2; }
            }
        }
    }
    while (cn > 0 && isspace((unsigned char)v[cn - 1])) cn--;
    if (cn > 0 && word_eq(v, cn, "transparent")) { *c = 0; return 1; }
    return css_color(v, cn, c);
}

/* v ichida *-gradient(...) bo'lsa — tahlil qiladi */
static int parse_gradient1(const char *v, int n, css_grad_t *g);
static int parse_gradient(const char *v, int n, css_grad_t *out) {
    css_grad_t g;
    if (!parse_gradient1(v, n, &g)) return 0;
    *out = g;
    return 1;
}
static int parse_gradient1(const char *v, int n, css_grad_t *g) {
    const char *f = NULL;
    int kind = 0;
    for (int i = 0; i + 15 <= n; i++) {
        if (!strncasecmp(v + i, "linear-gradient(", 16)) { f = v + i + 16; kind = 1; break; }
        if (!strncasecmp(v + i, "radial-gradient(", 16)) { f = v + i + 16; kind = 2; break; }
    }
    if (!f) return 0;
    int depth = 1;
    const char *e = f;
    while (e < v + n && depth) { if (*e == '(') depth++; else if (*e == ')') depth--; if (depth) e++; }
    const char *tok[16];
    int tl[16], k = split_commas(f, (int)(e - f), tok, tl, 16);
    memset(g, 0, sizeof(*g));
    g->kind = (uint8_t)kind;
    g->angle = 180;
    int i0 = 0;
    float a;
    if (k > 0 && kind == 1) {
        if (parse_angle(tok[0], tl[0], &a) || parse_to_dir(tok[0], tl[0], &a)) { g->angle = (int16_t)fmodf(fmodf(a, 360) + 360, 360); i0 = 1; }
    } else if (k > 0 && kind == 2) {
        uint32_t c;
        float o;
        if (!parse_stop(tok[0], tl[0], &c, &o)) i0 = 1; /* shakl/o'lcham/joy — e'tiborsiz */
    }
    for (int i = i0; i < k && g->n < CSS_GRAD_STOPS; i++) {
        uint32_t c;
        float o;
        if (!parse_stop(tok[i], tl[i], &c, &o)) continue;
        g->col[g->n] = c;
        g->off[g->n++] = o;
    }
    if (g->n < 2) { if (g->n == 1) { g->col[1] = g->col[0]; g->off[0] = 0; g->off[1] = 1; g->n = 2; } else return 0; }
    /* ko'rsatilmagan pozitsiyalar: birinchi 0, oxirgi 1, oradagilar teng */
    if (g->off[0] < 0) g->off[0] = 0;
    if (g->off[g->n - 1] < 0) g->off[g->n - 1] = 1;
    for (int i = 1; i < g->n; i++) {
        if (g->off[i] >= 0) { if (g->off[i] < g->off[i - 1]) g->off[i] = g->off[i - 1]; continue; }
        int j = i;
        while (g->off[j] < 0) j++;
        for (int q = i; q < j; q++) g->off[q] = g->off[i - 1] + (g->off[j] - g->off[i - 1]) * (q - i + 1) / (j - i + 1);
    }
    for (int i = 0; i < g->n; i++) g->off[i] = g->off[i] < 0 ? 0 : g->off[i] > 1 ? 1 : g->off[i];
    return 1;
}

static uint32_t grad_mid(const css_grad_t *g) {
    unsigned r = 0, gg = 0, b = 0, a = 0;
    for (int i = 0; i < g->n; i++) {
        r += (g->col[i] >> 16) & 255; gg += (g->col[i] >> 8) & 255; b += g->col[i] & 255; a += g->col[i] >> 24;
    }
    r /= g->n; gg /= g->n; b /= g->n; a /= g->n;
    return (a << 24) | (r << 16) | (gg << 8) | b;
}

static int parse_shadow(const char *v, int n, css_shadow_t *sh) {
    memset(sh, 0, sizeof(*sh));
    if (word_eq(v, n, "none")) return 1;
    const char *tok[8];
    int tl[8], k = split_commas(v, n, tok, tl, 8);
    for (int s = 0; s < k; s++) {
        const char *w[8];
        int wl[8], m = split_tokens(tok[s], tl[s], w, wl, 8);
        float len[4];
        int nl = 0, inset = 0;
        uint32_t c = 0xA0000000u;
        for (int i = 0; i < m; i++) {
            float px;
            if (word_eq(w[i], wl[i], "inset")) inset = 1;
            else if (nl < 4 && length_px(w[i], wl[i], &px)) len[nl++] = px;
            else css_color(w[i], wl[i], &c);
        }
        if (inset || nl < 2) continue;
        for (int i = 0; i < nl; i++) len[i] = len[i] < -500 ? -500 : len[i] > 500 ? 500 : len[i];
        sh->x = (int16_t)len[0];
        sh->y = (int16_t)len[1];
        sh->blur = (int16_t)(nl > 2 && len[2] > 0 ? len[2] : 0);
        sh->spread = (int16_t)(nl > 3 ? len[3] : 0);
        sh->color = c;
        return 1;
    }
    return 1;
}

/* font-family ro'yxatini me'yorlash: "Open Sans", serif → "open sans,serif" */
static int parse_family(const char *v, int n, char *out, int cap) {
    int o = 0, item = 0;
    const char *tok[8];
    int tl[8], k = split_commas(v, n, tok, tl, 8);
    for (int i = 0; i < k; i++) {
        const char *a = tok[i];
        int l = tl[i];
        if (l >= 2 && (a[0] == '"' || a[0] == '\'') && a[l - 1] == a[0]) { a++; l -= 2; }
        while (l > 0 && isspace((unsigned char)*a)) { a++; l--; }
        while (l > 0 && isspace((unsigned char)a[l - 1])) l--;
        if (l <= 0 || l > 46) continue;
        if (o + l + 2 > cap) break;
        if (item++) out[o++] = ',';
        for (int j = 0; j < l; j++) out[o++] = (char)tolower((unsigned char)a[j]);
    }
    out[o] = 0;
    return o > 0;
}

static int parse_filter(const char *v, int n, css_filter_t *f) {
    memset(f, 0, sizeof(*f));
    if (word_eq(v, n, "none")) return 1;
    static const struct { const char *name; int op; } fns[] = {
        {"blur", CSS_F_BLUR}, {"brightness", CSS_F_BRIGHT}, {"contrast", CSS_F_CONTRAST}, {"grayscale", CSS_F_GRAY},
        {"hue-rotate", CSS_F_HUE}, {"invert", CSS_F_INVERT}, {"opacity", CSS_F_OPACITY}, {"saturate", CSS_F_SATURATE},
        {"sepia", CSS_F_SEPIA}, {"drop-shadow", CSS_F_DROP},
    };
    const char *p = v, *e = v + n;
    while (p < e && f->n < CSS_MAX_FILTER) {
        while (p < e && isspace((unsigned char)*p)) p++;
        const char *nm = p;
        while (p < e && *p != '(' && !isspace((unsigned char)*p)) p++;
        if (p >= e || *p != '(') return f->n > 0;
        int nl = (int)(p - nm), op = 0;
        for (size_t i = 0; i < sizeof(fns) / sizeof(fns[0]); i++)
            if (word_eq(nm, nl, fns[i].name)) op = fns[i].op;
        const char *a = ++p;
        int depth = 1;
        while (p < e && depth) { if (*p == '(') depth++; else if (*p == ')') depth--; if (depth) p++; }
        int al = (int)(p - a);
        if (p < e) p++;
        if (!op) continue;
        while (al > 0 && isspace((unsigned char)*a)) { a++; al--; }
        while (al > 0 && isspace((unsigned char)a[al - 1])) al--;
        float val;
        if (op == CSS_F_DROP) {
            css_shadow_t sh;
            if (!parse_shadow(a, al, &sh) || !(sh.color >> 24)) continue;
            f->drop = sh;
            val = 1;
        } else if (op == CSS_F_BLUR) {
            float px = 0;
            if (al && !length_px(a, al, &px)) continue;
            val = px < 0 ? 0 : px > 100 ? 100 : px;
        } else if (op == CSS_F_HUE) {
            float deg = 0;
            if (al && !parse_angle(a, al, &deg)) continue;
            val = deg;
        } else {
            char buf[24];
            val = 1;
            if (al) {
                if (al > 23) continue;
                memcpy(buf, a, (size_t)al);
                buf[al] = 0;
                char *end;
                val = strtof(buf, &end);
                if (end == buf || !isfinite(val)) continue;
                if (*end == '%') val /= 100;
                else if (*end) continue;
            }
            if (val < 0) continue;
            if (val > 100) val = 100;
            if (op == CSS_F_GRAY || op == CSS_F_INVERT || op == CSS_F_OPACITY || op == CSS_F_SEPIA) val = val > 1 ? 1 : val;
        }
        f->op[f->n] = (uint8_t)op;
        f->v[f->n++] = val;
    }
    return 1;
}

/* @font-face { font-family: X; src: url(a.woff2) format("woff2"), url(a.woff) format("woff"); font-weight; font-style } */
static void parse_font_face(css_sheet_t *s, const char *p, const char *e) {
    if (s->nface >= 64) return;
    css_face_t fc;
    memset(&fc, 0, sizeof(fc));
    char *url = NULL;
    while (p < e) {
        const char *k = p;
        while (p < e && *p != ':' && *p != ';') p++;
        if (p >= e || *p == ';') { p++; continue; }
        const char *ke = p++, *val = p;
        int q = 0, depth = 0;
        while (p < e && (q || depth || *p != ';')) {
            if (q) { if (*p == q) q = 0; }
            else if (*p == '"' || *p == '\'') q = *p;
            else if (*p == '(') depth++;
            else if (*p == ')') depth--;
            p++;
        }
        const char *ve = p;
        if (p < e) p++;
        while (k < ke && isspace((unsigned char)*k)) k++;
        while (ke > k && isspace((unsigned char)ke[-1])) ke--;
        while (val < ve && isspace((unsigned char)*val)) val++;
        while (ve > val && isspace((unsigned char)ve[-1])) ve--;
        int kl = (int)(ke - k), vl = (int)(ve - val);
        if (word_eq(k, kl, "font-family")) {
            char fam[64];
            if (parse_family(val, vl, fam, sizeof(fam))) {
                char *c = strchr(fam, ',');
                if (c) *c = 0;
                snprintf(fc.family, sizeof(fc.family), "%.47s", fam);
            }
        } else if (word_eq(k, kl, "font-weight")) {
            int b;
            if (weight_bold(val, vl, &b)) fc.bold = (uint8_t)b;
        } else if (word_eq(k, kl, "font-style")) {
            fc.italic = (uint8_t)(has_word(val, vl, "italic") || has_word(val, vl, "oblique"));
        } else if (word_eq(k, kl, "src") && !url) {
            const char *tok[8];
            int tl[8], m = split_commas(val, vl, tok, tl, 8);
            for (int i = 0; i < m && !url; i++) {
                const char *t = tok[i];
                int l = tl[i];
                if (l < 5 || strncasecmp(t, "url(", 4)) continue;
                const char *ua = t + 4, *ue = memchr(ua, ')', (size_t)(l - 4));
                if (!ue) continue;
                const char *rest = ue + 1;
                int rl = (int)(t + l - rest);
                /* woff2 (brotli) va svg/eot shriftlarini o'qiy olmaymiz */
                if (rl > 0 && (memmem(rest, (size_t)rl, "woff2", 5) || memmem(rest, (size_t)rl, "embedded", 8) ||
                               memmem(rest, (size_t)rl, "svg", 3)))
                    continue;
                while (ua < ue && isspace((unsigned char)*ua)) ua++;
                while (ue > ua && isspace((unsigned char)ue[-1])) ue--;
                if (ue - ua >= 2 && (*ua == '"' || *ua == '\'') && ue[-1] == *ua) { ua++; ue--; }
                int ul = (int)(ue - ua);
                if (ul <= 0 || ul > 4096) continue;
                if (ul > 6 && !strncasecmp(ue - 6, ".woff2", 6)) continue;
                if (ul > 4 && (!strncasecmp(ue - 4, ".eot", 4) || !strncasecmp(ue - 4, ".svg", 4))) continue;
                url = strndup(ua, (size_t)ul);
            }
        }
    }
    if (!fc.family[0] || !url) { free(url); return; }
    fc.url = url;
    fc.base = s->base ? strdup(s->base) : NULL;
    if (s->nface >= s->cface) {
        s->cface = s->cface ? s->cface * 2 : 8;
        s->faces = realloc(s->faces, sizeof(css_face_t) * (size_t)s->cface);
        if (!s->faces) abort();
    }
    s->faces[s->nface++] = fc;
}

/* ---------- grid ---------- */

/* Bitta ustun: 100px | 20% | 1fr | auto | minmax(a, b) | min-content | fit-content(...) */
static int parse_track(const char *v, int n, uint8_t *unit, int16_t *val, int16_t *mn) {
    float px;
    *mn = 0;
    if (n > 7 && !strncasecmp(v, "minmax(", 7) && v[n - 1] == ')') {
        const char *a = v + 7, *e = v + n - 1, *c = memchr(a, ',', (size_t)(e - a));
        if (!c) return 0;
        const char *b = c + 1;
        while (a < c && isspace((unsigned char)*a)) a++;
        int al = (int)(c - a);
        while (al > 0 && isspace((unsigned char)a[al - 1])) al--;
        while (b < e && isspace((unsigned char)*b)) b++;
        int bl = (int)(e - b);
        while (bl > 0 && isspace((unsigned char)b[bl - 1])) bl--;
        int16_t dummy;
        if (!parse_track(b, bl, unit, val, &dummy)) return 0;
        if (length_px(a, al, &px)) *mn = (int16_t)(px < 0 ? 0 : px > 4000 ? 4000 : px);
        return 1;
    }
    if (n > 2 && !strncasecmp(v + n - 2, "fr", 2)) {
        char buf[16];
        if (n - 2 >= 16) return 0;
        memcpy(buf, v, (size_t)n - 2);
        buf[n - 2] = 0;
        char *end;
        float f = strtof(buf, &end);
        if (end == buf || *end || f < 0) return 0;
        *unit = CSS_TR_FR;
        *val = (int16_t)(f > 100 ? 10000 : f * 100);
        return 1;
    }
    if (n > 1 && v[n - 1] == '%') {
        char buf[16];
        if (n - 1 >= 16) return 0;
        memcpy(buf, v, (size_t)n - 1);
        buf[n - 1] = 0;
        float p = strtof(buf, NULL);
        *unit = CSS_TR_PCT;
        *val = (int16_t)(p < 0 ? 0 : p > 100 ? 100 : p);
        return 1;
    }
    if (length_px(v, n, &px)) {
        *unit = CSS_TR_PX;
        *val = (int16_t)(px < 0 ? 0 : px > 4000 ? 4000 : px);
        return 1;
    }
    if (word_eq(v, n, "auto") || word_eq(v, n, "min-content") || word_eq(v, n, "max-content") ||
        (n > 12 && !strncasecmp(v, "fit-content(", 12))) {
        *unit = CSS_TR_AUTO;
        *val = 0;
        return 1;
    }
    return 0;
}

/* grid-template-columns: ustunlar ro'yxati, repeat(N, ...) va repeat(auto-fill, ...). 0 — xato. */
static int parse_tracks(const char *v, int n, css_decl_t *d) {
    const char *tok[24];
    int tl[24], k = split_tokens(v, n, tok, tl, 24);
    int nt = 0;
    d->autofill = 0;
    if (k == 1 && word_eq(tok[0], tl[0], "none")) { d->ntrack = 0; return 1; }
    for (int i = 0; i < k; i++) {
        const char *t = tok[i];
        int l = tl[i];
        if (l > 0 && t[0] == '[') continue; /* chiziq nomlari [a] */
        if (l > 7 && !strncasecmp(t, "repeat(", 7) && t[l - 1] == ')') {
            const char *a = t + 7, *e = t + l - 1, *c = memchr(a, ',', (size_t)(e - a));
            if (!c) return 0;
            while (a < c && isspace((unsigned char)*a)) a++;
            int al = (int)(c - a);
            while (al > 0 && isspace((unsigned char)a[al - 1])) al--;
            int cnt;
            if (word_eq(a, al, "auto-fill") || word_eq(a, al, "auto-fit")) cnt = -1;
            else {
                char buf[8];
                if (al <= 0 || al >= 8) return 0;
                memcpy(buf, a, (size_t)al);
                buf[al] = 0;
                cnt = atoi(buf);
                if (cnt <= 0) return 0;
            }
            const char *sub[CSS_MAX_TRACKS];
            int sl[CSS_MAX_TRACKS], ns = split_tokens(c + 1, (int)(e - c - 1), sub, sl, CSS_MAX_TRACKS);
            if (ns <= 0) return 0;
            if (cnt < 0) { /* faqat bitta namuna ustun qo'llab-quvvatlanadi */
                if (k != 1 || ns != 1) return 0;
                if (!parse_track(sub[0], sl[0], &d->trk_unit[0], &d->trk_v[0], &d->trk_min[0])) return 0;
                if (d->trk_unit[0] == CSS_TR_PX && !d->trk_min[0]) d->trk_min[0] = d->trk_v[0];
                if (d->trk_min[0] <= 0) return 0;
                d->ntrack = 1;
                d->autofill = 1;
                return 1;
            }
            for (int r = 0; r < cnt; r++)
                for (int j = 0; j < ns; j++) {
                    if (nt >= CSS_MAX_TRACKS) break;
                    if (!parse_track(sub[j], sl[j], &d->trk_unit[nt], &d->trk_v[nt], &d->trk_min[nt])) return 0;
                    nt++;
                }
            continue;
        }
        if (nt >= CSS_MAX_TRACKS) break;
        if (!parse_track(t, l, &d->trk_unit[nt], &d->trk_v[nt], &d->trk_min[nt])) return 0;
        nt++;
    }
    d->ntrack = (uint8_t)nt;
    return nt > 0;
}

/* grid-column: auto | N | span N | a / b | a / span N */
/* grid-column / grid-row: "a", "a / b", "span N", "a / span N" */
static int parse_gridline(const char *v, int n, int8_t *st_, int8_t *en_, uint8_t *sp_) {
    int8_t st = 0, en = 0;
    uint8_t spn = 0;
    const char *sl = memchr(v, '/', (size_t)n);
    for (int part = 0; part < (sl ? 2 : 1); part++) {
        const char *a = part ? sl + 1 : v, *e = part ? v + n : (sl ? sl : v + n);
        while (a < e && isspace((unsigned char)*a)) a++;
        while (e > a && isspace((unsigned char)e[-1])) e--;
        int l = (int)(e - a);
        if (l <= 0) return 0;
        char buf[16];
        if (l >= 16) return 0;
        memcpy(buf, a, (size_t)l);
        buf[l] = 0;
        if (!strncasecmp(buf, "span", 4)) {
            int sp = atoi(buf + 4);
            if (sp <= 0) sp = 1;
            spn = (uint8_t)(sp > CSS_MAX_ROWS ? CSS_MAX_ROWS : sp);
        } else if (!strcasecmp(buf, "auto")) {
        } else {
            char *end;
            long x = strtol(buf, &end, 10);
            if (end == buf || *end || x == 0 || x > 64 || x < -64) return 0;
            if (part) en = (int8_t)x;
            else st = (int8_t)x;
        }
    }
    *st_ = st; *en_ = en; *sp_ = spn;
    return 1;
}

static int parse_gridcol(const char *v, int n, css_decl_t *d) {
    if (!parse_gridline(v, n, &d->gc_start, &d->gc_end, &d->gc_span)) { d->gc_start = d->gc_end = 0; d->gc_span = 0; return 0; }
    if (d->gc_span > CSS_MAX_TRACKS) d->gc_span = CSS_MAX_TRACKS;
    return 1;
}

static uint32_t name_hash(const char *v, int n) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < n; i++) h = (h ^ (unsigned char)v[i]) * 16777619u;
    return h ? h : 1;
}

/* grid-template-areas: "a a b" "c c b" — har nom to'rtburchak bo'lishi kerak. */
static int parse_areas(const char *v, int n, css_decl_t *d) {
    if (word_eq(v, n, "none")) { d->narea = d->arows = d->acols = 0; return 1; }
    int rows = 0, cols = -1, na = 0;
    uint32_t cell[CSS_MAX_ROWS][CSS_MAX_TRACKS];
    for (int i = 0; i < n;) {
        while (i < n && isspace((unsigned char)v[i])) i++;
        if (i >= n) break;
        char q = v[i];
        if (q != '"' && q != '\'') return 0;
        int j = ++i;
        while (j < n && v[j] != q) j++;
        if (j >= n || rows >= CSS_MAX_ROWS) return 0;
        int c = 0;
        for (int k = i; k < j;) {
            while (k < j && isspace((unsigned char)v[k])) k++;
            if (k >= j) break;
            int st = k;
            if (v[k] == '.') { while (k < j && v[k] == '.') k++; }
            else while (k < j && !isspace((unsigned char)v[k]) && v[k] != '.') k++;
            if (c >= CSS_MAX_TRACKS) return 0;
            cell[rows][c++] = v[st] == '.' ? 0 : name_hash(v + st, k - st);
        }
        if (!c || (cols >= 0 && c != cols)) return 0;
        cols = c;
        rows++;
        i = j + 1;
    }
    if (!rows) return 0;
    struct { uint32_t h; int r0, c0, r1, c1, cnt; } a[CSS_MAX_AREAS];
    for (int r = 0; r < rows; r++)
        for (int c = 0; c < cols; c++) {
            uint32_t h = cell[r][c];
            if (!h) continue;
            int k = 0;
            while (k < na && a[k].h != h) k++;
            if (k == na) {
                if (na >= CSS_MAX_AREAS) return 0;
                a[na].h = h; a[na].r0 = a[na].r1 = r; a[na].c0 = a[na].c1 = c; a[na].cnt = 0;
                na++;
            }
            if (r < a[k].r0) a[k].r0 = r;
            if (r > a[k].r1) a[k].r1 = r;
            if (c < a[k].c0) a[k].c0 = c;
            if (c > a[k].c1) a[k].c1 = c;
            a[k].cnt++;
        }
    for (int k = 0; k < na; k++)
        if (a[k].cnt != (a[k].r1 - a[k].r0 + 1) * (a[k].c1 - a[k].c0 + 1)) return 0; /* to'rtburchak emas */
    d->narea = (uint8_t)na; d->arows = (uint8_t)rows; d->acols = (uint8_t)cols;
    for (int k = 0; k < na; k++) {
        d->area[k].h = a[k].h;
        d->area[k].r0 = (uint8_t)a[k].r0; d->area[k].c0 = (uint8_t)a[k].c0;
        d->area[k].r1 = (uint8_t)a[k].r1; d->area[k].c1 = (uint8_t)a[k].c1;
    }
    return 1;
}

/* ---------- E'lonlar ---------- */
static int word_eq(const char *v, int n, const char *w) { return (int)strlen(w) == n && !strncasecmp(v, w, (size_t)n); }
static int has_word(const char *v, int n, const char *w) {
    int wl = (int)strlen(w);
    for (int i = 0; i + wl <= n; i++)
        if (!strncasecmp(v + i, w, (size_t)wl) && (i == 0 || !is_ident(v[i - 1])) &&
            (i + wl == n || !is_ident(v[i + wl])))
            return 1;
    return 0;
}

/* Qiymatni bo'sh joy bo'yicha bo'laklarga (qavs ichini bo'lmasdan). */
static int split_tokens(const char *v, int n, const char **tok, int *tl, int max) {
    int k = 0, i = 0;
    while (i < n && k < max) {
        while (i < n && isspace((unsigned char)v[i])) i++;
        if (i >= n) break;
        int s = i, depth = 0;
        while (i < n && (depth || !isspace((unsigned char)v[i]))) {
            if (v[i] == '(') depth++;
            else if (v[i] == ')' && depth) depth--;
            i++;
        }
        tok[k] = v + s;
        tl[k++] = i - s;
    }
    return k;
}

static int font_size(const char *v, int n, css_decl_t *d) {
    static const struct { const char *k; float px; } kw[] = {
        { "xx-small", 9 }, { "x-small", 10 }, { "small", 13 }, { "medium", 16 },
        { "large", 18 }, { "x-large", 24 }, { "xx-large", 32 }, { "xxx-large", 48 },
    };
    for (size_t i = 0; i < sizeof(kw) / sizeof(kw[0]); i++)
        if (word_eq(v, n, kw[i].k)) { d->fsize = kw[i].px; d->fsize_unit = CSS_FS_PX; return 1; }
    if (word_eq(v, n, "smaller")) { d->fsize = 0.83f; d->fsize_unit = CSS_FS_EM; return 1; }
    if (word_eq(v, n, "larger")) { d->fsize = 1.2f; d->fsize_unit = CSS_FS_EM; return 1; }
    char buf[40];
    if (n <= 0 || n > 39) return 0;
    memcpy(buf, v, (size_t)n);
    buf[n] = 0;
    char *end;
    float x = strtof(buf, &end);
    if (end == buf || x <= 0) return 0;
    if (!strcasecmp(end, "px")) { d->fsize = x; d->fsize_unit = CSS_FS_PX; }
    else if (!strcasecmp(end, "pt")) { d->fsize = x * 4 / 3; d->fsize_unit = CSS_FS_PX; }
    else if (!strcasecmp(end, "rem")) { d->fsize = x * 16; d->fsize_unit = CSS_FS_PX; }
    else if (!strcasecmp(end, "em")) { d->fsize = x; d->fsize_unit = CSS_FS_EM; }
    else if (!strcmp(end, "%")) { d->fsize = x / 100; d->fsize_unit = CSS_FS_EM; }
    else return 0;
    return 1;
}

static int weight_bold(const char *v, int n, int *bold) {
    if (word_eq(v, n, "bold") || word_eq(v, n, "bolder")) { *bold = 1; return 1; }
    if (word_eq(v, n, "normal") || word_eq(v, n, "lighter")) { *bold = 0; return 1; }
    if (n == 3 && isdigit((unsigned char)v[0])) { *bold = atoi(v) >= 600; return 1; }
    return 0;
}

/* ---------- transform ---------- */
/* Uzunlik yoki foiz (manfiy ham): px — 1, % — 2, 0 — xato. */
static int tf_len(const char *v, int n, float *out) {
    char buf[40];
    while (n > 0 && isspace((unsigned char)*v)) { v++; n--; }
    while (n > 0 && isspace((unsigned char)v[n - 1])) n--;
    if (n <= 0 || n > 39) return 0;
    memcpy(buf, v, (size_t)n);
    buf[n] = 0;
    char *end;
    float x = strtof(buf, &end);
    if (end == buf || !isfinite(x)) return 0;
    if (!*end) { if (x != 0) return 0; *out = 0; return 1; }
    if (!strcmp(end, "%")) { *out = x; return 2; }
    if (!strcasecmp(end, "px")) *out = x;
    else if (!strcasecmp(end, "em") || !strcasecmp(end, "rem")) *out = x * 16;
    else if (!strcasecmp(end, "pt")) *out = x * 4 / 3;
    else return 0;
    return 1;
}

static int tf_num(const char *v, int n, float *out) {
    char buf[40];
    while (n > 0 && isspace((unsigned char)*v)) { v++; n--; }
    while (n > 0 && isspace((unsigned char)v[n - 1])) n--;
    if (n <= 0 || n > 39) return 0;
    memcpy(buf, v, (size_t)n);
    buf[n] = 0;
    char *end;
    float x = strtof(buf, &end);
    if (end == buf || !isfinite(x)) return 0;
    if (!strcmp(end, "%")) x /= 100;
    else if (*end) return 0;
    *out = x;
    return 1;
}

/* Burchak radianda (deg, rad, turn, grad). */
static int tf_angle(const char *v, int n, float *out) {
    char buf[40];
    while (n > 0 && isspace((unsigned char)*v)) { v++; n--; }
    while (n > 0 && isspace((unsigned char)v[n - 1])) n--;
    if (n <= 0 || n > 39) return 0;
    memcpy(buf, v, (size_t)n);
    buf[n] = 0;
    char *end;
    float x = strtof(buf, &end);
    if (end == buf) return 0;
    if (!strcasecmp(end, "deg")) x = x * 3.14159265f / 180;
    else if (!strcasecmp(end, "turn")) x = x * 6.2831853f;
    else if (!strcasecmp(end, "grad")) x = x * 3.14159265f / 200;
    else if (strcasecmp(end, "rad") && (*end || x != 0)) return 0;
    *out = x;
    return 1;
}

/* transform: none | translate()… scale()… matrix(a,0,0,d,e,f). Burilish/qiyshaytirish chizib
 * bo'lmaydi: 0 (yoki 180°/90° ning karralisi emas) bo'lsa e'tiborsiz qoldiriladi. */
static int parse_transform(const char *v, int n, float tf[8]) {
    float s[2] = { 1, 1 }, t[4] = { 0, 0, 0, 0 }, rot = 0, skx = 0;
    if (word_eq(v, n, "none")) goto done;
    int i = 0, nfn = 0;
    while (i < n) {
        while (i < n && isspace((unsigned char)v[i])) i++;
        if (i >= n) break;
        int ns = i;
        while (i < n && (isalnum((unsigned char)v[i]) || v[i] == '-')) i++;
        int nl = i - ns;
        if (i >= n || v[i] != '(' || nl <= 0 || nl > 15) return 0;
        char name[16];
        for (int k = 0; k < nl; k++) name[k] = (char)tolower((unsigned char)v[ns + k]);
        name[nl] = 0;
        int as = ++i;
        while (i < n && v[i] != ')') i++;
        if (i >= n) return 0;
        int ae = i++;
        /* argumentlar: vergul yoki bo'shliq bilan */
        const char *a[6];
        int al[6], na = 0;
        for (int k = as; k < ae && na < 6;) {
            while (k < ae && (isspace((unsigned char)v[k]) || v[k] == ',')) k++;
            if (k >= ae) break;
            int st = k;
            while (k < ae && !isspace((unsigned char)v[k]) && v[k] != ',') k++;
            a[na] = v + st;
            al[na++] = k - st;
        }
        if (++nfn > 20) return 0;
        float x = 0, y = 0;
        int ux = 1, uy = 1;
        if (!strcmp(name, "translate") || !strcmp(name, "translate3d")) {
            if (na < 1 || !(ux = tf_len(a[0], al[0], &x))) return 0;
            if (na >= 2 && !(uy = tf_len(a[1], al[1], &y))) return 0;
        } else if (!strcmp(name, "translatex")) {
            if (na != 1 || !(ux = tf_len(a[0], al[0], &x))) return 0;
        } else if (!strcmp(name, "translatey")) {
            if (na != 1 || !(uy = tf_len(a[0], al[0], &y))) return 0;
        } else if (!strcmp(name, "translatez")) {
            continue;
        } else if (!strcmp(name, "scale") || !strcmp(name, "scale3d") || !strcmp(name, "scalex") || !strcmp(name, "scaley")) {
            float k1, k2;
            if (na < 1 || !tf_num(a[0], al[0], &k1)) return 0;
            k2 = k1;
            if (name[5] == 0 || name[5] == '3') { if (na >= 2 && !tf_num(a[1], al[1], &k2)) return 0; }
            if (name[5] == 'x') k2 = 1;
            if (name[5] == 'y') { k2 = k1; k1 = 1; }
            s[0] *= k1;
            s[1] *= k2;
            continue;
        } else if (!strcmp(name, "matrix")) {
            float m[6];
            if (na != 6) return 0;
            for (int k = 0; k < 6; k++)
                if (!tf_num(a[k], al[k], &m[k])) return 0;
            t[0] += s[0] * m[4];
            t[2] += s[1] * m[5];
            if (fabsf(m[1]) > 1e-4f || fabsf(m[2]) > 1e-4f) {
                /* M = R(rot) * Skew(skx) * S: a=sx cos, b=sx sin, c=sy(cos tan k - sin), d=sy(sin tan k + cos) */
                float sx = sqrtf(m[0] * m[0] + m[1] * m[1]);
                if (sx < 1e-6f) continue;
                float r = atan2f(m[1], m[0]);
                float det = m[0] * m[3] - m[1] * m[2];
                float sy = det / sx;
                float sk = atanf((m[0] * m[2] + m[1] * m[3]) / (sx * sx));
                rot += r;
                skx += sk;
                s[0] *= sx;
                s[1] *= sy;
                continue;
            }
            s[0] *= m[0];
            s[1] *= m[3];
            continue;
        } else if (!strncmp(name, "rotate", 6)) {
            float ang;
            if (!strcmp(name, "rotate3d")) {
                if (na != 4 || !tf_angle(a[3], al[3], &ang)) return 0;
                float z;
                if (!tf_num(a[2], al[2], &z)) return 0;
                if (fabsf(z) > 1e-6f) rot += z > 0 ? ang : -ang;
                continue;
            }
            if (strcmp(name, "rotate") && strcmp(name, "rotatez")) continue; /* rotateX/Y — 3D, chizilmaydi */
            if (na != 1 || !tf_angle(a[0], al[0], &ang)) return 0;
            rot += ang;
            continue;
        } else if (!strncmp(name, "skew", 4)) {
            float ax = 0, ay = 0;
            if (!strcmp(name, "skew")) {
                if (na < 1 || !tf_angle(a[0], al[0], &ax)) return 0;
                if (na >= 2 && !tf_angle(a[1], al[1], &ay)) return 0;
            } else if (!strcmp(name, "skewx")) {
                if (na != 1 || !tf_angle(a[0], al[0], &ax)) return 0;
            } else if (!strcmp(name, "skewy")) {
                if (na != 1 || !tf_angle(a[0], al[0], &ay)) return 0;
            } else return 0;
            /* skewY(a) ≈ burilish a + skewX(-a) masshtab bilan; oddiy holat uchun yetarli */
            if (ay != 0) { rot += ay; skx -= ay; }
            skx += ax;
            continue;
        } else if (!strcmp(name, "perspective")) {
            continue;
        } else return 0;
        if (ux == 1) t[0] += s[0] * x; else t[1] += s[0] * x;
        if (uy == 1) t[2] += s[1] * y; else t[3] += s[1] * y;
    }
    if (!nfn) return 0;
done:
    for (int k = 0; k < 2; k++) {
        if (s[k] < 0) s[k] = -s[k]; /* ko'zgu chizilmaydi */
        if (s[k] > 20) s[k] = 20;
    }
    for (int k = 0; k < 4; k++) {
        if (t[k] > 30000) t[k] = 30000;
        if (t[k] < -30000) t[k] = -30000;
    }
    if (skx > 1.4f) skx = 1.4f;
    if (skx < -1.4f) skx = -1.4f;
    if (!(rot == rot) || fabsf(rot) > 1e4f) rot = 0;
    tf[0] = s[0]; tf[1] = s[1]; tf[2] = t[0]; tf[3] = t[1]; tf[4] = t[2]; tf[5] = t[3];
    tf[6] = rot; tf[7] = skx;
    return 1;
}

/* transform-origin: left|center|right|top|bottom|uzunlik|foiz (1 yoki 2 qiymat) */
static int parse_torigin(const char *v, int n, float o[4]) {
    const char *tok[3];
    int tl[3], k = split_tokens(v, n, tok, tl, 3);
    float r[4] = { 50, 0, 50, 0 };
    int setx = 0, sety = 0;
    for (int i = 0; i < k && i < 2; i++) {
        const char *t = tok[i];
        int l = tl[i];
        int ax = -1; /* 0 — x, 1 — y, 2 — har ikkisi (center yoki son) */
        float pct = -1, px = 0;
        if (word_eq(t, l, "left")) { ax = 0; pct = 0; }
        else if (word_eq(t, l, "right")) { ax = 0; pct = 100; }
        else if (word_eq(t, l, "top")) { ax = 1; pct = 0; }
        else if (word_eq(t, l, "bottom")) { ax = 1; pct = 100; }
        else if (word_eq(t, l, "center")) { ax = 2; pct = 50; }
        else {
            float x;
            int u = tf_len(t, l, &x);
            if (!u) return 0;
            ax = 2;
            if (u == 2) pct = x; else { pct = 0; px = x; }
        }
        if (ax == 2) ax = (i == 0 && !setx) ? 0 : (!sety ? 1 : 0);
        if (ax == 0) { if (setx) return 0; setx = 1; r[0] = pct; r[1] = px; }
        else { if (sety) return 0; sety = 1; r[2] = pct; r[3] = px; }
    }
    if (!k) return 0;
    memcpy(o, r, sizeof(r));
    return 1;
}

/* ---------- opacity, animation, transition ---------- */
const css_ease_t css_ease_default = { CSS_EASE_BEZIER, 0, 0, 0.25f, 0.1f, 0.25f, 1.0f };

uint32_t css_hash(const char *s, int n) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < n; i++) h = (h ^ (unsigned char)s[i]) * 16777619u;
    return h ? h : 1;
}

/* Vaqt: 1.5s | 300ms. */
static int parse_time(const char *v, int n, float *out) {
    char buf[32];
    if (n <= 0 || n > 31) return 0;
    memcpy(buf, v, (size_t)n);
    buf[n] = 0;
    char *end;
    float x = strtof(buf, &end);
    if (end == buf || !isfinite(x)) return 0;
    if (!strcasecmp(end, "ms")) x /= 1000;
    else if (strcasecmp(end, "s")) return 0;
    if (x > 3600) x = 3600;
    if (x < -3600) x = -3600;
    *out = x;
    return 1;
}

static int parse_ease(const char *v, int n, css_ease_t *e) {
    static const struct { const char *k; float a, b, c, d; } kw[] = {
        { "ease", 0.25f, 0.1f, 0.25f, 1 }, { "ease-in", 0.42f, 0, 1, 1 },
        { "ease-out", 0, 0, 0.58f, 1 }, { "ease-in-out", 0.42f, 0, 0.58f, 1 },
    };
    memset(e, 0, sizeof(*e));
    if (word_eq(v, n, "linear")) { e->kind = CSS_EASE_LINEAR; return 1; }
    for (size_t i = 0; i < sizeof(kw) / sizeof(kw[0]); i++)
        if (word_eq(v, n, kw[i].k)) {
            e->kind = CSS_EASE_BEZIER;
            e->x1 = kw[i].a; e->y1 = kw[i].b; e->x2 = kw[i].c; e->y2 = kw[i].d;
            return 1;
        }
    if (word_eq(v, n, "step-start")) { e->kind = CSS_EASE_STEPS; e->steps = 1; e->jump = 1; return 1; }
    if (word_eq(v, n, "step-end")) { e->kind = CSS_EASE_STEPS; e->steps = 1; e->jump = 0; return 1; }
    const char *pa = memchr(v, '(', (size_t)n);
    if (!pa || v[n - 1] != ')') return 0;
    int fl = (int)(pa - v);
    const char *a[4];
    int al[4], na = 0;
    for (const char *q = pa + 1, *e2 = v + n - 1; q < e2 && na < 5;) {
        while (q < e2 && (isspace((unsigned char)*q) || *q == ',')) q++;
        if (q >= e2) break;
        const char *st = q;
        while (q < e2 && !isspace((unsigned char)*q) && *q != ',') q++;
        if (na == 4) return 0;
        a[na] = st;
        al[na++] = (int)(q - st);
    }
    if (fl == 12 && !strncasecmp(v, "cubic-bezier", 12)) {
        float f[4];
        if (na != 4) return 0;
        for (int i = 0; i < 4; i++)
            if (!tf_num(a[i], al[i], &f[i])) return 0;
        if (f[0] < 0 || f[0] > 1 || f[2] < 0 || f[2] > 1) return 0;
        e->kind = CSS_EASE_BEZIER;
        e->x1 = f[0]; e->y1 = f[1]; e->x2 = f[2]; e->y2 = f[3];
        return 1;
    }
    if (fl == 5 && !strncasecmp(v, "steps", 5)) {
        float k;
        if (na < 1 || na > 2 || !tf_num(a[0], al[0], &k) || k < 1) return 0;
        e->kind = CSS_EASE_STEPS;
        e->steps = (uint8_t)(k > 255 ? 255 : k);
        e->jump = 0;
        if (na == 2) {
            if (word_eq(a[1], al[1], "start") || word_eq(a[1], al[1], "jump-start")) e->jump = 1;
            else if (word_eq(a[1], al[1], "jump-none")) e->jump = 2;
            else if (word_eq(a[1], al[1], "jump-both")) e->jump = 3;
            else if (!word_eq(a[1], al[1], "end") && !word_eq(a[1], al[1], "jump-end")) return 0;
            if (e->jump == 2 && e->steps < 2) e->steps = 2;
        }
        return 1;
    }
    return 0;
}

static float bez(float a, float b, float t) { /* 0, a, b, 1 nuqtali kub Bezier */
    float u = 1 - t;
    return 3 * u * u * t * a + 3 * u * t * t * b + t * t * t;
}

float css_ease_eval(const css_ease_t *e, float t) {
    if (!(t > 0)) t = 0;
    if (t > 1) t = 1;
    if (!e || e->kind == CSS_EASE_LINEAR) return t;
    if (e->kind == CSS_EASE_STEPS) {
        int n = e->steps ? e->steps : 1;
        float k = floorf(t * n);
        if (e->jump == 1 || e->jump == 3) k += 1;
        if (t >= 1 && e->jump != 1 && e->jump != 3) k = n;
        int div = e->jump == 2 ? n - 1 : e->jump == 3 ? n + 1 : n;
        float r = k / (float)(div > 0 ? div : 1);
        return r > 1 ? 1 : r < 0 ? 0 : r;
    }
    /* x(s) = t ni ikkiga bo'lish bilan yechish */
    float lo = 0, hi = 1, s = t;
    for (int i = 0; i < 24; i++) {
        float x = bez(e->x1, e->x2, s);
        if (fabsf(x - t) < 1e-5f) break;
        if (x < t) lo = s; else hi = s;
        s = (lo + hi) / 2;
    }
    return bez(e->y1, e->y2, s);
}

static int parse_iter(const char *v, int n, float *out) {
    if (word_eq(v, n, "infinite")) { *out = -1; return 1; }
    float x;
    if (!tf_num(v, n, &x) || x < 0 || memchr(v, '%', (size_t)n)) return 0;
    *out = x > 1e6f ? 1e6f : x;
    return 1;
}

static int anim_dir(const char *v, int n) {
    static const char *k[] = { "normal", "reverse", "alternate", "alternate-reverse" };
    for (int i = 0; i < 4; i++)
        if (word_eq(v, n, k[i])) return i;
    return -1;
}

static int anim_fill(const char *v, int n) {
    static const char *k[] = { "none", "forwards", "backwards", "both" };
    for (int i = 0; i < 4; i++)
        if (word_eq(v, n, k[i])) return i;
    return -1;
}

/* Vergul bilan ajratilgan ro'yxatning birinchi elementi (qavslar ichidagi vergul hisobga olinmaydi). */
static int first_item(const char *v, int n) {
    int depth = 0;
    for (int i = 0; i < n; i++) {
        if (v[i] == '(') depth++;
        else if (v[i] == ')' && depth) depth--;
        else if (v[i] == ',' && !depth) {
            while (i > 0 && isspace((unsigned char)v[i - 1])) i--;
            return i;
        }
    }
    return n;
}

/* animation: name duration ease delay count direction fill play-state (faqat birinchisi) */
static int parse_anim(const char *v, int n, css_decl_t *d) {
    n = first_item(v, n);
    const char *tok[10];
    int tl[10], k = split_tokens(v, n, tok, tl, 10);
    if (!k) return 0;
    d->anim_name = 0; d->anim_dur = 0; d->anim_delay = 0; d->anim_iter = 1;
    d->anim_dir = 0; d->anim_fill = 0; d->anim_paused = 0; d->anim_ease = css_ease_default;
    int ntime = 0;
    for (int i = 0; i < k; i++) {
        const char *t = tok[i];
        int l = tl[i], x;
        float f;
        css_ease_t e;
        if (parse_time(t, l, &f)) { if (ntime++ == 0) d->anim_dur = f < 0 ? 0 : f; else d->anim_delay = f; }
        else if (parse_ease(t, l, &e)) d->anim_ease = e;
        else if (parse_iter(t, l, &f)) d->anim_iter = f;
        else if ((x = anim_dir(t, l)) > 0 || (x == 0 && !word_eq(t, l, "none"))) d->anim_dir = (uint8_t)x;
        else if ((x = anim_fill(t, l)) > 0) d->anim_fill = (uint8_t)x;
        else if (word_eq(t, l, "paused")) d->anim_paused = 1;
        else if (word_eq(t, l, "running")) d->anim_paused = 0;
        else if (word_eq(t, l, "none")) d->anim_name = 0;
        else d->anim_name = css_hash(t, l);
    }
    d->anim_set = 0xFF;
    return 1;
}

static uint8_t trans_prop(const char *t, int l) {
    if (word_eq(t, l, "all")) return CSS_TP_TRANSFORM | CSS_TP_OPACITY;
    if (word_eq(t, l, "transform") || word_eq(t, l, "-webkit-transform")) return CSS_TP_TRANSFORM;
    if (word_eq(t, l, "opacity")) return CSS_TP_OPACITY;
    return 0;
}

/* transition: [prop dur ease delay], ... */
static int parse_trans(const char *v, int n, css_decl_t *d) {
    int cnt = 0;
    while (n > 0 && cnt < CSS_MAX_TRANS) {
        while (n > 0 && (isspace((unsigned char)*v) || *v == ',')) { v++; n--; }
        if (n <= 0) break;
        int il = first_item(v, n);
        const char *tok[6];
        int tl[6], k = split_tokens(v, il, tok, tl, 6), ntime = 0;
        uint8_t prop = CSS_TP_TRANSFORM | CSS_TP_OPACITY;
        float dur = 0, delay = 0;
        css_ease_t e = css_ease_default;
        for (int i = 0; i < k; i++) {
            float f;
            css_ease_t te;
            if (parse_time(tok[i], tl[i], &f)) { if (ntime++ == 0) dur = f < 0 ? 0 : f; else delay = f; }
            else if (parse_ease(tok[i], tl[i], &te)) e = te;
            else if (word_eq(tok[i], tl[i], "none")) prop = 0;
            else prop = trans_prop(tok[i], tl[i]);
        }
        d->tr_prop[cnt] = prop;
        d->tr_dur[cnt] = dur;
        d->tr_delay[cnt] = delay;
        d->tr_ease[cnt] = e;
        cnt++;
        v += il;
        n -= il;
    }
    if (!cnt) return 0;
    d->tr_n = d->tr_nd = d->tr_ndl = d->tr_ne = (uint8_t)cnt;
    d->tr_set = CT_PROP | CT_DUR | CT_DELAY | CT_EASE;
    return 1;
}

/* transition-property/-duration/-delay/-timing-function: ro'yxat. which: 0..3 */
static int parse_trans_list(const char *v, int n, int which, css_decl_t *d) {
    int cnt = 0;
    uint8_t pr[CSS_MAX_TRANS];
    float fv[CSS_MAX_TRANS];
    css_ease_t ev[CSS_MAX_TRANS];
    while (n > 0 && cnt < CSS_MAX_TRANS) {
        while (n > 0 && (isspace((unsigned char)*v) || *v == ',')) { v++; n--; }
        if (n <= 0) break;
        int il = first_item(v, n);
        if (which == 0) pr[cnt] = word_eq(v, il, "none") ? 0 : trans_prop(v, il);
        else if (which == 3) { if (!parse_ease(v, il, &ev[cnt])) return 0; }
        else if (!parse_time(v, il, &fv[cnt])) return 0;
        cnt++;
        v += il;
        n -= il;
    }
    if (!cnt) return 0;
    for (int i = 0; i < cnt; i++) {
        if (which == 0) d->tr_prop[i] = pr[i];
        else if (which == 1) d->tr_dur[i] = fv[i] < 0 ? 0 : fv[i];
        else if (which == 2) d->tr_delay[i] = fv[i];
        else d->tr_ease[i] = ev[i];
    }
    if (which == 0) { d->tr_n = (uint8_t)cnt; d->tr_set |= CT_PROP; }
    else if (which == 1) { d->tr_nd = (uint8_t)cnt; d->tr_set |= CT_DUR; }
    else if (which == 2) { d->tr_ndl = (uint8_t)cnt; d->tr_set |= CT_DELAY; }
    else { d->tr_ne = (uint8_t)cnt; d->tr_set |= CT_EASE; }
    return 1;
}

/* animation-* va transition-* xususiyatlari. 1 — qabul qilindi (bit2 o'rnatiladi). */
static int anim_decl(const char *prop, const char *v, int vl, css_decl_t *d, uint32_t *bit2) {
    float f;
    int x;
    css_ease_t e;
    int fl = first_item(v, vl);
    if (!strcmp(prop, "opacity")) {
        if (!tf_num(v, vl, &f)) return 1;
        d->opacity = f < 0 ? 0 : f > 1 ? 1 : f;
        *bit2 = CP2_OPACITY;
        return 1;
    }
    if (!strncmp(prop, "animation", 9)) {
        const char *s = prop + 9;
        uint8_t m = 0;
        if (!*s) { if (parse_anim(v, vl, d)) *bit2 = CP2_ANIM; return 1; }
        if (!strcmp(s, "-name")) {
            m = CA_NAME;
            d->anim_name = word_eq(v, fl, "none") ? 0 : css_hash(v, fl);
        } else if (!strcmp(s, "-duration")) {
            if (!parse_time(v, fl, &f)) return 1;
            m = CA_DUR; d->anim_dur = f < 0 ? 0 : f;
        } else if (!strcmp(s, "-delay")) {
            if (!parse_time(v, fl, &f)) return 1;
            m = CA_DELAY; d->anim_delay = f;
        } else if (!strcmp(s, "-iteration-count")) {
            if (!parse_iter(v, fl, &f)) return 1;
            m = CA_ITER; d->anim_iter = f;
        } else if (!strcmp(s, "-direction")) {
            if ((x = anim_dir(v, fl)) < 0) return 1;
            m = CA_DIR; d->anim_dir = (uint8_t)x;
        } else if (!strcmp(s, "-fill-mode")) {
            if ((x = anim_fill(v, fl)) < 0) return 1;
            m = CA_FILL; d->anim_fill = (uint8_t)x;
        } else if (!strcmp(s, "-timing-function")) {
            if (!parse_ease(v, fl, &e)) return 1;
            m = CA_EASE; d->anim_ease = e;
        } else if (!strcmp(s, "-play-state")) {
            m = CA_PLAY; d->anim_paused = (uint8_t)word_eq(v, fl, "paused");
        } else return 0;
        d->anim_set |= m;
        *bit2 = CP2_ANIM;
        return 1;
    }
    if (!strncmp(prop, "transition", 10)) {
        const char *s = prop + 10;
        int ok = 0;
        if (!*s) ok = parse_trans(v, vl, d);
        else if (!strcmp(s, "-property")) ok = parse_trans_list(v, vl, 0, d);
        else if (!strcmp(s, "-duration")) ok = parse_trans_list(v, vl, 1, d);
        else if (!strcmp(s, "-delay")) ok = parse_trans_list(v, vl, 2, d);
        else if (!strcmp(s, "-timing-function")) ok = parse_trans_list(v, vl, 3, d);
        else return 0;
        if (ok) *bit2 = CP2_TRANS;
        return 1;
    }
    return 0;
}

static void put_utf8(char *b, int *n, int cap, unsigned cp) {
    char t[4];
    int l;
    if (cp < 0x80) { t[0] = (char)cp; l = 1; }
    else if (cp < 0x800) { t[0] = (char)(0xC0 | (cp >> 6)); t[1] = (char)(0x80 | (cp & 63)); l = 2; }
    else if (cp < 0x10000) { t[0] = (char)(0xE0 | (cp >> 12)); t[1] = (char)(0x80 | ((cp >> 6) & 63)); t[2] = (char)(0x80 | (cp & 63)); l = 3; }
    else if (cp < 0x110000) {
        t[0] = (char)(0xF0 | (cp >> 18)); t[1] = (char)(0x80 | ((cp >> 12) & 63));
        t[2] = (char)(0x80 | ((cp >> 6) & 63)); t[3] = (char)(0x80 | (cp & 63)); l = 4;
    } else return;
    if (*n + l >= cap) return;
    memcpy(b + *n, t, (size_t)l);
    *n += l;
}

/* content: "satr" (\XXXX qochishlari bilan), attr(x), open-quote, close-quote, none, normal. 1 — qabul */
static int parse_content(const char *v, int vl, css_decl_t *d) {
    char b[48];
    int n = 0, cap = (int)sizeof(b);
    const char *p = v, *e = v + vl;
    memset(d->content, 0, sizeof(d->content));
    d->content_none = 0;
    if (word_eq(v, vl, "none") || word_eq(v, vl, "normal")) { d->content_none = 1; return 1; }
    while (p < e) {
        p = skip_ws(p, e);
        if (p >= e) break;
        if (*p == '"' || *p == '\'') {
            char q = *p++;
            while (p < e && *p != q) {
                if (*p == '\\' && p + 1 < e) {
                    p++;
                    if (isxdigit((unsigned char)*p)) {
                        unsigned cp = 0;
                        int k = 0;
                        while (p < e && k < 6 && isxdigit((unsigned char)*p)) {
                            cp = cp * 16 + (unsigned)(isdigit((unsigned char)*p) ? *p - '0' : (tolower((unsigned char)*p) - 'a' + 10));
                            p++; k++;
                        }
                        if (p < e && *p == ' ') p++;
                        if (cp == 0xA) cp = ' ';
                        put_utf8(b, &n, cap, cp ? cp : 0xFFFD);
                        continue;
                    }
                    if (*p == '\n') { p++; continue; }
                }
                if ((unsigned char)*p >= 0x20 && n + 1 < cap) b[n++] = *p;
                p++;
            }
            if (p < e) p++;
        } else if (e - p > 5 && !strncasecmp(p, "attr(", 5)) {
            const char *s = skip_ws(p + 5, e), *t = s;
            while (t < e && is_ident(*t)) t++;
            if (t > s && n + (t - s) + 2 < cap) {
                b[n++] = '\x01';
                for (const char *k = s; k < t; k++) b[n++] = (char)tolower((unsigned char)*k);
                b[n++] = '\x01';
            }
            while (t < e && *t != ')') t++;
            p = t < e ? t + 1 : e;
        } else if (e - p >= 10 && !strncasecmp(p, "open-quote", 10)) { put_utf8(b, &n, cap, 0x201C); p += 10; }
        else if (e - p >= 11 && !strncasecmp(p, "close-quote", 11)) { put_utf8(b, &n, cap, 0x201D); p += 11; }
        else {
            /* counter(), url() va boshqalar — o'tkazib yuboriladi */
            int par = 0;
            while (p < e && (par || !isspace((unsigned char)*p))) {
                if (*p == '(') par++;
                else if (*p == ')' && par) par--;
                p++;
            }
        }
    }
    b[n] = 0;
    memcpy(d->content, b, (size_t)n + 1);
    return 1;
}

static void decl_one(const char *p, int pl, const char *v, int vl, int imp, css_decl_t *d) {
    char prop[32];
    if (pl <= 0 || pl > 31) return;
    for (int i = 0; i < pl; i++) prop[i] = (char)tolower((unsigned char)p[i]);
    prop[pl] = 0;
    uint32_t bit = 0, bit2 = 0;
    if (!strncmp(prop, "-webkit-", 8) &&
        (!strncmp(prop + 8, "animation", 9) || !strncmp(prop + 8, "transition", 10) || !strncmp(prop + 8, "transform", 9)))
        memmove(prop, prop + 8, strlen(prop + 8) + 1);
    if ((prop[0] == 'a' || prop[0] == 't' || prop[0] == 'o') && anim_decl(prop, v, vl, d, &bit2)) {
    } else if (!strcmp(prop, "content")) {
        if (parse_content(v, vl, d)) bit2 = CP2_CONTENT;
    } else if (!strcmp(prop, "position")) {
        static const char *pk[] = { "static", "relative", "absolute", "fixed", "sticky" };
        for (int i = 0; i < 5; i++)
            if (word_eq(v, vl, pk[i])) { d->pos = (uint8_t)i; bit2 = CP2_POS; }
    } else if (!strcmp(prop, "top") || !strcmp(prop, "right") || !strcmp(prop, "bottom") || !strcmp(prop, "left") ||
               !strcmp(prop, "inset")) {
        int sd = prop[0] == 't' ? 0 : prop[0] == 'r' ? 1 : prop[0] == 'b' ? 2 : prop[0] == 'l' ? 3 : -1;
        const char *tok[4];
        int tl[4], k = sd < 0 ? split_tokens(v, vl, tok, tl, 4) : 1;
        if (sd >= 0) { tok[0] = v; tl[0] = vl; }
        for (int i = 0; i < 4 && k > 0; i++) {
            if (sd >= 0 && i != sd) continue;
            int ti = sd >= 0 ? 0 : (k == 1 ? 0 : k == 2 ? i % 2 : k == 3 ? (i == 3 ? 1 : i) : i);
            const char *t = tok[ti];
            int n = tl[ti];
            float px;
            char buf[24];
            if (word_eq(t, n, "auto")) { d->off_unit[i] = CSS_LEN_AUTO; d->off[i] = 0; }
            else if (n > 1 && n < 23 && t[n - 1] == '%') {
                memcpy(buf, t, (size_t)n - 1);
                buf[n - 1] = 0;
                float p = strtof(buf, NULL);
                d->off_unit[i] = CSS_LEN_PCT;
                d->off[i] = (int16_t)(p < -1000 ? -1000 : p > 1000 ? 1000 : p);
            } else if (n > 1 && n < 23 && t[0] == '-' && length_px(t + 1, n - 1, &px)) {
                d->off_unit[i] = CSS_LEN_PX;
                d->off[i] = (int16_t)(px > 30000 ? -30000 : -px);
            } else if (length_px(t, n, &px)) {
                d->off_unit[i] = CSS_LEN_PX;
                d->off[i] = (int16_t)(px > 30000 ? 30000 : px);
            } else continue;
            bit2 |= (uint32_t)CP2_TOP << i;
        }
    } else if (!strcmp(prop, "z-index")) {
        char buf[16];
        if (word_eq(v, vl, "auto")) { d->z = CSS_Z_AUTO; bit2 = CP2_Z; }
        else if (vl > 0 && vl < 15) {
            memcpy(buf, v, (size_t)vl);
            buf[vl] = 0;
            char *end;
            long z = strtol(buf, &end, 10);
            if (!*end) { d->z = (int16_t)(z < -1000 ? -1000 : z > 1000 ? 1000 : z); bit2 = CP2_Z; }
        }
    } else if (!strcmp(prop, "grid-template-columns")) {
        if (parse_tracks(v, vl, d)) bit2 = CP2_GRIDCOLS;
    } else if (!strcmp(prop, "grid-column")) {
        if (parse_gridcol(v, vl, d)) bit2 = CP2_GRIDCOL;
    } else if (!strcmp(prop, "grid-row")) {
        if (parse_gridline(v, vl, &d->gr_start, &d->gr_end, &d->gr_span)) bit2 = CP2_GRIDROW;
    } else if (!strcmp(prop, "grid-row-start") || !strcmp(prop, "grid-row-end")) {
        int8_t a, b;
        uint8_t sp;
        if (parse_gridline(v, vl, &a, &b, &sp) && !b) {
            if (!(d->set2 & CP2_GRIDROW)) { d->gr_start = d->gr_end = 0; d->gr_span = 0; }
            if (prop[9] == 's') d->gr_start = a; else d->gr_end = a;
            if (sp) d->gr_span = sp;
            bit2 = CP2_GRIDROW;
        }
    } else if (!strcmp(prop, "grid-area")) {
        const char *sl = memchr(v, '/', (size_t)vl);
        int isnum = vl > 0 && (isdigit((unsigned char)v[0]) || v[0] == '-' || !strncasecmp(v, "span", 4) || !strncasecmp(v, "auto", 4));
        if (sl || isnum) { /* row-start / column-start / row-end / column-end */
            const char *p[4];
            int pl[4], np = 0;
            for (const char *a = v, *e = v + vl; a <= e && np < 4;) {
                const char *x = memchr(a, '/', (size_t)(e - a));
                if (!x) x = e;
                p[np] = a; pl[np++] = (int)(x - a);
                a = x + 1;
                if (x == e) break;
            }
            int8_t ln[4] = { 0, 0, 0, 0 };
            uint8_t sp[4] = { 0, 0, 0, 0 };
            int ok = 1;
            for (int k = 0; k < np && ok; k++) {
                int8_t dummy;
                ok = parse_gridline(p[k], pl[k], &ln[k], &dummy, &sp[k]);
            }
            if (ok) {
                d->gr_start = ln[0]; d->gr_end = np > 2 ? ln[2] : 0;
                d->gr_span = np > 2 && sp[2] ? sp[2] : sp[0];
                d->gc_start = np > 1 ? ln[1] : 0; d->gc_end = np > 3 ? ln[3] : 0;
                d->gc_span = np > 3 && sp[3] ? sp[3] : (np > 1 ? sp[1] : 0);
                if (d->gc_span > CSS_MAX_TRACKS) d->gc_span = CSS_MAX_TRACKS;
                d->garea = 0;
                bit2 = CP2_GRIDROW | CP2_GRIDCOL | CP2_GRIDAREA;
            }
        } else {
            int l = vl;
            while (l > 0 && isspace((unsigned char)v[l - 1])) l--;
            int ok = l > 0;
            for (int k = 0; k < l; k++)
                if (isspace((unsigned char)v[k])) ok = 0;
            if (ok) { d->garea = name_hash(v, l); bit2 = CP2_GRIDAREA; }
        }
    } else if (!strcmp(prop, "grid-template-areas")) {
        if (parse_areas(v, vl, d)) bit2 = CP2_AREAS;
    } else if (!strcmp(prop, "grid-template-rows") || !strcmp(prop, "grid-auto-rows")) {
        css_decl_t t;
        memset(&t, 0, sizeof(t));
        if (parse_tracks(v, vl, &t) && !t.autofill) {
            if (prop[5] == 't') {
                d->nrtrack = t.ntrack;
                memcpy(d->rtrk_unit, t.trk_unit, sizeof(d->rtrk_unit));
                memcpy(d->rtrk_v, t.trk_v, sizeof(d->rtrk_v));
                memcpy(d->rtrk_min, t.trk_min, sizeof(d->rtrk_min));
                bit2 = CP2_GRIDROWS;
            } else if (t.ntrack >= 1) {
                d->rauto_unit = t.trk_unit[0]; d->rauto_v = t.trk_v[0]; d->rauto_min = t.trk_min[0];
                bit2 = CP2_AUTOROWS;
            }
        }
    } else if (!strcmp(prop, "grid-column-start") || !strcmp(prop, "grid-column-end")) {
        css_decl_t t;
        memset(&t, 0, sizeof(t));
        if (parse_gridcol(v, vl, &t)) {
            if (!(d->set2 & CP2_GRIDCOL)) { d->gc_start = d->gc_end = 0; d->gc_span = 0; }
            if (prop[12] == 's') { d->gc_start = t.gc_start; if (t.gc_span) d->gc_span = t.gc_span; }
            else { d->gc_end = t.gc_start; if (t.gc_span) d->gc_span = t.gc_span; }
            bit2 = CP2_GRIDCOL;
        }
    } else if (!strcmp(prop, "overflow") || !strcmp(prop, "overflow-x") || !strcmp(prop, "overflow-y")) {
        /* hidden/clip — kesiladi; auto/scroll — kesiladi va ichida aylantiriladi */
        const char *tok[2];
        int tl[2], k = split_tokens(v, vl, tok, tl, 2);
        if (k >= 1) {
            int ax[2];
            for (int i = 0; i < 2; i++) {
                const char *t = tok[i < k ? i : 0];
                int l = tl[i < k ? i : 0];
                ax[i] = (word_eq(t, l, "hidden") || word_eq(t, l, "clip")) ? 1
                      : (word_eq(t, l, "auto") || word_eq(t, l, "scroll") || word_eq(t, l, "overlay")) ? 2 : 0;
            }
            int mx = (ax[0] ? 1 : 0) | (ax[0] == 2 ? 4 : 0), my = (ax[1] ? 2 : 0) | (ax[1] == 2 ? 8 : 0);
            if (prop[8] == '-') {
                int keep = d->set2 & CP2_OVERFLOW ? d->overflow : 0;
                int one = (ax[0] ? 1 : 0) | (ax[0] == 2 ? 4 : 0);
                if (prop[9] == 'x') d->overflow = (uint8_t)((keep & 10) | one);
                else d->overflow = (uint8_t)((keep & 5) | (one << 1));
            } else d->overflow = (uint8_t)(mx | my);
            bit2 = CP2_OVERFLOW;
        }
    } else if (!strcmp(prop, "box-sizing")) {
        if (word_eq(v, vl, "border-box")) { d->bsz = 1; bit2 = CP2_BOXSIZING; }
        else if (word_eq(v, vl, "content-box")) { d->bsz = 0; bit2 = CP2_BOXSIZING; }
    } else if (!strcmp(prop, "transform")) {
        if (parse_transform(v, vl, d->tf)) bit2 = CP2_TRANSFORM;
    } else if (!strcmp(prop, "transform-origin")) {
        if (parse_torigin(v, vl, d->tor)) bit2 = CP2_TORIGIN;
    } else if (!strcmp(prop, "max-height")) {
        float px;
        if (length_px(v, vl, &px)) { d->maxh = (int16_t)(px < 0 ? 0 : px > 30000 ? 30000 : px); bit2 = CP2_MAXH; }
    } else if (!strcmp(prop, "height") || !strcmp(prop, "min-height")) {
        float px;
        if (length_px(v, vl, &px)) {
            int16_t h = (int16_t)(px < 0 ? 0 : px > 30000 ? 30000 : px);
            if (prop[0] == 'h') { d->height = h; bit2 = CP2_HEIGHT; }
            else { d->minh = h; bit2 = CP2_MINH; }
        }
    } else if (!strcmp(prop, "color")) {
        uint32_t c;
        if (css_color(v, vl, &c)) { d->color = c; bit = CP_COLOR; }
    } else if (!strcmp(prop, "background-image")) {
        if (parse_gradient(v, vl, &d->grad)) { bit2 = CP2_GRAD; if (!(d->set & CP_BG)) { d->bg = grad_mid(&d->grad); bit = CP_BG; } }
        else if (word_eq(v, vl, "none")) { memset(&d->grad, 0, sizeof(d->grad)); bit2 = CP2_GRAD; }
    } else if (!strcmp(prop, "box-shadow") || !strcmp(prop, "-webkit-box-shadow")) {
        if (parse_shadow(v, vl, &d->shadow)) bit2 = CP2_SHADOW;
    } else if (!strcmp(prop, "background") && parse_gradient(v, vl, &d->grad)) {
        bit2 = CP2_GRAD;
        d->bg = grad_mid(&d->grad);
        bit = CP_BG;
    } else if (!strcmp(prop, "background-color") || !strcmp(prop, "background")) {
        uint32_t c;
        if (prop[10] == 0) { memset(&d->grad, 0, sizeof(d->grad)); bit2 = CP2_GRAD; } /* background: rang — gradient o'chadi */
        if (word_eq(v, vl, "none")) { d->bg = 0; bit = CP_BG; }
        else {
            const char *tok[12];
            int tl[12], k = split_tokens(v, vl, tok, tl, 12);
            for (int i = 0; i < k; i++)
                if (css_color(tok[i], tl[i], &c)) { d->bg = c; bit = CP_BG; break; }
        }
    } else if (!strcmp(prop, "font-size")) {
        if (font_size(v, vl, d)) bit = CP_FSIZE;
    } else if (!strcmp(prop, "font-weight")) {
        int b;
        if (weight_bold(v, vl, &b)) { d->bold = (uint8_t)b; bit = CP_WEIGHT; }
    } else if (!strcmp(prop, "font-style")) {
        d->italic = (uint8_t)(has_word(v, vl, "italic") || has_word(v, vl, "oblique"));
        bit = CP_ITALIC;
    } else if (!strcmp(prop, "font")) {
        const char *tok[12];
        int tl[12], k = split_tokens(v, vl, tok, tl, 12), b;
        for (int i = 0; i < k; i++) {
            if (weight_bold(tok[i], tl[i], &b)) { d->bold = (uint8_t)b; bit |= CP_WEIGHT; }
            else if (word_eq(tok[i], tl[i], "italic")) { d->italic = 1; bit |= CP_ITALIC; }
            else if (isdigit((unsigned char)tok[i][0]) || tok[i][0] == '.') {
                int sl = 0;
                while (sl < tl[i] && tok[i][sl] != '/') sl++;
                if (font_size(tok[i], sl, d)) bit |= CP_FSIZE;
                /* o'lchamdan keyingi qism (line-height'siz) — shrift oilasi */
                int j = i + 1;
                if (j < k && tok[j][0] == '/') j++;
                if (j < k) {
                    const char *fa = tok[j];
                    if (parse_family(fa, (int)(v + vl - fa), d->ffam, sizeof(d->ffam))) bit2 = CP2_FFAM;
                }
                break;
            }
        }
    } else if (!strcmp(prop, "font-family")) {
        if (parse_family(v, vl, d->ffam, sizeof(d->ffam))) bit2 = CP2_FFAM;
    } else if (!strcmp(prop, "text-shadow")) {
        if (parse_shadow(v, vl, &d->tshadow)) bit2 = CP2_TSHADOW;
    } else if (!strcmp(prop, "filter") || !strcmp(prop, "-webkit-filter")) {
        if (parse_filter(v, vl, &d->filter)) bit2 = CP2_FILTER;
    } else if (!strcmp(prop, "text-align")) {
        if (word_eq(v, vl, "center")) d->align = CSS_ALIGN_CENTER;
        else if (word_eq(v, vl, "right") || word_eq(v, vl, "end")) d->align = CSS_ALIGN_RIGHT;
        else d->align = CSS_ALIGN_LEFT;
        bit = CP_ALIGN;
    } else if (!strcmp(prop, "display")) {
        if (word_eq(v, vl, "none")) d->display = CSS_DISP_NONE;
        else if (has_word(v, vl, "flex") || has_word(v, vl, "inline-flex")) d->display = CSS_DISP_FLEX;
        else if (has_word(v, vl, "grid") || has_word(v, vl, "inline-grid")) d->display = CSS_DISP_GRID;
        else if (has_word(v, vl, "inline") || has_word(v, vl, "inline-block") ||
                 word_eq(v, vl, "contents") || word_eq(v, vl, "table-cell"))
            d->display = CSS_DISP_INLINE;
        else d->display = CSS_DISP_BLOCK;
        bit = CP_DISPLAY;
    } else if (!strcmp(prop, "visibility")) {
        d->hidden = (uint8_t)(word_eq(v, vl, "hidden") || word_eq(v, vl, "collapse"));
        bit = CP_VIS;
    } else if (!strcmp(prop, "text-decoration") || !strcmp(prop, "text-decoration-line")) {
        d->underline = (uint8_t)has_word(v, vl, "underline");
        bit = CP_DECO;
    } else if (!strcmp(prop, "padding")) {
        const char *tok[4];
        int tl[4], k = split_tokens(v, vl, tok, tl, 4);
        float px[4];
        int ok[4];
        for (int i = 0; i < k; i++) ok[i] = length_px(tok[i], tl[i], &px[i]);
        /* 1 qiymat: hammasi; 2: vertikal gorizontal; 3: yuqori gorizontal past; 4: soat yo'nalishida */
        static const int map[5][4] = { { 0 }, { 0, 0, 0, 0 }, { 0, 1, 0, 1 }, { 0, 1, 2, 1 }, { 0, 1, 2, 3 } };
        if (k >= 1 && k <= 4) {
            int all = 1;
            for (int i = 0; i < k; i++) all &= ok[i];
            if (all) {
                for (int sd = 0; sd < 4; sd++) d->pad[sd] = clamp_margin(px[map[k][sd]]);
                bit = CP_PAD;
            }
        }
    } else if (!strncmp(prop, "padding-", 8)) {
        float px;
        int sd = !strcmp(prop + 8, "top") ? 0 : !strcmp(prop + 8, "right") ? 1 : !strcmp(prop + 8, "bottom") ? 2
               : !strcmp(prop + 8, "left") ? 3 : -1;
        if (sd >= 0 && length_px(v, vl, &px)) { d->pad[sd] = clamp_margin(px); bit = (uint32_t)CP_PT << sd; }
    } else if (!strcmp(prop, "border") || !strcmp(prop, "border-top") || !strcmp(prop, "border-right") ||
               !strcmp(prop, "border-bottom") || !strcmp(prop, "border-left")) {
        /* "1px solid #ccc" — kenglik, uslub, rang istalgan tartibda */
        const char *tok[6];
        int tl[6], k = split_tokens(v, vl, tok, tl, 6);
        float w = 3; /* medium */
        int none = 0, style = 0;
        uint32_t c, col = 0;
        int has_col = 0;
        for (int i = 0; i < k; i++) {
            float px;
            if (word_eq(tok[i], tl[i], "none") || word_eq(tok[i], tl[i], "hidden")) none = 1;
            else if (word_eq(tok[i], tl[i], "thin")) w = 1;
            else if (word_eq(tok[i], tl[i], "medium")) w = 3;
            else if (word_eq(tok[i], tl[i], "thick")) w = 5;
            else if (length_px(tok[i], tl[i], &px)) w = px;
            else if (word_eq(tok[i], tl[i], "solid") || word_eq(tok[i], tl[i], "dashed") ||
                     word_eq(tok[i], tl[i], "dotted") || word_eq(tok[i], tl[i], "double") ||
                     word_eq(tok[i], tl[i], "groove") || word_eq(tok[i], tl[i], "ridge") ||
                     word_eq(tok[i], tl[i], "inset") || word_eq(tok[i], tl[i], "outset"))
                style = 1;
            else if (css_color(tok[i], tl[i], &c)) { col = c; has_col = 1; }
        }
        if (k == 1 && word_eq(tok[0], tl[0], "0")) none = 1;
        uint8_t bw = none || !style ? 0 : clamp_bw(w);
        if (k > 0) {
            int sd = prop[6] == 0 ? -1 : prop[7] == 't' ? 0 : prop[7] == 'r' ? 1 : prop[7] == 'b' ? 2 : 3;
            if (sd < 0) {
                for (int i = 0; i < 4; i++) d->bw[i] = bw;
                bit = CP_BORDER;
            } else {
                d->bw[sd] = bw;
                bit = (uint32_t)CP_BT << sd;
            }
            d->bcolor = has_col ? col : 0;
            bit |= CP_BCOLOR;
        }
    } else if (!strcmp(prop, "border-width")) {
        const char *tok[4];
        int tl[4], k = split_tokens(v, vl, tok, tl, 4);
        static const int map[5][4] = { { 0 }, { 0, 0, 0, 0 }, { 0, 1, 0, 1 }, { 0, 1, 2, 1 }, { 0, 1, 2, 3 } };
        float px[4];
        int all = k >= 1 && k <= 4;
        for (int i = 0; i < k && all; i++) all = length_px(tok[i], tl[i], &px[i]);
        if (all) {
            for (int sd = 0; sd < 4; sd++) d->bw[sd] = clamp_bw(px[map[k][sd]]);
            bit = CP_BORDER;
        }
    } else if (!strcmp(prop, "border-color")) {
        uint32_t c;
        const char *tok[4];
        int tl[4], k = split_tokens(v, vl, tok, tl, 4);
        if (k > 0 && css_color(tok[0], tl[0], &c)) { d->bcolor = c; bit = CP_BCOLOR; }
    } else if (!strcmp(prop, "border-style")) {
        if (word_eq(v, vl, "none") || word_eq(v, vl, "hidden")) {
            memset(d->bw, 0, sizeof(d->bw));
            bit = CP_BORDER;
        }
    } else if (!strcmp(prop, "border-radius")) {
        const char *tok[4];
        int tl[4], k = split_tokens(v, vl, tok, tl, 4);
        float px;
        if (k > 0) {
            int pl = tl[0];
            if (pl > 1 && tok[0][pl - 1] == '%') { /* 50% — doira; katta radius sifatida */
                px = 999;
                bit = CP_RADIUS;
            } else if (length_px(tok[0], pl, &px)) bit = CP_RADIUS;
            if (bit) d->radius = (int16_t)(px < 0 ? 0 : px > 999 ? 999 : px);
        }
    } else if (!strcmp(prop, "flex-direction")) {
        d->fdir = (uint8_t)(word_eq(v, vl, "column") || word_eq(v, vl, "column-reverse"));
        bit = CP_FDIR;
    } else if (!strcmp(prop, "flex-wrap")) {
        d->fwrap = (uint8_t)(word_eq(v, vl, "wrap") || word_eq(v, vl, "wrap-reverse"));
        bit = CP_FWRAP;
    } else if (!strcmp(prop, "flex-flow")) {
        const char *tok[2];
        int tl[2], k = split_tokens(v, vl, tok, tl, 2);
        for (int i = 0; i < k; i++) {
            if (word_eq(tok[i], tl[i], "column") || word_eq(tok[i], tl[i], "column-reverse")) { d->fdir = 1; bit |= CP_FDIR; }
            else if (word_eq(tok[i], tl[i], "row") || word_eq(tok[i], tl[i], "row-reverse")) { d->fdir = 0; bit |= CP_FDIR; }
            else if (word_eq(tok[i], tl[i], "wrap")) { d->fwrap = 1; bit |= CP_FWRAP; }
            else if (word_eq(tok[i], tl[i], "nowrap")) { d->fwrap = 0; bit |= CP_FWRAP; }
        }
    } else if (!strcmp(prop, "justify-content")) {
        static const struct { const char *k; int v; } jc[] = {
            { "center", CSS_JC_CENTER }, { "flex-end", CSS_JC_END }, { "end", CSS_JC_END }, { "right", CSS_JC_END },
            { "space-between", CSS_JC_BETWEEN }, { "space-around", CSS_JC_AROUND }, { "space-evenly", CSS_JC_EVENLY },
        };
        d->justify = CSS_JC_START;
        for (size_t i = 0; i < sizeof(jc) / sizeof(jc[0]); i++)
            if (has_word(v, vl, jc[i].k)) d->justify = (uint8_t)jc[i].v;
        bit = CP_JUSTIFY;
    } else if (!strcmp(prop, "align-items")) {
        if (has_word(v, vl, "center")) d->aligni = CSS_AI_CENTER;
        else if (has_word(v, vl, "flex-start") || has_word(v, vl, "start") || has_word(v, vl, "baseline")) d->aligni = CSS_AI_START;
        else if (has_word(v, vl, "flex-end") || has_word(v, vl, "end")) d->aligni = CSS_AI_END;
        else d->aligni = CSS_AI_STRETCH;
        bit = CP_ALIGNI;
    } else if (!strcmp(prop, "gap") || !strcmp(prop, "grid-gap") || !strcmp(prop, "row-gap") || !strcmp(prop, "column-gap")) {
        const char *tok[2];
        int tl[2], k = split_tokens(v, vl, tok, tl, 2);
        float a, b;
        if (k > 0 && length_px(tok[0], tl[0], &a)) {
            b = a;
            if (k > 1 && !length_px(tok[1], tl[1], &b)) b = a;
            if (prop[0] == 'r') d->gap_r = clamp_margin(a);
            else if (prop[0] == 'c') d->gap_c = clamp_margin(a);
            else { d->gap_r = clamp_margin(a); d->gap_c = clamp_margin(b); }
            bit = CP_GAP;
        }
    } else if (!strcmp(prop, "flex-grow")) {
        char buf[16];
        if (vl > 0 && vl < 16) {
            memcpy(buf, v, (size_t)vl);
            buf[vl] = 0;
            float g = strtof(buf, NULL);
            d->grow = g < 0 ? 0 : g > 100 ? 100 : g;
            bit = CP_GROW;
        }
    } else if (!strcmp(prop, "flex-basis") || !strcmp(prop, "width")) {
        int is_w = prop[0] == 'w';
        uint8_t unit = CSS_LEN_AUTO;
        int16_t val = 0;
        float px;
        if (vl > 1 && v[vl - 1] == '%') {
            char buf[16];
            if (vl < 16) {
                memcpy(buf, v, (size_t)vl - 1);
                buf[vl - 1] = 0;
                float p = strtof(buf, NULL);
                unit = CSS_LEN_PCT;
                val = (int16_t)(p < 0 ? 0 : p > 100 ? 100 : p);
            }
        } else if (length_px(v, vl, &px)) {
            unit = CSS_LEN_PX;
            val = (int16_t)(px < 0 ? 0 : px > 30000 ? 30000 : px);
        }
        if (is_w) { d->width_unit = unit; d->width = val; bit = CP_WIDTH; }
        else { d->basis_unit = unit; d->basis = val; bit = CP_BASIS; }
    } else if (!strcmp(prop, "flex")) {
        /* flex: none | auto | <grow> [<shrink>] [<basis>] */
        const char *tok[3];
        int tl[3], k = split_tokens(v, vl, tok, tl, 3);
        if (k == 1 && word_eq(tok[0], tl[0], "none")) { d->grow = 0; d->basis_unit = CSS_LEN_AUTO; }
        else if (k == 1 && word_eq(tok[0], tl[0], "auto")) { d->grow = 1; d->basis_unit = CSS_LEN_AUTO; }
        else if (k >= 1) {
            /* birliksiz sonlar: grow, shrink; uzunlik/foiz/auto — basis. Faqat grow berilsa basis 0. */
            int nums = 0, has_basis = 0;
            d->grow = 1;
            for (int i = 0; i < k; i++) {
                char buf[16];
                float px;
                if (tl[i] > 15) continue;
                memcpy(buf, tok[i], (size_t)tl[i]);
                buf[tl[i]] = 0;
                char *end;
                float x = strtof(buf, &end);
                if (end != buf && !*end) {
                    if (nums == 0) d->grow = x < 0 ? 0 : x > 100 ? 100 : x;
                    nums++;
                } else if (end != buf && !strcmp(end, "%")) {
                    d->basis_unit = CSS_LEN_PCT; d->basis = (int16_t)(x < 0 ? 0 : x > 100 ? 100 : x); has_basis = 1;
                } else if (length_px(tok[i], tl[i], &px)) {
                    d->basis_unit = CSS_LEN_PX; d->basis = (int16_t)(px < 0 ? 0 : px > 30000 ? 30000 : px); has_basis = 1;
                } else if (word_eq(tok[i], tl[i], "auto")) {
                    d->basis_unit = CSS_LEN_AUTO; has_basis = 1;
                }
            }
            if (!has_basis) { d->basis_unit = CSS_LEN_PX; d->basis = 0; }
        }
        if (k >= 1) bit = CP_GROW | CP_BASIS;
    } else if (!strcmp(prop, "max-width")) {
        float px;
        if (word_eq(v, vl, "none")) { d->maxw = 0; bit = CP_MAXW; }
        else if (length_px(v, vl, &px)) { d->maxw = (int16_t)(px < 0 ? 0 : px > 30000 ? 30000 : px); bit = CP_MAXW; }
    } else if (!strcmp(prop, "margin")) {
        const char *tok[4];
        int tl[4], k = split_tokens(v, vl, tok, tl, 4);
        float px[4];
        int ok[4];
        for (int i = 0; i < k; i++) ok[i] = length_px(tok[i], tl[i], &px[i]);
        int it = 0, ib = k >= 3 ? 2 : 0, il = k == 4 ? 3 : k >= 2 ? 1 : 0;
        if (k > 0 && ok[it]) { d->mt = clamp_margin(px[it]); bit |= CP_MT; }
        if (k > 0 && ok[ib]) { d->mb = clamp_margin(px[ib]); bit |= CP_MB; }
        if (k > 0 && ok[il]) { d->ml = clamp_margin(px[il]); bit |= CP_ML; }
        if (k > 0) { /* "0 auto" — gorizontal markazlash */
            int ir = k >= 2 ? 1 : 0;
            d->mauto = (uint8_t)(word_eq(tok[il], tl[il], "auto") && word_eq(tok[ir], tl[ir], "auto"));
            bit |= CP_MAUTO;
        }
    } else if (!strcmp(prop, "margin-top") || !strcmp(prop, "margin-bottom") || !strcmp(prop, "margin-left")) {
        float px;
        if (length_px(v, vl, &px)) {
            if (prop[7] == 't') { d->mt = clamp_margin(px); bit = CP_MT; }
            else if (prop[7] == 'b') { d->mb = clamp_margin(px); bit = CP_MB; }
            else { d->ml = clamp_margin(px); bit = CP_ML; }
        }
    }
    d->set |= bit;
    if (imp) d->important |= bit;
    else d->important &= ~bit;
    d->set2 |= bit2;
    if (imp) d->important2 |= bit2;
    else d->important2 &= ~bit2;
}

void css_parse_decls(const char *text, int len, css_decl_t *out) {
    const char *p = text, *e = text + len;
    while (p < e) {
        p = skip_ws(p, e);
        if (p >= e) break;
        /* e'lon oxiri: ';' (qavs va qo'shtirnoqdan tashqarida) */
        const char *q = p;
        int depth = 0;
        char quote = 0;
        while (q < e) {
            if (quote) { if (*q == quote) quote = 0; }
            else if (*q == '"' || *q == '\'') quote = *q;
            else if (*q == '(') depth++;
            else if (*q == ')' && depth) depth--;
            else if (*q == ';' && !depth) break;
            q++;
        }
        const char *colon = memchr(p, ':', (size_t)(q - p));
        if (colon) {
            const char *pe = colon;
            while (pe > p && isspace((unsigned char)pe[-1])) pe--;
            const char *v = skip_ws(colon + 1, q), *ve = q;
            while (ve > v && isspace((unsigned char)ve[-1])) ve--;
            int imp = 0;
            for (const char *b = v; b < ve; b++)
                if (*b == '!' && ve - b >= 10 && !strncasecmp(skip_ws(b + 1, ve), "important", 9)) {
                    imp = 1;
                    ve = b;
                    while (ve > v && isspace((unsigned char)ve[-1])) ve--;
                    break;
                }
            decl_one(p, (int)(pe - p), v, (int)(ve - v), imp, out);
        }
        p = q + 1;
    }
}

/* ---------- Selektorlar ---------- */
static int add_ps(comp_t *c, pseudo_t p) {
    if (c->nps >= 16) return 0;
    pseudo_t *n = realloc(c->ps, sizeof(pseudo_t) * (size_t)(c->nps + 1));
    if (!n) return 0;
    c->ps = n;
    c->ps[c->nps++] = p;
    return 1;
}

/* an+b (odd, even, -n+3, 2n+1, 5 ...); 1 — to'g'ri */
static int parse_nth(const char *p, const char *e, int *a, int *b) {
    char buf[64];
    int n = 0;
    for (; p < e && n < 63; p++)
        if (!isspace((unsigned char)*p)) buf[n++] = (char)tolower((unsigned char)*p);
    buf[n] = 0;
    if (!n || p < e) return 0;
    if (!strcmp(buf, "odd")) { *a = 2; *b = 1; return 1; }
    if (!strcmp(buf, "even")) { *a = 2; *b = 0; return 1; }
    const char *q = buf;
    char *end;
    char *np = strchr(buf, 'n');
    if (np) {
        if (np == q) *a = 1;
        else if (np == q + 1 && (*q == '+' || *q == '-')) *a = *q == '-' ? -1 : 1;
        else {
            long v = strtol(q, &end, 10);
            if (end != np || v > 100000 || v < -100000) return 0;
            *a = (int)v;
        }
        q = np + 1;
        if (!*q) { *b = 0; return 1; }
        if (*q != '+' && *q != '-') return 0;
        if (!isdigit((unsigned char)q[1])) return 0;
    } else *a = 0;
    long v = strtol(q, &end, 10);
    if (*end || end == q || v > 100000 || v < -100000) return 0;
    *b = (int)v;
    return 1;
}

static int parse_compound(const char **pp, const char *e, comp_t *c, int *spec, int *need, int depth);

/* :not(a, b) argumenti — oddiy selektorlar ro'yxati */
static int parse_not(const char *p, const char *e, pseudo_t *ps, int *spec, int *need, int depth) {
    int best = 0;
    while (p < e) {
        p = skip_ws(p, e);
        if (ps->nsub >= 8) return 0;
        comp_t *n = realloc(ps->sub, sizeof(comp_t) * (size_t)(ps->nsub + 1));
        if (!n) return 0;
        ps->sub = n;
        comp_t *c = &ps->sub[ps->nsub++];
        memset(c, 0, sizeof(*c));
        int sp = 0;
        if (!parse_compound(&p, e, c, &sp, need, depth + 1)) return 0;
        if (sp > best) best = sp;
        p = skip_ws(p, e);
        if (p < e && *p != ',') return 0;
        if (p < e) p++;
    }
    if (!ps->nsub) return 0;
    *spec += best;
    return 1;
}

/* Bitta murakkab bo'lmagan selektor (teg, #id, .klass, [atribut], :psevdo). 1 — to'g'ri */
static int parse_compound(const char **pp, const char *e, comp_t *c, int *spec, int *need, int depth) {
    const char *p = *pp;
    int any = 0;
    while (p < e && !isspace((unsigned char)*p) && *p != '>' && *p != '+' && *p != '~' && *p != ',') {
        char ch = *p;
        if (ch == '*') { p++; any = 1; continue; }
        if (ch == '.' || ch == '#') {
            const char *s = ++p;
            while (p < e && is_ident(*p)) p++;
            if (p == s) return 0;
            if (ch == '#') {
                if (c->id) return 0;
                c->id = dupn(s, (int)(p - s));
                *spec += 100;
            } else {
                if (c->ncls >= MAX_CLS) return 0;
                c->cls[c->ncls++] = dupn(s, (int)(p - s));
                *spec += 10;
            }
            any = 1;
            continue;
        }
        if (ch == '[') {
            p = skip_ws(p + 1, e);
            const char *s = p;
            while (p < e && is_ident(*p)) p++;
            if (p == s || c->nas >= 8) return 0;
            asel_t at = { dupn(s, (int)(p - s)), NULL, 0, 0 };
            for (char *t = at.name; *t; t++) *t = (char)tolower((unsigned char)*t);
            p = skip_ws(p, e);
            if (p < e && *p != ']') {
                if (*p == '=') { at.op = '='; p++; }
                else if (p + 1 < e && strchr("~|^$*", *p) && p[1] == '=') { at.op = *p; p += 2; }
                else { free(at.name); return 0; }
                p = skip_ws(p, e);
                if (p < e && (*p == '"' || *p == '\'')) {
                    char q = *p++;
                    const char *vs = p;
                    while (p < e && *p != q) p++;
                    if (p >= e) { free(at.name); return 0; }
                    at.val = dupn(vs, (int)(p - vs));
                    p++;
                } else {
                    const char *vs = p;
                    while (p < e && is_ident(*p)) p++;
                    if (p == vs) { free(at.name); return 0; }
                    at.val = dupn(vs, (int)(p - vs));
                }
                p = skip_ws(p, e);
                if (p < e && (*p == 'i' || *p == 'I')) { at.icase = 1; p = skip_ws(p + 1, e); }
                else if (p < e && (*p == 's' || *p == 'S')) p = skip_ws(p + 1, e);
            }
            if (p >= e || *p != ']') { free(at.name); free(at.val); return 0; }
            p++;
            asel_t *na = realloc(c->as, sizeof(asel_t) * (size_t)(c->nas + 1));
            if (!na) { free(at.name); free(at.val); return 0; }
            c->as = na;
            c->as[c->nas++] = at;
            *spec += 10;
            *need |= CSS_NEED_ATTR;
            any = 1;
            continue;
        }
        if (ch == ':') {
            p++;
            if (p < e && *p == ':') return 0; /* ::before va h.k. — qo'llanmaydi */
            const char *s = p;
            while (p < e && is_ident(*p)) p++;
            int l = (int)(p - s);
            if (!l) return 0;
            char nm[32];
            if (l > 31) return 0;
            for (int i = 0; i < l; i++) nm[i] = (char)tolower((unsigned char)s[i]);
            nm[l] = 0;
            const char *as = NULL, *ae = NULL;
            if (p < e && *p == '(') {
                int par = 1;
                as = ++p;
                while (p < e && par) {
                    if (*p == '(') par++;
                    else if (*p == ')') par--;
                    if (par) p++;
                }
                if (p >= e) return 0;
                ae = p++;
            }
            pseudo_t ps = { 0, 0, 0, NULL, 0 };
            int pspec = 10;
            static const struct { const char *n; int kind, a, b; } simple[] = {
                { "first-child", PS_NTH, 0, 1 }, { "last-child", PS_NTH_LAST, 0, 1 },
                { "first-of-type", PS_NTH_TYPE, 0, 1 }, { "last-of-type", PS_NTH_LAST_TYPE, 0, 1 },
                { "checked", PS_STATE, CSS_ST_CHECKED, CSS_ST_CHECKED },
                { "disabled", PS_STATE, CSS_ST_DISABLED, CSS_ST_DISABLED },
                { "enabled", PS_STATE, CSS_ST_FORM | CSS_ST_DISABLED, CSS_ST_FORM },
                { "focus", PS_STATE, CSS_ST_FOCUS, CSS_ST_FOCUS },
                { "focus-visible", PS_STATE, CSS_ST_FOCUS, CSS_ST_FOCUS },
                { "empty", PS_STATE, CSS_ST_EMPTY, CSS_ST_EMPTY },
                { "root", PS_STATE, CSS_ST_ROOT, CSS_ST_ROOT },
                { "link", PS_STATE, CSS_ST_LINK, CSS_ST_LINK },
                { "any-link", PS_STATE, CSS_ST_LINK, CSS_ST_LINK },
                { "visited", PS_NEVER, 0, 0 }, { "hover", PS_NEVER, 0, 0 }, { "active", PS_NEVER, 0, 0 },
                { "focus-within", PS_NEVER, 0, 0 }, { "target", PS_NEVER, 0, 0 },
            };
            int found = 0;
            if (!as) {
                if (!strcmp(nm, "only-child") || !strcmp(nm, "only-of-type")) {
                    int t = nm[5] == 'c' ? 0 : 2;
                    if (!add_ps(c, (pseudo_t){ PS_NTH + t, 0, 1, NULL, 0 }) ||
                        !add_ps(c, (pseudo_t){ PS_NTH_LAST + t, 0, 1, NULL, 0 }))
                        return 0;
                    *need |= CSS_NEED_POS;
                    *spec += 10;
                    any = 1;
                    continue;
                }
                for (size_t i = 0; i < sizeof(simple) / sizeof(simple[0]); i++)
                    if (!strcmp(nm, simple[i].n)) {
                        ps = (pseudo_t){ simple[i].kind, simple[i].a, simple[i].b, NULL, 0 };
                        found = 1;
                        break;
                    }
                if (!found) return 0;
                *need |= ps.kind == PS_STATE ? CSS_NEED_STATE : ps.kind == PS_NEVER ? 0 : CSS_NEED_POS;
            } else if (!strcmp(nm, "nth-child") || !strcmp(nm, "nth-last-child") || !strcmp(nm, "nth-of-type") ||
                       !strcmp(nm, "nth-last-of-type")) {
                ps.kind = !strcmp(nm, "nth-child") ? PS_NTH : !strcmp(nm, "nth-last-child") ? PS_NTH_LAST
                          : !strcmp(nm, "nth-of-type") ? PS_NTH_TYPE : PS_NTH_LAST_TYPE;
                if (!parse_nth(as, ae, &ps.a, &ps.b)) return 0;
                *need |= CSS_NEED_POS;
            } else if ((!strcmp(nm, "not") || !strcmp(nm, "is") || !strcmp(nm, "where")) && depth < 2) {
                ps.kind = PS_NOT;
                pspec = 0;
                if (!parse_not(as, ae, &ps, &pspec, need, depth)) {
                    for (int k = 0; k < ps.nsub; k++) comp_free(&ps.sub[k]);
                    free(ps.sub);
                    return 0;
                }
                if (nm[0] == 'w') pspec = 0;
                if (nm[0] != 'n') ps.a = 1; /* :is / :where — biri mos kelsa */
            } else return 0;
            if (!add_ps(c, ps)) {
                for (int k = 0; k < ps.nsub; k++) comp_free(&ps.sub[k]);
                free(ps.sub);
                return 0;
            }
            *spec += pspec;
            any = 1;
            continue;
        }
        if (is_ident(ch)) {
            const char *s = p;
            while (p < e && is_ident(*p)) p++;
            if (c->tag || any) return 0;
            c->tag = dupn(s, (int)(p - s));
            for (char *t = c->tag; *t; t++) *t = (char)tolower((unsigned char)*t);
            *spec += 1;
            any = 1;
            continue;
        }
        return 0; /* \\ va boshqalar */
    }
    *pp = p;
    return any;
}

/* 1 — selektor qo'llanadi; 0 — qo'llanmaydi (::psevdo-element, noma'lum psevdo-klass ...). */
static int parse_selector(const char *p, const char *e, rule_t *r) {
    memset(r, 0, sizeof(*r));
    int child = 0, pending = 0;
    p = skip_ws(p, e);
    while (e > p && isspace((unsigned char)e[-1])) e--;
    /* oxiridagi psevdo-element */
    static const struct { const char *s; int pe; } pes[] = {
        { "::before", 1 }, { "::after", 2 }, { ":before", 1 }, { ":after", 2 } };
    for (size_t i = 0; i < sizeof(pes) / sizeof(pes[0]); i++) {
        int l = (int)strlen(pes[i].s);
        if (e - p >= l && !strncasecmp(e - l, pes[i].s, (size_t)l) && (e - l == p || e[-l - 1] != ':')) {
            r->pe = pes[i].pe;
            r->need |= CSS_NEED_PE;
            e -= l;
            if (e == p || isspace((unsigned char)e[-1]) || e[-1] == '>' || e[-1] == '+' || e[-1] == '~') return 0;
            break;
        }
    }
    while (p < e) {
        if (r->n >= MAX_COMP) return 0;
        comp_t *c = &r->c[r->n];
        c->child = child;
        if (child >= 2) r->need |= CSS_NEED_PREV | CSS_NEED_POS;
        if (!parse_compound(&p, e, c, &r->spec, &r->need, 0)) return 0;
        r->n++;
        pending = 0;
        p = skip_ws(p, e);
        child = 0;
        if (p < e && (*p == '>' || *p == '+' || *p == '~')) {
            child = *p == '>' ? 1 : *p == '+' ? 2 : 3;
            pending = 1;
            p = skip_ws(p + 1, e);
        }
    }
    return r->n > 0 && !pending;
}

static int has_class(const char *list, const char *c) {
    if (!list) return 0;
    size_t n = strlen(c);
    const char *p = list;
    while (*p) {
        while (*p && isspace((unsigned char)*p)) p++;
        const char *s = p;
        while (*p && !isspace((unsigned char)*p)) p++;
        if ((size_t)(p - s) == n && !strncmp(s, c, n)) return 1;
    }
    return 0;
}

/* attrs ro'yxatidan qiymat (uzunligi *len); NULL — yo'q */
static const char *attr_get(const char *attrs, const char *name, int *len) {
    if (!attrs) return NULL;
    size_t nl = strlen(name);
    const char *p = attrs;
    while (*p) {
        const char *us = strchr(p, '\x1f');
        if (!us) return NULL;
        const char *rs = strchr(us + 1, '\x1e');
        if (!rs) rs = us + 1 + strlen(us + 1);
        if ((size_t)(us - p) == nl && !strncasecmp(p, name, nl)) { *len = (int)(rs - us - 1); return us + 1; }
        p = *rs ? rs + 1 : rs;
    }
    return NULL;
}

static int ncmp(const char *a, const char *b, size_t n, int ic) { return ic ? strncasecmp(a, b, n) : strncmp(a, b, n); }

static int attr_match(const asel_t *a, const css_elem_t *el) {
    int vl = 0;
    const char *v;
    if (!strcmp(a->name, "id")) v = el->id, vl = v ? (int)strlen(v) : 0;
    else if (!strcmp(a->name, "class")) v = el->cls, vl = v ? (int)strlen(v) : 0;
    else v = attr_get(el->attrs, a->name, &vl);
    if (!v) return 0;
    if (!a->op) return 1;
    const char *w = a->val;
    size_t wl = strlen(w);
    int ic = a->icase;
    switch (a->op) {
    case '=': return (size_t)vl == wl && !ncmp(v, w, wl, ic);
    case '^': return wl && (size_t)vl >= wl && !ncmp(v, w, wl, ic);
    case '$': return wl && (size_t)vl >= wl && !ncmp(v + vl - wl, w, wl, ic);
    case '*':
        if (!wl) return 0;
        for (int i = 0; i + (int)wl <= vl; i++)
            if (!ncmp(v + i, w, wl, ic)) return 1;
        return 0;
    case '|': return ((size_t)vl == wl && !ncmp(v, w, wl, ic)) || ((size_t)vl > wl && !ncmp(v, w, wl, ic) && v[wl] == '-');
    case '~':
        if (!wl) return 0;
        for (int i = 0; i < vl;) {
            while (i < vl && isspace((unsigned char)v[i])) i++;
            int s = i;
            while (i < vl && !isspace((unsigned char)v[i])) i++;
            if ((size_t)(i - s) == wl && !ncmp(v + s, w, wl, ic)) return 1;
        }
        return 0;
    }
    return 0;
}

static int nth_ok(int a, int b, int i) {
    if (i <= 0) return 0;
    if (!a) return i == b;
    int d = i - b;
    return d % a == 0 && d / a >= 0;
}

static int comp_match(const comp_t *c, const css_elem_t *el) {
    if (c->tag && strcasecmp(c->tag, el->tag ? el->tag : "")) return 0;
    if (c->id && (!el->id || strcmp(c->id, el->id))) return 0;
    for (int i = 0; i < c->ncls; i++)
        if (!has_class(el->cls, c->cls[i])) return 0;
    for (int i = 0; i < c->nas; i++)
        if (!attr_match(&c->as[i], el)) return 0;
    for (int i = 0; i < c->nps; i++) {
        const pseudo_t *p = &c->ps[i];
        switch (p->kind) {
        case PS_NTH: if (!nth_ok(p->a, p->b, el->idx)) return 0; break;
        case PS_NTH_LAST: if (!el->idx || !nth_ok(p->a, p->b, el->cnt - el->idx + 1)) return 0; break;
        case PS_NTH_TYPE: if (!nth_ok(p->a, p->b, el->tidx)) return 0; break;
        case PS_NTH_LAST_TYPE: if (!el->tidx || !nth_ok(p->a, p->b, el->tcnt - el->tidx + 1)) return 0; break;
        case PS_STATE: if ((el->st & (unsigned)p->a) != (unsigned)p->b) return 0; break;
        case PS_NEVER: return 0;
        case PS_NOT: {
            int any = 0;
            for (int k = 0; k < p->nsub && !any; k++) any = comp_match(&p->sub[k], el);
            if (any != p->a) return 0;
            break;
        }
        }
    }
    return 1;
}

/* el — daraxtdagi ei o'rnidagi element (yoki uning qo'shnisi); ajdodlari — chain[0..ei-1] */
static int match_el(const rule_t *r, int ci, const css_elem_t *el, const css_elem_t *chain, int ei, int budget) {
    if (!comp_match(&r->c[ci], el)) return 0;
    if (ci == 0) return 1;
    switch (r->c[ci].child) {
    case 1: return ei > 0 && match_el(r, ci - 1, &chain[ei - 1], chain, ei - 1, budget);
    case 2: {
        css_elem_t p;
        return el->prev && el->prev(el, &p) && match_el(r, ci - 1, &p, chain, ei, budget);
    }
    case 3: {
        css_elem_t p, q = *el;
        for (int k = 0; k < budget && q.prev && q.prev(&q, &p); k++) {
            if (match_el(r, ci - 1, &p, chain, ei, budget)) return 1;
            q = p;
        }
        return 0;
    }
    }
    for (int j = ei - 1; j >= 0; j--)
        if (match_el(r, ci - 1, &chain[j], chain, j, budget)) return 1;
    return 0;
}

static int match_at(const rule_t *r, int ci, const css_elem_t *chain, int ei) {
    return match_el(r, ci, &chain[ei], chain, ei, 256);
}

/* ---------- Selektorlar (JavaScript: querySelector, matches) ---------- */
struct css_sel { rule_t *r; int n; };

void css_sel_free(css_sel_t *s) {
    if (!s) return;
    for (int i = 0; i < s->n; i++)
        for (int k = 0; k < MAX_COMP; k++) comp_free(&s->r[i].c[k]);
    free(s->r);
    free(s);
}

/* Vergulgacha (qavs va qo'shtirnoq ichidagisi hisobga olinmaydi) */
static const char *sel_end(const char *p, const char *e) {
    int par = 0;
    char q = 0;
    for (; p < e; p++) {
        if (q) { if (*p == q) q = 0; continue; }
        if (*p == '"' || *p == '\'') q = *p;
        else if (*p == '(' || *p == '[') par++;
        else if ((*p == ')' || *p == ']') && par) par--;
        else if (*p == ',' && !par) break;
    }
    return p;
}

int css_sel_need(const css_sel_t *s) {
    int n = 0;
    for (int i = 0; s && i < s->n; i++) n |= s->r[i].need;
    return n;
}

int css_need(const css_sheet_t *s) { return s ? s->need : 0; }

css_sel_t *css_sel_compile(const char *sel) {
    css_sel_t *s = calloc(1, sizeof(*s));
    if (!s) return NULL;
    const char *p = sel, *e = sel + strlen(sel);
    while (p < e) {
        const char *q = sel_end(p, e);
        rule_t *nr = realloc(s->r, sizeof(rule_t) * (size_t)(s->n + 1));
        if (!nr) { css_sel_free(s); return NULL; }
        s->r = nr;
        rule_t *r = &s->r[s->n];
        int ok = parse_selector(p, q, r) && !r->pe;
        s->n++;
        if (!ok) { css_sel_free(s); return NULL; }
        p = q < e ? q + 1 : q;
    }
    if (!s->n) { css_sel_free(s); return NULL; }
    return s;
}

int css_sel_match(const css_sel_t *s, const css_elem_t *chain, int n) {
    if (!s || n <= 0) return 0;
    for (int i = 0; i < s->n; i++)
        if (match_at(&s->r[i], s->r[i].n - 1, chain, n - 1)) return 1;
    return 0;
}

/* ---------- Jadval ---------- */
static int media_ok(const char *p, const char *e) {
    char buf[512];
    int n = (int)(e - p) < 511 ? (int)(e - p) : 511;
    for (int i = 0; i < n; i++) buf[i] = (char)tolower((unsigned char)p[i]);
    buf[n] = 0;
    if (strstr(buf, "print") && !strstr(buf, "screen")) return 0;
    if (strstr(buf, "not ") || strstr(buf, "landscape") || strstr(buf, "prefers-")) return 0;
    for (const char *s = buf; (s = strstr(s, "width")); s += 5) {
        int is_min = s >= buf + 4 && !strncmp(s - 4, "min-", 4);
        int is_max = s >= buf + 4 && !strncmp(s - 4, "max-", 4);
        if (!is_min && !is_max) continue;
        const char *v = strchr(s, ':');
        if (!v) return 0;
        char *end;
        float x = strtof(v + 1, &end);
        while (*end == ' ') end++;
        if (!strncmp(end, "em", 2) || !strncmp(end, "rem", 3)) x *= 16;
        if (is_min && VIEW_PX < x) return 0;
        if (is_max && VIEW_PX > x) return 0;
    }
    return 1;
}

int css_keyframes(const css_sheet_t *s, uint32_t name, const css_kf_t **out) {
    if (!s || !name) return 0;
    for (int i = s->nks - 1; i >= 0; i--)
        if (s->ksets[i].name == name) {
            *out = s->kfs + s->ksets[i].start;
            return s->ksets[i].n;
        }
    return 0;
}

#define MAX_KF 2048
/* @keyframes name { from {..} 50% {..} to {..} } */
static void parse_keyframes(css_sheet_t *s, const char *np, const char *ne, const char *p, const char *e) {
    while (np < ne && isspace((unsigned char)*np)) np++;
    while (ne > np && isspace((unsigned char)ne[-1])) ne--;
    if (ne - np >= 2 && (*np == '"' || *np == '\'') && ne[-1] == *np) { np++; ne--; }
    if (ne <= np || s->nkf >= MAX_KF) return;
    int start = s->nkf;
    while (p < e && s->nkf < MAX_KF) {
        p = skip_ws(p, e);
        if (p >= e) break;
        const char *q = p;
        while (q < e && *q != '{' && *q != '}') q++;
        if (q >= e || *q == '}') break;
        const char *be = block_end(q + 1, e);
        css_decl_t d;
        memset(&d, 0, sizeof(d));
        css_parse_decls(q + 1, (int)(be - q - 1), &d);
        css_kf_t k;
        memset(&k, 0, sizeof(k));
        if (d.set2 & CP2_TRANSFORM) { k.has |= 1; memcpy(k.tf, d.tf, sizeof(k.tf)); }
        if (d.set2 & CP2_OPACITY) { k.has |= 2; k.opacity = d.opacity; }
        if ((d.set2 & CP2_ANIM) && (d.anim_set & CA_EASE)) { k.has |= 4; k.ease = d.anim_ease; }
        /* selektorlar: from | to | N% (vergul bilan) */
        for (const char *a = p; a < q && s->nkf < MAX_KF;) {
            while (a < q && (isspace((unsigned char)*a) || *a == ',')) a++;
            if (a >= q) break;
            const char *b = a;
            while (b < q && *b != ',') b++;
            int l = (int)(b - a);
            while (l > 0 && isspace((unsigned char)a[l - 1])) l--;
            float off = -1;
            if (word_eq(a, l, "from")) off = 0;
            else if (word_eq(a, l, "to")) off = 1;
            else if (l > 1 && a[l - 1] == '%') {
                float x;
                if (tf_num(a, l, &x)) off = x;
            }
            if (off >= 0 && off <= 1 && (k.has & 3)) {
                if (s->nkf >= s->ckf) {
                    s->ckf = s->ckf ? s->ckf * 2 : 32;
                    s->kfs = realloc(s->kfs, sizeof(css_kf_t) * (size_t)s->ckf);
                    if (!s->kfs) abort();
                }
                k.off = off;
                /* off bo'yicha joylash (barqaror) */
                int j = s->nkf++;
                while (j > start && s->kfs[j - 1].off > off) { s->kfs[j] = s->kfs[j - 1]; j--; }
                s->kfs[j] = k;
            }
            a = b;
        }
        p = be < e ? be + 1 : e;
    }
    if (s->nkf == start) return;
    if (s->nks >= s->cks) {
        s->cks = s->cks ? s->cks * 2 : 8;
        s->ksets = realloc(s->ksets, sizeof(struct kset) * (size_t)s->cks);
        if (!s->ksets) abort();
    }
    s->ksets[s->nks++] = (struct kset){ css_hash(np, (int)(ne - np)), start, s->nkf - start };
}

static void parse_block(css_sheet_t *s, const char *p, const char *e, int depth) {
    while (p < e && s->nrules < MAX_RULES) {
        p = skip_ws(p, e);
        if (p >= e) break;
        if (*p == '}' || *p == ';') { p++; continue; }
        if (*p == '@') {
            const char *k = p + 1;
            while (k < e && is_ident(*k)) k++;
            int kl = (int)(k - p - 1);
            const char *q = k;
            while (q < e && *q != '{' && *q != ';') q++;
            if (q >= e) break;
            if (*q == ';') { p = q + 1; continue; } /* @import, @charset ... */
            const char *be = block_end(q + 1, e);
            if (kl == 5 && !strncasecmp(p + 1, "media", 5) && depth < 4 && media_ok(k, q))
                parse_block(s, q + 1, be, depth + 1);
            else if ((kl == 9 && !strncasecmp(p + 1, "keyframes", 9)) || (kl == 17 && !strncasecmp(p + 1, "-webkit-keyframes", 17)))
                parse_keyframes(s, k, q, q + 1, be);
            else if (kl == 9 && !strncasecmp(p + 1, "font-face", 9))
                parse_font_face(s, q + 1, be);
            p = be < e ? be + 1 : e;
            continue;
        }
        const char *q = p;
        while (q < e && *q != '{') q++;
        if (q >= e) break;
        const char *be = block_end(q + 1, e);
        /* e'lonlar */
        css_decl_t d;
        memset(&d, 0, sizeof(d));
        css_parse_decls(q + 1, (int)(be - q - 1), &d);
        if (d.set || d.set2) {
            int di = -1;
            /* vergul bilan ajratilgan selektorlar */
            const char *a = p;
            while (a < q) {
                const char *b = sel_end(a, q);
                rule_t r;
                if (parse_selector(a, b, &r)) {
                    s->need |= r.need;
                    if (di < 0) {
                        if (s->ndecls >= s->cdecls) {
                            s->cdecls = s->cdecls ? s->cdecls * 2 : 256;
                            s->decls = realloc(s->decls, sizeof(css_decl_t) * (size_t)s->cdecls);
                            if (!s->decls) abort();
                        }
                        s->decls[s->ndecls] = d;
                        di = s->ndecls++;
                    }
                    if (s->nrules >= s->crules) {
                        s->crules = s->crules ? s->crules * 2 : 256;
                        s->rules = realloc(s->rules, sizeof(rule_t) * (size_t)s->crules);
                        if (!s->rules) abort();
                    }
                    r.decl = di;
                    r.order = s->order++;
                    s->rules[s->nrules++] = r;
                } else {
                    for (int k = 0; k < MAX_COMP; k++) comp_free(&r.c[k]);
                }
                if (s->nrules >= MAX_RULES) break;
                a = b + 1;
            }
        }
        p = be < e ? be + 1 : e;
    }
}

void css_parse(css_sheet_t *s, const char *text, int len) {
    if (!s || !text || len <= 0) return;
    parse_block(s, text, text + len, 0);
}

/* ---------- Indeks ---------- */
static unsigned hkey(char kind, const char *k, int n) {
    unsigned h = 2166136261u ^ (unsigned char)kind;
    for (int i = 0; i < n && k[i]; i++) h = (h ^ (unsigned char)tolower((unsigned char)k[i])) * 16777619u;
    return h % NBUCKET;
}

static unsigned rule_bucket(const rule_t *r) {
    const comp_t *c = &r->c[r->n - 1];
    if (c->id) return hkey('#', c->id, 1 << 20);
    if (c->ncls) return hkey('.', c->cls[0], 1 << 20);
    if (c->tag) return hkey('t', c->tag, 1 << 20);
    return hkey('*', "", 0);
}

static void build_index(css_sheet_t *s) {
    if (s->indexed == s->nrules && s->bhead) return;
    free(s->bnext);
    if (!s->bhead) s->bhead = malloc(sizeof(int) * NBUCKET);
    s->bnext = malloc(sizeof(int) * (size_t)(s->nrules + 1));
    if (!s->bhead || !s->bnext) abort();
    for (int i = 0; i < NBUCKET; i++) s->bhead[i] = -1;
    for (int i = s->nrules - 1; i >= 0; i--) { /* zanjir manba tartibida */
        unsigned b = rule_bucket(&s->rules[i]);
        s->bnext[i] = s->bhead[b];
        s->bhead[b] = i;
    }
    s->indexed = s->nrules;
}

/* ---------- Kaskad ---------- */
static void apply(css_decl_t *o, const css_decl_t *d, int only_important) {
    uint32_t m = only_important ? (d->set & d->important) : d->set;
    uint32_t m2 = only_important ? (d->set2 & d->important2) : d->set2;
    if (m2) {
        if (m2 & CP2_POS) o->pos = d->pos;
        for (int i = 0; i < 4; i++)
            if (m2 & ((uint32_t)CP2_TOP << i)) { o->off_unit[i] = d->off_unit[i]; o->off[i] = d->off[i]; }
        if (m2 & CP2_Z) o->z = d->z;
        if (m2 & CP2_HEIGHT) o->height = d->height;
        if (m2 & CP2_MINH) o->minh = d->minh;
        if (m2 & CP2_OVERFLOW) o->overflow = d->overflow;
        if (m2 & CP2_MAXH) o->maxh = d->maxh;
        if (m2 & CP2_TRANSFORM) memcpy(o->tf, d->tf, sizeof(o->tf));
        if (m2 & CP2_TORIGIN) memcpy(o->tor, d->tor, sizeof(o->tor));
        if (m2 & CP2_BOXSIZING) o->bsz = d->bsz;
        if (m2 & CP2_GRIDCOLS) {
            o->ntrack = d->ntrack; o->autofill = d->autofill;
            memcpy(o->trk_unit, d->trk_unit, sizeof(o->trk_unit));
            memcpy(o->trk_v, d->trk_v, sizeof(o->trk_v));
            memcpy(o->trk_min, d->trk_min, sizeof(o->trk_min));
        }
        if (m2 & CP2_GRIDCOL) { o->gc_start = d->gc_start; o->gc_end = d->gc_end; o->gc_span = d->gc_span; }
        if (m2 & CP2_GRIDROW) { o->gr_start = d->gr_start; o->gr_end = d->gr_end; o->gr_span = d->gr_span; }
        if (m2 & CP2_GRIDAREA) o->garea = d->garea;
        if (m2 & CP2_GRIDROWS) {
            o->nrtrack = d->nrtrack;
            memcpy(o->rtrk_unit, d->rtrk_unit, sizeof(o->rtrk_unit));
            memcpy(o->rtrk_v, d->rtrk_v, sizeof(o->rtrk_v));
            memcpy(o->rtrk_min, d->rtrk_min, sizeof(o->rtrk_min));
        }
        if (m2 & CP2_AUTOROWS) { o->rauto_unit = d->rauto_unit; o->rauto_v = d->rauto_v; o->rauto_min = d->rauto_min; }
        if (m2 & CP2_OPACITY) o->opacity = d->opacity;
        if (m2 & CP2_ANIM) {
            uint8_t a = d->anim_set;
            if (a & CA_NAME) o->anim_name = d->anim_name;
            if (a & CA_DUR) o->anim_dur = d->anim_dur;
            if (a & CA_DELAY) o->anim_delay = d->anim_delay;
            if (a & CA_ITER) o->anim_iter = d->anim_iter;
            if (a & CA_DIR) o->anim_dir = d->anim_dir;
            if (a & CA_FILL) o->anim_fill = d->anim_fill;
            if (a & CA_EASE) o->anim_ease = d->anim_ease;
            if (a & CA_PLAY) o->anim_paused = d->anim_paused;
            o->anim_set |= a;
        }
        if (m2 & CP2_TRANS) {
            uint8_t a = d->tr_set;
            if (a & CT_PROP) { o->tr_n = d->tr_n; memcpy(o->tr_prop, d->tr_prop, sizeof(o->tr_prop)); }
            if (a & CT_DUR) { o->tr_nd = d->tr_nd; memcpy(o->tr_dur, d->tr_dur, sizeof(o->tr_dur)); }
            if (a & CT_DELAY) { o->tr_ndl = d->tr_ndl; memcpy(o->tr_delay, d->tr_delay, sizeof(o->tr_delay)); }
            if (a & CT_EASE) { o->tr_ne = d->tr_ne; memcpy(o->tr_ease, d->tr_ease, sizeof(o->tr_ease)); }
            o->tr_set |= a;
        }
        if (m2 & CP2_CONTENT) { memcpy(o->content, d->content, sizeof(o->content)); o->content_none = d->content_none; }
        if (m2 & CP2_GRAD) o->grad = d->grad;
        if (m2 & CP2_SHADOW) o->shadow = d->shadow;
        if (m2 & CP2_FFAM) memcpy(o->ffam, d->ffam, sizeof(o->ffam));
        if (m2 & CP2_TSHADOW) o->tshadow = d->tshadow;
        if (m2 & CP2_FILTER) o->filter = d->filter;
        if (m2 & CP2_AREAS) { o->narea = d->narea; o->arows = d->arows; o->acols = d->acols; memcpy(o->area, d->area, sizeof(o->area)); }
        o->set2 |= m2;
    }
    if (!m) return;
    if (m & CP_COLOR) o->color = d->color;
    if (m & CP_BG) o->bg = d->bg;
    if (m & CP_FSIZE) { o->fsize = d->fsize; o->fsize_unit = d->fsize_unit; }
    if (m & CP_WEIGHT) o->bold = d->bold;
    if (m & CP_ITALIC) o->italic = d->italic;
    if (m & CP_ALIGN) o->align = d->align;
    if (m & CP_DISPLAY) o->display = d->display;
    if (m & CP_DECO) o->underline = d->underline;
    if (m & CP_MT) o->mt = d->mt;
    if (m & CP_MB) o->mb = d->mb;
    if (m & CP_ML) o->ml = d->ml;
    if (m & CP_VIS) o->hidden = d->hidden;
    for (int i = 0; i < 4; i++) {
        if (m & ((uint32_t)CP_PT << i)) o->pad[i] = d->pad[i];
        if (m & ((uint32_t)CP_BT << i)) o->bw[i] = d->bw[i];
    }
    if (m & CP_BCOLOR) o->bcolor = d->bcolor;
    if (m & CP_RADIUS) o->radius = d->radius;
    if (m & CP_MAXW) o->maxw = d->maxw;
    if (m & CP_MAUTO) o->mauto = d->mauto;
    if (m & CP_FDIR) o->fdir = d->fdir;
    if (m & CP_FWRAP) o->fwrap = d->fwrap;
    if (m & CP_JUSTIFY) o->justify = d->justify;
    if (m & CP_ALIGNI) o->aligni = d->aligni;
    if (m & CP_GAP) { o->gap_r = d->gap_r; o->gap_c = d->gap_c; }
    if (m & CP_GROW) o->grow = d->grow;
    if (m & CP_BASIS) { o->basis_unit = d->basis_unit; o->basis = d->basis; }
    if (m & CP_WIDTH) { o->width_unit = d->width_unit; o->width = d->width; }
    o->set |= m;
}

void css_decl_merge(css_decl_t *o, const css_decl_t *d) { apply(o, d, 0); }

typedef struct { int spec, order, decl; } hit_t;

static int hit_cmp(const void *a, const void *b) {
    const hit_t *x = a, *y = b;
    if (x->spec != y->spec) return x->spec - y->spec;
    return x->order - y->order;
}

static int want_pe;

void css_compute_pe(const css_sheet_t *s, const css_elem_t *chain, int n, int pe, css_decl_t *out) {
    want_pe = pe;
    css_compute(s, chain, n, NULL, out);
    want_pe = 0;
}

void css_compute(const css_sheet_t *s, const css_elem_t *chain, int n, const css_decl_t *inl, css_decl_t *out) {
    memset(out, 0, sizeof(*out));
    int pe = want_pe;
    want_pe = 0;
    if (pe) inl = NULL;
    hit_t hits[256];
    int nh = 0;
    if (s && n > 0 && s->nrules > 0) {
        build_index((css_sheet_t *)s);
        const css_elem_t *el = &chain[n - 1];
        unsigned keys[2 + MAX_CLS * 2];
        int nk = 0;
        keys[nk++] = hkey('*', "", 0);
        if (el->tag && *el->tag) keys[nk++] = hkey('t', el->tag, 1 << 20);
        if (el->id) keys[nk++] = hkey('#', el->id, 1 << 20);
        for (const char *p = el->cls; p && *p && nk < (int)(sizeof(keys) / sizeof(keys[0]));) {
            while (*p && isspace((unsigned char)*p)) p++;
            const char *st = p;
            while (*p && !isspace((unsigned char)*p)) p++;
            if (p > st) keys[nk++] = hkey('.', st, (int)(p - st));
        }
        for (int k = 0; k < nk; k++) {
            int dup = 0; /* bir xil chelak ikki marta o'qilmasin */
            for (int j = 0; j < k; j++) dup |= keys[j] == keys[k];
            if (dup) continue;
            for (int i = s->bhead[keys[k]]; i >= 0 && nh < 256; i = s->bnext[i]) {
                const rule_t *r = &s->rules[i];
                if (r->pe != pe || ((s->need & CSS_NEED_PE) == 0 && pe)) continue;
                if (match_at(r, r->n - 1, chain, n - 1)) hits[nh++] = (hit_t){ r->spec, r->order, r->decl };
            }
        }
        if (nh > 1) qsort(hits, (size_t)nh, sizeof(hits[0]), hit_cmp);
    }
    for (int i = 0; i < nh; i++) apply(out, &s->decls[hits[i].decl], 0);
    if (inl) apply(out, inl, 0);
    for (int i = 0; i < nh; i++) apply(out, &s->decls[hits[i].decl], 1);
    if (inl) apply(out, inl, 1);
}
