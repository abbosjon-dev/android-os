/* Nur OS — oddiy HTML dvijogi: tahlil (parse) va joylashuv (layout). */
#include "html.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "dom.h"
#include "html_int.h"
#include "canvas.h"
#include "net.h"
#include "ui.h"

const char *const tag_names[T_COUNT] = {
    "", "a", "b", "strong", "i", "em", "u", "p", "div", "br", "hr", "h1", "h2", "h3", "h4", "h5", "h6",
    "ul", "ol", "li", "dl", "dt", "dd", "pre", "code", "kbd", "samp", "tt", "blockquote", "table", "tr", "td",
    "th", "caption", "img", "input", "textarea", "button", "form", "small", "sup", "sub", "center", "section",
    "article", "header", "footer", "nav", "main", "aside", "figure", "figcaption", "address", "details",
    "summary", "fieldset", "legend", "body", "html", "tbody", "thead", "tfoot", "mark", "label", "span",
    "select", "canvas", "audio",
};

static int is_block(int t) {
    switch (t) {
    case T_P: case T_DIV: case T_H1: case T_H2: case T_H3: case T_H4: case T_H5: case T_H6: case T_UL: case T_OL:
    case T_LI: case T_DL: case T_DT: case T_DD: case T_PRE: case T_BLOCKQUOTE: case T_TABLE: case T_TR:
    case T_CAPTION: case T_FORM: case T_CENTER: case T_SECTION: case T_ARTICLE: case T_HEADER: case T_FOOTER:
    case T_NAV: case T_MAIN: case T_ASIDE: case T_FIGURE: case T_FIGCAPTION: case T_ADDRESS: case T_DETAILS:
    case T_SUMMARY: case T_FIELDSET: case T_LEGEND: case T_BODY: case T_HTML: case T_TEXTAREA:
        return 1;
    }
    return 0;
}

static int lookup_tag(const char *name, int n) {
    for (int i = 1; i < T_COUNT; i++)
        if ((int)strlen(tag_names[i]) == n && !strncasecmp(tag_names[i], name, (size_t)n)) return i;
    return T_OTHER;
}

/* ---------- Dinamik massivlar ---------- */
int html_is_block(int t) { return is_block(t); }
int html_lookup_tag(const char *name, int n) { return lookup_tag(name, n); }

static int pool_add(hdoc_t *d, const char *s, int n) {
    while (d->plen + n + 1 > d->pcap) {
        d->pcap = d->pcap ? d->pcap * 2 : 65536;
        d->pool = realloc(d->pool, (size_t)d->pcap);
        if (!d->pool) abort();
    }
    int off = d->plen;
    memcpy(d->pool + off, s, (size_t)n);
    d->pool[off + n] = 0;
    d->plen += n + 1;
    return off;
}

static void op(hdoc_t *d, int kind, int tag, int a, int b, int c) {
    if (d->nops >= MAX_OPS) return;
    GROW(d->ops, d->nops, d->cops);
    d->ops[d->nops++] = (hop_t){ kind, tag, a, b, c, -1, -1, -1, -1, -1 };
}

int html_pool_add(hdoc_t *d, const char *s, int n) { return pool_add(d, s, n); }
void html_op(hdoc_t *d, int kind, int tag, int a, int b, int c) { op(d, kind, tag, a, b, c); }

int html_add_inline(hdoc_t *d, const css_decl_t *dc) {
    GROW(d->inl, d->ninl, d->cinl);
    d->inl[d->ninl] = *dc;
    return d->ninl++;
}

int html_js_enabled = 1;

/* ---------- Belgilar (entity) ---------- */
static int put_utf8(char *o, unsigned cp) {
    if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) cp = 0xFFFD;
    if (cp < 0x80) { o[0] = (char)cp; return 1; }
    if (cp < 0x800) { o[0] = (char)(0xC0 | (cp >> 6)); o[1] = (char)(0x80 | (cp & 63)); return 2; }
    if (cp < 0x10000) {
        o[0] = (char)(0xE0 | (cp >> 12)); o[1] = (char)(0x80 | ((cp >> 6) & 63)); o[2] = (char)(0x80 | (cp & 63));
        return 3;
    }
    o[0] = (char)(0xF0 | (cp >> 18)); o[1] = (char)(0x80 | ((cp >> 12) & 63));
    o[2] = (char)(0x80 | ((cp >> 6) & 63)); o[3] = (char)(0x80 | (cp & 63));
    return 4;
}

static const struct { const char *n; unsigned cp; } entities[] = {
    { "amp", '&' }, { "lt", '<' }, { "gt", '>' }, { "quot", '"' }, { "apos", '\'' }, { "nbsp", 0xA0 },
    { "mdash", 0x2014 }, { "ndash", 0x2013 }, { "hellip", 0x2026 }, { "laquo", 0xAB }, { "raquo", 0xBB },
    { "copy", 0xA9 }, { "reg", 0xAE }, { "trade", 0x2122 }, { "rsquo", 0x2019 }, { "lsquo", 0x2018 },
    { "ldquo", 0x201C }, { "rdquo", 0x201D }, { "bdquo", 0x201E }, { "bull", 0x2022 }, { "middot", 0xB7 },
    { "times", 0xD7 }, { "divide", 0xF7 }, { "euro", 0x20AC }, { "deg", 0xB0 }, { "shy", 0xAD },
    { "zwnj", 0x200C }, { "zwj", 0x200D }, { "thinsp", 0x2009 }, { "ensp", 0x2002 }, { "emsp", 0x2003 },
    { "larr", 0x2190 }, { "rarr", 0x2192 }, { "uarr", 0x2191 }, { "darr", 0x2193 }, { "plusmn", 0xB1 },
    { "minus", 0x2212 }, { "sect", 0xA7 }, { "para", 0xB6 }, { "pound", 0xA3 }, { "yen", 0xA5 },
    { "cent", 0xA2 }, { "frac12", 0xBD }, { "frac14", 0xBC }, { "frac34", 0xBE }, { "prime", 0x2032 },
    { "le", 0x2264 }, { "ge", 0x2265 }, { "ne", 0x2260 }, { "infin", 0x221E }, { "check", 0x2713 },
    { "iexcl", 0xA1 }, { "iquest", 0xBF }, { "sup2", 0xB2 }, { "sup3", 0xB3 }, { "acute", 0xB4 },
    { "eacute", 0xE9 }, { "egrave", 0xE8 }, { "aacute", 0xE1 }, { "uuml", 0xFC }, { "ouml", 0xF6 },
    { "auml", 0xE4 }, { "szlig", 0xDF }, { "ccedil", 0xE7 }, { "ntilde", 0xF1 },
};

/* s[0..n) ni dekodlaydi (o'sha joyga yozadi, natija uzunligi qaytadi). */
static int decode_entities(char *s, int n) {
    int o = 0;
    for (int i = 0; i < n;) {
        if (s[i] != '&') { s[o++] = s[i++]; continue; }
        int j = i + 1;
        while (j < n && j - i < 12 && (isalnum((unsigned char)s[j]) || s[j] == '#')) j++;
        unsigned cp = 0;
        int ok = 0;
        if (j > i + 1) {
            if (s[i + 1] == '#') {
                if (s[i + 2] == 'x' || s[i + 2] == 'X') cp = (unsigned)strtoul(s + i + 3, NULL, 16);
                else cp = (unsigned)strtoul(s + i + 2, NULL, 10);
                ok = j > i + 2;
            } else {
                for (size_t k = 0; k < sizeof(entities) / sizeof(entities[0]); k++)
                    if ((int)strlen(entities[k].n) == j - i - 1 && !strncmp(entities[k].n, s + i + 1, (size_t)(j - i - 1))) {
                        cp = entities[k].cp;
                        ok = 1;
                        break;
                    }
            }
        }
        if (!ok) { s[o++] = s[i++]; continue; }
        if (j < n && s[j] == ';') j++;
        if (cp == 0xAD || cp == 0x200C || cp == 0x200D) { i = j; continue; } /* ko'rinmas */
        char u[4];
        int ul = put_utf8(u, cp);
        if (o + ul > j) { s[o++] = s[i++]; continue; } /* joy yetmaydi (bo'lmaydi) */
        memcpy(s + o, u, (size_t)ul);
        o += ul;
        i = j;
    }
    return o;
}

/* ---------- Kodirovka ---------- */
static int valid_utf8(const unsigned char *s, int n) {
    int bad = 0;
    for (int i = 0; i < n;) {
        unsigned char c = s[i];
        int k = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 0;
        if (!k) { bad++; i++; continue; }
        int ok = i + k <= n;
        for (int j = 1; ok && j < k; j++)
            if ((s[i + j] & 0xC0) != 0x80) ok = 0;
        if (!ok) { bad++; i++; continue; }
        i += k;
    }
    return bad * 200 < n + 1; /* juda kam xato — UTF-8 deb hisoblaymiz */
}

static const unsigned short cp1251_hi[64] = { /* 0x80..0xBF */
    0x0402, 0x0403, 0x201A, 0x0453, 0x201E, 0x2026, 0x2020, 0x2021, 0x20AC, 0x2030, 0x0409, 0x2039, 0x040A, 0x040C,
    0x040B, 0x040F, 0x0452, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0xFFFD, 0x2122, 0x0459, 0x203A,
    0x045A, 0x045C, 0x045B, 0x045F, 0x00A0, 0x040E, 0x045E, 0x0408, 0x00A4, 0x0490, 0x00A6, 0x00A7, 0x0401, 0x00A9,
    0x0404, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x0407, 0x00B0, 0x00B1, 0x0406, 0x0456, 0x0491, 0x00B5, 0x00B6, 0x00B7,
    0x0451, 0x2116, 0x0454, 0x00BB, 0x0458, 0x0405, 0x0455, 0x0457,
};

static char *to_utf8(const char *in, int n, int cp1251, int *out_len) {
    char *o = malloc((size_t)n * 3 + 1);
    int k = 0;
    for (int i = 0; i < n; i++) {
        unsigned char c = (unsigned char)in[i];
        unsigned cp = c;
        if (c >= 0x80 && cp1251) cp = c >= 0xC0 ? 0x410 + (c - 0xC0) : cp1251_hi[c - 0x80];
        k += put_utf8(o + k, cp);
    }
    o[k] = 0;
    *out_len = k;
    return o;
}

/* ---------- Atributlar ---------- */
typedef struct { const char *name, *val; int nl, vl; } attr_t;

static int parse_attrs(const char *p, const char *end, attr_t *a, int max) {
    int n = 0;
    while (p < end && n < max) {
        while (p < end && (isspace((unsigned char)*p) || *p == '/')) p++;
        if (p >= end) break;
        const char *ns = p;
        while (p < end && !isspace((unsigned char)*p) && *p != '=' && *p != '/' && *p != '>') p++;
        a[n].name = ns;
        a[n].nl = (int)(p - ns);
        a[n].val = "";
        a[n].vl = 0;
        while (p < end && isspace((unsigned char)*p)) p++;
        if (p < end && *p == '=') {
            p++;
            while (p < end && isspace((unsigned char)*p)) p++;
            if (p < end && (*p == '"' || *p == '\'')) {
                char q = *p++;
                const char *vs = p;
                while (p < end && *p != q) p++;
                a[n].val = vs;
                a[n].vl = (int)(p - vs);
                if (p < end) p++;
            } else {
                const char *vs = p;
                while (p < end && !isspace((unsigned char)*p) && *p != '>') p++;
                a[n].val = vs;
                a[n].vl = (int)(p - vs);
            }
        }
        if (a[n].nl > 0) n++;
        else p++;
    }
    return n;
}

static const attr_t *attr_find(const attr_t *a, int n, const char *name) {
    for (int i = 0; i < n; i++)
        if ((int)strlen(name) == a[i].nl && !strncasecmp(a[i].name, name, (size_t)a[i].nl)) return &a[i];
    return NULL;
}

/* Atribut qiymati (belgilar dekodlangan) — malloc. */
static char *attr_dup(const attr_t *a) {
    if (!a) return NULL;
    char *s = malloc((size_t)a->vl + 1);
    memcpy(s, a->val, (size_t)a->vl);
    int n = decode_entities(s, a->vl);
    s[n] = 0;
    return s;
}

static int attr_int(const attr_t *a) { return a ? atoi(a->val) : 0; }

static int style_hidden(const attr_t *st) {
    if (!st) return 0;
    char buf[256];
    int k = 0;
    for (int i = 0; i < st->vl && k < (int)sizeof(buf) - 1; i++)
        if (!isspace((unsigned char)st->val[i])) buf[k++] = (char)tolower((unsigned char)st->val[i]);
    buf[k] = 0;
    return strstr(buf, "display:none") || strstr(buf, "visibility:hidden");
}

/* ---------- Tahlil ---------- */
static void add_link(hdoc_t *d, const char *href, int hl) {
    char ref[2048], abs_[2048];
    snprintf(ref, sizeof(ref), "%.*s", hl, href);
    int n = decode_entities(ref, (int)strlen(ref));
    ref[n] = 0;
    url_resolve(d->base, ref, abs_, sizeof(abs_));
    GROW(d->links, d->nlinks, d->clinks);
    d->links[d->nlinks++] = strdup(abs_);
}

static const char *find_ci(const char *p, const char *end, const char *needle) {
    size_t n = strlen(needle);
    for (; p + n <= end; p++)
        if (!strncasecmp(p, needle, n)) return p;
    return NULL;
}

static void emit_text(hdoc_t *d, const char *s, int n) {
    if (n <= 0) return;
    char *tmp = malloc((size_t)n + 1);
    memcpy(tmp, s, (size_t)n);
    int m = decode_entities(tmp, n);
    op(d, OP_TEXT, 0, pool_add(d, tmp, m), m, 0);
    free(tmp);
}

static int blank_text(const char *t, int n) {
    for (int i = 0; i < n; i++)
        if (!isspace((unsigned char)t[i])) return 0;
    return 1;
}

static int cur_form = -1;

char *html_range_fmt(hfield_t *f, double v) {
    if (v < f->rmin) v = f->rmin;
    if (v > f->rmax) v = f->rmax;
    if (f->rstep > 0) {
        double k = floor((v - f->rmin) / f->rstep + 0.5);
        v = f->rmin + k * f->rstep;
        if (v > f->rmax) v -= f->rstep;
    }
    char b[48];
    snprintf(b, sizeof(b), "%.10g", v);
    return strdup(b);
}

void html_select_set(hfield_t *f, int i) {
    if (i < -1 || i >= f->nopt) return;
    f->sel = i;
    free(f->value);
    f->value = strdup(i >= 0 ? f->opt_value[i] : "");
}

/* <option> lar: matn (bo'shliqlar siqiladi), value (bo'lmasa — matn), selected; disabled — o'tkaziladi. */
static void parse_options(hdoc_t *d, hfield_t *f, const char *p, const char *end) {
    (void)d;
    int want = -1;
    while (p < end && f->nopt < 500) {
        const char *o = find_ci(p, end, "<option");
        if (!o) break;
        const char *ge = memchr(o, '>', (size_t)(end - o));
        if (!ge) break;
        attr_t at[12];
        int na = parse_attrs(o + 7, ge, at, 12);
        const char *ts = ge + 1;
        const char *te = find_ci(ts, end, "<");
        if (!te) te = end;
        p = te;
        if (attr_find(at, na, "disabled")) continue;
        int n = (int)(te - ts);
        char *lab = malloc((size_t)n + 1);
        memcpy(lab, ts, (size_t)n);
        n = decode_entities(lab, n);
        lab[n] = 0;
        /* bo'shliqlarni siqish */
        int w = 0, sp = 1;
        for (int i = 0; i < n; i++) {
            if (isspace((unsigned char)lab[i])) { if (!sp) lab[w++] = ' '; sp = 1; }
            else { lab[w++] = lab[i]; sp = 0; }
        }
        while (w > 0 && lab[w - 1] == ' ') w--;
        lab[w] = 0;
        const attr_t *v = attr_find(at, na, "value");
        char *val = v ? attr_dup(v) : strdup(lab);
        f->opt_label = realloc(f->opt_label, sizeof(char *) * (size_t)(f->nopt + 1));
        f->opt_value = realloc(f->opt_value, sizeof(char *) * (size_t)(f->nopt + 1));
        f->opt_label[f->nopt] = lab;
        f->opt_value[f->nopt] = val ? val : strdup("");
        if (attr_find(at, na, "selected")) want = f->nopt;
        f->nopt++;
    }
    html_select_set(f, want >= 0 ? want : f->nopt ? 0 : -1);
}

static const char *inline_svg; /* handle_tag(T_IMG) uchun: <svg> manbasi */
static int inline_svg_len;
static const attr_t *audio_source; /* handle_tag(T_AUDIO): ichki <source src> */

int html_audio_flag(const char *name) {
    return !strcasecmp(name, "controls") ? HA_CONTROLS : !strcasecmp(name, "autoplay") ? HA_AUTOPLAY :
           !strcasecmp(name, "loop") ? HA_LOOP : !strcasecmp(name, "muted") ? HA_MUTED : 0;
}

void html_audio_size(himg_t *im) {
    if (im->audio & HA_CONTROLS) { im->attr_w = HA_CTRL_W; im->attr_h = HA_CTRL_H; }
    else im->attr_w = im->attr_h = 0;
}

static void handle_tag(hdoc_t *d, int tag, int closing, const attr_t *at, int na) {
    if (closing) {
        if (tag == T_FORM) cur_form = -1;
        op(d, OP_CLOSE, tag, 0, 0, 0);
        return;
    }
    int flags = 0, a = -1, c = 0;
    if (attr_find(at, na, "hidden") || style_hidden(attr_find(at, na, "style"))) flags |= F_HIDDEN;
    const attr_t *al = attr_find(at, na, "align");
    if (tag == T_CENTER || (al && al->vl == 6 && !strncasecmp(al->val, "center", 6))) flags |= F_CENTER;
    switch (tag) {
    case T_A: {
        const attr_t *h = attr_find(at, na, "href");
        if (h && h->vl) { add_link(d, h->val, h->vl); a = d->nlinks - 1; }
        break;
    }
    case T_IMG: {
        const attr_t *src = attr_find(at, na, "src");
        const attr_t *ds = attr_find(at, na, "data-src");
        if (ds && ds->vl) src = ds;
        char *u = NULL;
        if (inline_svg) { /* <svg>…</svg> — manba to'g'ridan-to'g'ri */
            static const char pre[] = "data:image/svg+xml;raw,";
            u = malloc(sizeof(pre) + (size_t)inline_svg_len);
            if (!u) return;
            memcpy(u, pre, sizeof(pre) - 1);
            memcpy(u + sizeof(pre) - 1, inline_svg, (size_t)inline_svg_len);
            u[sizeof(pre) - 1 + inline_svg_len] = 0;
        } else {
            if (!src || !src->vl) return;
            if (src->vl > 5 && !strncasecmp(src->val, "data:", 5)) { /* data: manzil — o'zgarishsiz */
                u = malloc((size_t)src->vl + 1);
                if (!u) return;
                memcpy(u, src->val, (size_t)src->vl);
                int n = decode_entities(u, src->vl);
                u[n] = 0;
            } else {
                add_link(d, src->val, src->vl); /* vaqtincha: url */
                u = d->links[--d->nlinks];
            }
        }
        GROW(d->imgs, d->nimgs, d->cimgs);
        himg_t *im = &d->imgs[d->nimgs];
        memset(im, 0, sizeof(*im));
        im->url = u;
        im->svg_inline = inline_svg != NULL;
        im->attr_w = attr_int(attr_find(at, na, "width"));
        im->attr_h = attr_int(attr_find(at, na, "height"));
        if (inline_svg) { /* foizli o'lchamlar e'tiborga olinmaydi */
            const attr_t *aw = attr_find(at, na, "width"), *ah = attr_find(at, na, "height");
            if (aw && memchr(aw->val, '%', (size_t)aw->vl)) im->attr_w = 0;
            if (ah && memchr(ah->val, '%', (size_t)ah->vl)) im->attr_h = 0;
        }
        a = d->nimgs++;
        const attr_t *alt = attr_find(at, na, "alt");
        c = alt && alt->vl ? pool_add(d, alt->val, alt->vl) : -1;
        break;
    }
    case T_CANVAS: {
        GROW(d->imgs, d->nimgs, d->cimgs);
        himg_t *im = &d->imgs[d->nimgs];
        memset(im, 0, sizeof(*im));
        im->url = strdup("");
        im->canvas = 1;
        const attr_t *aw = attr_find(at, na, "width"), *ah = attr_find(at, na, "height");
        im->attr_w = aw ? attr_int(aw) : 300;
        im->attr_h = ah ? attr_int(ah) : 150;
        if (im->attr_w <= 0) im->attr_w = aw ? 0 : 300;
        if (im->attr_h <= 0) im->attr_h = ah ? 0 : 150;
        a = d->nimgs++;
        break;
    }
    case T_AUDIO: {
        const attr_t *src = attr_find(at, na, "src");
        if ((!src || !src->vl) && audio_source) src = audio_source;
        char *u = NULL;
        if (src && src->vl > 5 && !strncasecmp(src->val, "data:", 5)) {
            u = malloc((size_t)src->vl + 1);
            if (!u) return;
            memcpy(u, src->val, (size_t)src->vl);
            u[decode_entities(u, src->vl)] = 0;
        } else if (src && src->vl) {
            add_link(d, src->val, src->vl);
            u = d->links[--d->nlinks];
        } else u = strdup("");
        GROW(d->imgs, d->nimgs, d->cimgs);
        himg_t *im = &d->imgs[d->nimgs];
        memset(im, 0, sizeof(*im));
        im->url = u;
        im->audio = HA_AUDIO;
        for (int i = 0; i < na; i++) {
            char nm[16];
            int l = at[i].nl < 15 ? at[i].nl : 15;
            memcpy(nm, at[i].name, (size_t)l);
            nm[l] = 0;
            im->audio |= html_audio_flag(nm);
        }
        html_audio_size(im);
        a = d->nimgs++;
        c = -1;
        break;
    }
    case T_FORM: {
        GROW(d->forms, d->nforms, d->cforms);
        hform_t *f = &d->forms[d->nforms];
        const attr_t *ac = attr_find(at, na, "action"), *m = attr_find(at, na, "method");
        if (ac && ac->vl) { add_link(d, ac->val, ac->vl); f->action = d->links[--d->nlinks]; }
        else f->action = strdup(d->base);
        f->post = m && m->vl == 4 && !strncasecmp(m->val, "post", 4);
        cur_form = d->nforms++;
        a = cur_form;
        break;
    }
    case T_LABEL: {
        const attr_t *fo = attr_find(at, na, "for");
        if (fo && fo->vl) c = pool_add(d, fo->val, fo->vl) + 1; /* 0 — "for" yo'q */
        break;
    }
    case T_INPUT:
    case T_TEXTAREA:
    case T_SELECT:
    case T_BUTTON: {
        const attr_t *ty = attr_find(at, na, "type");
        char t[16] = "text";
        if (ty) snprintf(t, sizeof(t), "%.*s", ty->vl < 15 ? ty->vl : 15, ty->val);
        int type = HF_TEXT;
        if (tag == T_TEXTAREA) type = HF_TEXTAREA;
        else if (tag == T_SELECT) type = HF_SELECT;
        else if (tag == T_BUTTON) type = !strcasecmp(t, "button") || !strcasecmp(t, "reset") ? HF_BUTTON : HF_SUBMIT;
        else if (!strcasecmp(t, "hidden")) type = HF_HIDDEN;
        else if (!strcasecmp(t, "password")) type = HF_PASSWORD;
        else if (!strcasecmp(t, "submit") || !strcasecmp(t, "image")) type = HF_SUBMIT;
        else if (!strcasecmp(t, "button") || !strcasecmp(t, "reset")) type = HF_BUTTON;
        else if (!strcasecmp(t, "checkbox")) type = HF_CHECKBOX;
        else if (!strcasecmp(t, "radio")) type = HF_RADIO;
        else if (!strcasecmp(t, "range")) type = HF_RANGE;
        else if (strcasecmp(t, "text") && strcasecmp(t, "search") && strcasecmp(t, "email") && strcasecmp(t, "url") &&
                 strcasecmp(t, "number") && strcasecmp(t, "tel"))
            return; /* file, range, color ... qo'llanmaydi */
        GROW(d->fields, d->nfields, d->cfields);
        hfield_t *f = &d->fields[d->nfields];
        memset(f, 0, sizeof(*f));
        f->form = cur_form;
        f->type = type;
        f->name = attr_dup(attr_find(at, na, "name"));
        f->value = attr_dup(attr_find(at, na, "value"));
        f->placeholder = attr_dup(attr_find(at, na, "placeholder"));
        f->tname = tag == T_INPUT ? attr_dup(ty) : NULL;
        f->checked = HF_IS_CHECK(type) && attr_find(at, na, "checked") != NULL;
        f->sel = -1;
        if (type == HF_RANGE) {
            const attr_t *mn = attr_find(at, na, "min"), *mx = attr_find(at, na, "max"), *sp = attr_find(at, na, "step");
            char nb[40];
            f->rmin = 0; f->rmax = 100; f->rstep = 1;
            if (mn && mn->vl) { snprintf(nb, sizeof(nb), "%.*s", mn->vl < 39 ? mn->vl : 39, mn->val); f->rmin = atof(nb); }
            if (mx && mx->vl) { snprintf(nb, sizeof(nb), "%.*s", mx->vl < 39 ? mx->vl : 39, mx->val); f->rmax = atof(nb); }
            if (sp && sp->vl) { snprintf(nb, sizeof(nb), "%.*s", sp->vl < 39 ? sp->vl : 39, sp->val); f->rstep = atof(nb); }
            if (!(f->rmax > f->rmin)) f->rmax = f->rmin + 100;
            if (!(f->rstep > 0) || f->rstep > f->rmax - f->rmin) f->rstep = sp && sp->vl && !strncasecmp(sp->val, "any", 3) ? 0 : 1;
            double v = f->value && f->value[0] ? atof(f->value) : (f->rmin + f->rmax) / 2;
            free(f->value);
            f->value = html_range_fmt(f, v);
        }
        if (!f->value && type == HF_SELECT) f->value = strdup("");
        if (!f->value) f->value = strdup(type == HF_SUBMIT && tag == T_INPUT ? "Yuborish" : HF_IS_CHECK(type) ? "on" : "");
        a = d->nfields++;
        if (type == HF_HIDDEN) return;
        break;
    }
    case T_OL:
        c = attr_find(at, na, "start") ? attr_int(attr_find(at, na, "start")) : 1;
        break;
    }
    int before = d->nops;
    op(d, OP_OPEN, tag, a, flags, c);
    if (d->nops == before) return;
    hop_t *o = &d->ops[d->nops - 1];
    const attr_t *id = attr_find(at, na, "id"), *cl = attr_find(at, na, "class"), *st = attr_find(at, na, "style");
    if (id && id->vl) o->id = pool_add(d, id->val, id->vl);
    if (cl && cl->vl) o->cls = pool_add(d, cl->val, cl->vl);
    const attr_t *oc = attr_find(at, na, "onclick");
    if (oc && oc->vl) {
        char *code = attr_dup(oc);
        if (code) { o->js = pool_add(d, code, (int)strlen(code)); free(code); }
    }
    /* qolgan atributlar ([atribut] selektorlari va getAttribute uchun) */
    {
        char *buf = NULL;
        size_t bl = 0, bc = 0;
        for (int i = 0; i < na; i++) {
            const attr_t *x = &at[i];
            if (!x->nl || (x->nl == 2 && !strncasecmp(x->name, "id", 2)) || (x->nl == 5 && !strncasecmp(x->name, "class", 5)) ||
                (x->nl == 5 && !strncasecmp(x->name, "style", 5)))
                continue;
            char *v = x->val && x->vl ? attr_dup(x) : strdup("");
            if (!v) continue;
            size_t vl = strlen(v), need = bl + (size_t)x->nl + vl + 3;
            if (need > 65536) { free(v); break; }
            if (need > bc) {
                bc = need * 2;
                char *nb = realloc(buf, bc);
                if (!nb) { free(v); break; }
                buf = nb;
            }
            for (int k = 0; k < x->nl; k++) {
                char ch = (char)tolower((unsigned char)x->name[k]);
                buf[bl++] = ch == '\x1f' || ch == '\x1e' ? '_' : ch;
            }
            buf[bl++] = '\x1f';
            for (size_t k = 0; k < vl; k++) buf[bl++] = v[k] == '\x1f' || v[k] == '\x1e' ? ' ' : v[k];
            buf[bl++] = '\x1e';
            free(v);
        }
        if (bl) o->xa = pool_add(d, buf, (int)bl);
        free(buf);
        o = &d->ops[d->nops - 1];
    }
    if (st && st->vl) {
        css_decl_t dc;
        memset(&dc, 0, sizeof(dc));
        css_parse_decls(st->val, st->vl, &dc);
        if (dc.set || dc.set2) {
            GROW(d->inl, d->ninl, d->cinl);
            d->inl[d->ninl] = dc;
            o->sty = d->ninl++;
        }
    }
}

void html_add_css_base(hdoc_t *d, const char *text, int len, const char *base) {
    if (!d || !text || len <= 0) return;
    if (!d->css) d->css = css_new();
    css_set_base(d->css, base);
    css_parse(d->css, text, len);
    css_set_base(d->css, NULL);
    free(d->ostyle_ok);
    d->ostyle_ok = NULL;
}

void html_add_css(hdoc_t *d, const char *text, int len) {
    if (!d || !text || len <= 0) return;
    if (!d->css) d->css = css_new();
    css_parse(d->css, text, len);
    free(d->ostyle_ok); /* kesh endi eskirgan */
    d->ostyle_ok = NULL;
}

hdoc_t *html_parse(const char *html0, int len0, const char *url, const char *ctype) {
    hdoc_t *d = calloc(1, sizeof(*d));
    if (d) d->focus_field = -1;
    snprintf(d->base, sizeof(d->base), "%s", url);
    cur_form = -1;
    /* Kodirovka */
    int cp1251 = 0, conv_len = len0;
    char *conv = NULL;
    const char *html = html0;
    if (!valid_utf8((const unsigned char *)html0, len0)) {
        const char *m = find_ci(html0, html0 + (len0 < 4096 ? len0 : 4096), "windows-1251");
        cp1251 = (ctype && strcasestr(ctype, "1251")) || m;
        conv = to_utf8(html0, len0, cp1251, &conv_len);
        html = conv;
    }
    int len = conv_len;
    const char *p = html, *end = html + len;
    while (p < end) {
        const char *lt = memchr(p, '<', (size_t)(end - p));
        if (!lt) { emit_text(d, p, (int)(end - p)); break; }
        if (lt > p) emit_text(d, p, (int)(lt - p));
        p = lt;
        if (p + 4 <= end && !strncmp(p, "<!--", 4)) {
            const char *e = find_ci(p + 4, end, "-->");
            p = e ? e + 3 : end;
            continue;
        }
        if (p + 1 < end && (p[1] == '!' || p[1] == '?')) {
            const char *e = memchr(p, '>', (size_t)(end - p));
            p = e ? e + 1 : end;
            continue;
        }
        int closing = p + 1 < end && p[1] == '/';
        const char *ns = p + 1 + closing, *ne = ns;
        while (ne < end && (isalnum((unsigned char)*ne) || *ne == '-' || *ne == ':')) ne++;
        if (ne == ns) { emit_text(d, p, 1); p++; continue; } /* "<" oddiy belgi */
        /* teg oxiri (qo'shtirnoq ichidagi > ni hisobga olib) */
        const char *q = ne;
        char quote = 0;
        while (q < end && (quote || *q != '>')) {
            if (quote) { if (*q == quote) quote = 0; }
            else if (*q == '"' || *q == '\'') quote = *q;
            q++;
        }
        const char *tag_end = q;
        p = q < end ? q + 1 : end;
        int nlen = (int)(ne - ns);
        char name[16];
        snprintf(name, sizeof(name), "%.*s", nlen < 15 ? nlen : 15, ns);
        for (char *c = name; *c; c++) *c = (char)tolower((unsigned char)*c);
        if (!closing && !strcmp(name, "style")) {
            const char *e = find_ci(p, end, "</style");
            html_add_css(d, p, (int)((e ? e : end) - p));
            if (!e) { p = end; continue; }
            const char *ge = memchr(e, '>', (size_t)(end - e));
            p = ge ? ge + 1 : end;
            continue;
        }
        if (!closing && !strcmp(name, "script")) {
            attr_t sa[24];
            int ns = parse_attrs(ne, tag_end, sa, 24);
            const char *e = find_ci(p, end, "</script");
            const attr_t *ty = attr_find(sa, ns, "type"), *src = attr_find(sa, ns, "src");
            int js = !ty || !ty->vl || find_ci(ty->val, ty->val + ty->vl, "javascript") || find_ci(ty->val, ty->val + ty->vl, "ecmascript");
            if (js && d->nscripts < 32) {
                hscript_t sc = { 0 };
                if (src && src->vl) {
                    add_link(d, src->val, src->vl);
                    sc.src = d->links[--d->nlinks];
                } else {
                    int n = (int)((e ? e : end) - p);
                    if (n > 0 && n <= (1 << 20) && !blank_text(p, n)) {
                        sc.code = malloc((size_t)n + 1);
                        memcpy(sc.code, p, (size_t)n);
                        sc.code[n] = 0;
                    }
                }
                if (sc.src || sc.code) {
                    GROW(d->scripts, d->nscripts, d->cscripts);
                    d->scripts[d->nscripts++] = sc;
                }
            }
            if (!e) { p = end; continue; }
            const char *ge = memchr(e, '>', (size_t)(end - e));
            p = ge ? ge + 1 : end;
            continue;
        }
        /* Ichidagi matni ko'rsatilmaydigan teglar (<noscript> — JavaScript yoqilgan bo'lsa) */
        if (!closing && !strcasecmp(name, "svg")) { /* ichki SVG — rasm sifatida */
            int depth = 1;
            const char *s = p;
            while (depth > 0 && s < end) {
                const char *o = find_ci(s, end, "<svg"), *cl = find_ci(s, end, "</svg");
                if (!cl) { s = end; break; }
                if (o && o < cl) { depth++; s = o + 4; }
                else { depth--; s = cl + 5; }
            }
            const char *ge = s < end ? memchr(s, '>', (size_t)(end - s)) : NULL;
            const char *se = ge ? ge + 1 : end;
            if (tag_end[-1] == '/') se = p; /* <svg/> */
            inline_svg = lt;
            inline_svg_len = (int)(se - lt);
            attr_t sat[24];
            int sna = parse_attrs(ne, tag_end, sat, 24);
            handle_tag(d, T_IMG, 0, sat, sna);
            inline_svg = NULL;
            p = se;
            continue;
        }
        static const char *const skip[] = { "script", "style", "template", "math", "iframe",
                                            "object", "video", "noembed", "noscript" };
        int skipped = 0;
        if (!closing)
            for (size_t k = 0; k < sizeof(skip) / sizeof(skip[0]); k++)
                if (!strcmp(name, skip[k]) && (html_js_enabled || strcmp(name, "noscript"))) {
                    char close[24];
                    snprintf(close, sizeof(close), "</%s", name);
                    const char *e = find_ci(p, end, close);
                    if (!e) { p = end; skipped = 1; break; }
                    const char *ge = memchr(e, '>', (size_t)(end - e));
                    p = ge ? ge + 1 : end;
                    skipped = 1;
                    break;
                }
        if (skipped) continue;
        if (!closing && !strcmp(name, "title")) {
            const char *e = find_ci(p, end, "</title");
            int n = e ? (int)(e - p) : 0;
            if (n > (int)sizeof(d->title) - 1) n = sizeof(d->title) - 1;
            memcpy(d->title, p, (size_t)n);
            n = decode_entities(d->title, n);
            d->title[n] = 0;
            for (char *c = d->title; *c; c++) if (*c == '\n' || *c == '\t' || *c == '\r') *c = ' ';
            if (e) { const char *ge = memchr(e, '>', (size_t)(end - e)); p = ge ? ge + 1 : end; }
            continue;
        }
        attr_t at[24];
        int na = parse_attrs(ne, tag_end, at, 24);
        if (!closing && !strcmp(name, "link")) {
            const attr_t *rel = attr_find(at, na, "rel"), *h = attr_find(at, na, "href"), *m = attr_find(at, na, "media");
            int print_only = m && find_ci(m->val, m->val + m->vl, "print") && !find_ci(m->val, m->val + m->vl, "screen");
            if (rel && h && h->vl && find_ci(rel->val, rel->val + rel->vl, "stylesheet") &&
                !find_ci(rel->val, rel->val + rel->vl, "alternate") && !print_only && d->ncss_urls < 8) {
                add_link(d, h->val, h->vl);
                d->css_urls[d->ncss_urls++] = d->links[--d->nlinks];
            }
            continue;
        }
        if (!closing && !strcmp(name, "base")) {
            const attr_t *h = attr_find(at, na, "href");
            if (h) {
                char ref[2048], abs_[2048];
                snprintf(ref, sizeof(ref), "%.*s", h->vl, h->val);
                url_resolve(d->base, ref, abs_, sizeof(abs_));
                snprintf(d->base, sizeof(d->base), "%s", abs_);
            }
            continue;
        }
        int tag = lookup_tag(name, (int)strlen(name));
        if (tag == T_OTHER || tag == T_SPAN || tag == T_LABEL) {
            /* noma'lum teg: hidden bo'lsa yashirish uchun ochiq/yopiq yozamiz */
            if (!closing && (attr_find(at, na, "hidden") || style_hidden(attr_find(at, na, "style")))) {
                /* yopilishini kutamiz: shu nomdagi teglarni sanab */
                int depth = 1;
                const char *s = p;
                char open[24], close[24];
                snprintf(open, sizeof(open), "<%s", name);
                snprintf(close, sizeof(close), "</%s", name);
                while (depth > 0 && s < end) {
                    const char *o = find_ci(s, end, open), *cl = find_ci(s, end, close);
                    if (!cl) { s = end; break; }
                    if (o && o < cl && !isalnum((unsigned char)o[strlen(open)])) { depth++; s = o + 1; }
                    else { depth--; s = cl + 1; }
                }
                const char *ge = s < end ? memchr(s, '>', (size_t)(end - s)) : NULL;
                p = ge ? ge + 1 : end;
                continue;
            }
            if (tag == T_OTHER) continue;
        }
        if (!closing && tag == T_CANVAS) { /* ichidagi zaxira mazmun ko'rsatilmaydi */
            handle_tag(d, tag, 0, at, na);
            const char *e = find_ci(p, end, "</canvas");
            if (e) { const char *ge = memchr(e, '>', (size_t)(end - e)); p = ge ? ge + 1 : end; }
            else p = end;
            continue;
        }
        if (!closing && tag == T_AUDIO) { /* zaxira mazmun ko'rsatilmaydi; <source src> olinadi */
            const char *e = find_ci(p, end, "</audio");
            const char *ae = e ? e : end;
            attr_t sat[12];
            const char *s = p;
            while (s < ae) {
                const char *so = find_ci(s, ae, "<source");
                if (!so) break;
                const char *ge = memchr(so, '>', (size_t)(ae - so));
                if (!ge) break;
                int ns = parse_attrs(so + 7, ge, sat, 12);
                const attr_t *sr = attr_find(sat, ns, "src");
                const attr_t *ty = attr_find(sat, ns, "type");
                int ok = !ty || !ty->vl || find_ci(ty->val, ty->val + ty->vl, "mpeg") || find_ci(ty->val, ty->val + ty->vl, "mp3") ||
                         find_ci(ty->val, ty->val + ty->vl, "ogg") || find_ci(ty->val, ty->val + ty->vl, "wav");
                if (sr && sr->vl && ok) { audio_source = sr; break; }
                s = ge + 1;
            }
            handle_tag(d, tag, 0, at, na);
            audio_source = NULL;
            if (e) { const char *ge = memchr(e, '>', (size_t)(end - e)); p = ge ? ge + 1 : end; }
            else p = end;
            continue;
        }
        if (!closing && tag == T_SELECT) {
            handle_tag(d, tag, 0, at, na);
            const char *e = find_ci(p, end, "</select");
            const char *se = e ? e : end;
            if (d->nfields && d->ops[d->nops - 1].tag == T_SELECT) parse_options(d, &d->fields[d->nfields - 1], p, se);
            if (e) { const char *ge = memchr(e, '>', (size_t)(end - e)); p = ge ? ge + 1 : end; }
            else p = end;
            continue;
        }
        if (!closing && tag == T_TEXTAREA) {
            handle_tag(d, tag, 0, at, na);
            const char *e = find_ci(p, end, "</textarea");
            if (d->nfields && d->ops[d->nops - 1].tag == T_TEXTAREA) {
                hfield_t *f = &d->fields[d->nfields - 1];
                int n = e ? (int)(e - p) : 0;
                free(f->value);
                f->value = malloc((size_t)n + 1);
                memcpy(f->value, p, (size_t)n);
                n = decode_entities(f->value, n);
                f->value[n] = 0;
            }
            op(d, OP_CLOSE, T_TEXTAREA, 0, 0, 0);
            if (e) { const char *ge = memchr(e, '>', (size_t)(end - e)); p = ge ? ge + 1 : end; }
            continue;
        }
        handle_tag(d, tag, closing, at, na);
    }
    free(conv);
    d->plen0 = d->plen;
    return d;
}

hdoc_t *html_plain(const char *text, int len, const char *url) {
    hdoc_t *d = calloc(1, sizeof(*d));
    if (d) d->focus_field = -1;
    snprintf(d->base, sizeof(d->base), "%s", url);
    op(d, OP_OPEN, T_PRE, -1, 0, 0);
    char *conv = NULL;
    if (!valid_utf8((const unsigned char *)text, len)) { conv = to_utf8(text, len, 0, &len); text = conv; }
    op(d, OP_TEXT, 0, pool_add(d, text, len), len, 0);
    op(d, OP_CLOSE, T_PRE, 0, 0, 0);
    free(conv);
    d->plen0 = d->plen;
    return d;
}

void html_free(hdoc_t *d) {
    if (!d) return;
    if (d->js_free) d->js_free(d);   /* JavaScript holati DOM tugunlariga bog'langan — avval */
    dom_free(d);
    for (int i = 0; i < d->nscripts; i++) { free(d->scripts[i].src); free(d->scripts[i].code); }
    free(d->scripts);
    for (int i = 0; i < d->nlinks; i++) free(d->links[i]);
    for (int i = 0; i < d->nimgs; i++) { free(d->imgs[i].url); canvas_free(d->imgs[i].cv); }
    for (int i = 0; i < d->nforms; i++) free(d->forms[i].action);
    for (int i = 0; i < d->nfields; i++) {
        free(d->fields[i].name);
        free(d->fields[i].value);
        free(d->fields[i].placeholder);
        free(d->fields[i].tname);
        for (int k = 0; k < d->fields[i].nopt; k++) { free(d->fields[i].opt_label[k]); free(d->fields[i].opt_value[k]); }
        free(d->fields[i].opt_label);
        free(d->fields[i].opt_value);
    }
    free(d->links); free(d->imgs); free(d->forms); free(d->fields);
    free(d->pool); free(d->ops); free(d->box); free(d->tfs); free(d->kfs); free(d->decos); free(d->stk); free(d->face_font);
    for (int i = 0; i < d->ncss_urls; i++) free(d->css_urls[i]);
    css_free(d->css);
    free(d->inl); free(d->ostyle); free(d->ostyle_ok); free(d->sib);
    free(d);
}

const char *html_text(const hdoc_t *d, const hbox_t *b) { return d->pool + b->off; }

/* ---------- Joylashuv ---------- */
float html_zoom = 1.0f;
#define CSS(v) ((int)((v) * 1.9f * ui_scale * html_zoom + 0.5f))

int html_base_size(void) { return CSS(16); }
float html_css_scale(void) { return 1.9f * ui_scale * html_zoom; }

typedef struct {
    int tag;
    int font, size, link, pre, hidden, center, underline, button, field;
    uint32_t color;
    uint32_t ibg;           /* qatordagi matn foni (CSS, inline element) */
    int right;              /* text-align: right */
    int block;              /* blok element (CSS display hisobga olingan) */
    int bg_box, bg_y0;      /* blok foni/chegarasi: HB_RECT indeksi va boshlanish y */
    int deco;               /* padding/border/max-width qo'llangan */
    int deco_pb;            /* yopilganda qo'shiladigan past chekinish (padding + border) */
    int wrestore;           /* yopilganda L->width ga qaytariladigan qiymat */
    uint32_t pbg;           /* eng yaqin fon rangi (matn kontrasti uchun, 0 — sahifa foni) */
    int mb;                 /* CSS margin-bottom (-1 — standart) */
    int id, cls;            /* selektorlar uchun (pool ofseti, -1 — yo'q) */
    int indent;
    int list_ord, list_n;   /* ol uchun hisoblagich */
    int quote_box;          /* blockquote chizig'i */
    int y0;
    int flex;               /* flex konteyner: L->flex indeksi + 1 (0 — emas) */
    int fitem;              /* flex element: reja indeksi + 1, -1 — rejadan tashqari, 0 — emas */
    int fwr;                /* flex element yopilganda L->width ga qaytariladi */
    int anon;               /* flex ichidagi matn uchun yasalgan "anonim" element */
    int op;                 /* elementning OP_OPEN indeksi (-1 — yo'q): quti → DOM tugun */
    /* CSS position */
    int pos;                /* CSS_POS_* */
    int zkey;               /* bo'yash qatlami (avlodlarga o'tadi) */
    int box0;               /* elementning birinchi qutisi */
    int cbx, cby, cbw;      /* chegara qutisi (absolute avlodlar uchun o'rab turuvchi blok) */
    int ex, ey, wexp;       /* absolute: boshlang'ich joy va aniq kenglik (0 — mazmunga qarab) */
    int sv[8];              /* absolute: oqim holati (yopilganda tiklanadi) */
    int pr;                 /* o'ng chekinish (padding + border) */
    int cy0, minh;          /* mazmun boshi va height/min-height */
    int cbox0, vcenter;     /* mazmunning birinchi qutisi; tugma: mazmun vertikal markazda */
    int clip, clipb, exact; /* faol kesuvchi (avlodlarga o'tadi), o'z HB_CLIP qutisi, height aniq (overflow) */
    int tf, tfb;            /* faol transform (avlodlarga o'tadi) va o'z HB_TF qutisi */
    int maxh;               /* max-height (faqat overflow bilan), 0 — yo'q */
    uint8_t offu[4];
    int16_t off[4];
    int pe_ok;              /* ::after yopilishda tekshiriladi */
    int efont;              /* haqiqiy shrift (veb-shrift yoki font) */
    int fam, ital;          /* @font-face oilasi (css_font_faces indeksi, -1 — tizim shrifti), kursiv */
    int tsh;                /* text-shadow: decos indeksi + 1 (meros) */
} st_t;

/* Flexbox rejasi: konteyner ochilganda bevosita bolalar oldindan o'lchanadi va har biriga
 * ustun (x, kenglik) beriladi; keyin har bola o'z ustunida odatdagidek joylashtiriladi. */
#define FLEX_ITEMS 128
#define FLEX_DEPTH 16
#define GRID_ROWS 256
typedef struct {
    int dir, justify, align, gap_c, gap_r;
    int n, next, placed;
    int x[FLEX_ITEMS], w[FLEX_ITEMS], line[FLEX_ITEMS];
    int box0[FLEX_ITEMS], box1[FLEX_ITEMS], bgbox[FLEX_ITEMS], bottom[FLEX_ITEMS];
    int cont_lx, cont_w;
    int line_y, cur_line, line_first, line_last, max_bottom;
    /* grid: har element o'z katagida (qator + qamrov); hammasi konteyner boshida joylashtiriladi,
     * yopilganda qator balandliklari hisoblanib, elementlar o'z qatoriga suriladi */
    int grid, nrows;
    int rspan[FLEX_ITEMS];
    int rfix[GRID_ROWS];    /* qatorning aniq balandligi (px), -1 — mazmunga qarab; -2 — minmax: rmin dan kam emas */
    int rmin[GRID_ROWS];
} flex_t;

/* Joyi hali aniqlanmagan absolute element (o'rab turuvchi blok yopilganda joylanadi). */
typedef struct { int box0, box1, cb, ex, ey, w, h; uint8_t offu[4]; int16_t off[4]; } pend_t;
#define MAX_PEND 256

typedef struct {
    hdoc_t *d;
    int width;
    pend_t pend[MAX_PEND];
    int npend, any_z;
    st_t st[256];
    int sp;
    int x, y, line_start, line_h, space, last_margin;
    int lx;                 /* joriy qator boshlanadigan x (indent) */
    flex_t flex[FLEX_DEPTH];
    int nflex;
    const css_decl_t *force_cs; /* ::before/::after: soxta elementning uslubi */
    int force_op, pe_depth;
    /* position: sticky — qutilar oralig'i va ota blok qutilari (joylashuv oxirida o'lchanadi) */
    struct { int box0, box1, pdepth, pbox0, pbox1, top, bottom; } stk[256];
    int nstk;
} lay_t;

static st_t *top(lay_t *L) { return &L->st[L->sp]; }

static hbox_t *add_box(lay_t *L, int kind) {
    hdoc_t *d = L->d;
    if (d->nbox >= MAX_BOXES) return NULL;
    GROW(d->box, d->nbox, d->cbox);
    hbox_t *b = &d->box[d->nbox++];
    memset(b, 0, sizeof(*b));
    b->kind = (uint8_t)kind;
    b->link = -1;
    b->field = -1;
    b->img = -1;
    b->op = top(L)->op;
    b->z = (int16_t)top(L)->zkey;
    b->clip = top(L)->clip;
    b->tf = top(L)->tf;
    return b;
}

static int line_height(int size) { return (int)(size * 1.45f); }

static void finish_line(lay_t *L) {
    hdoc_t *d = L->d;
    if (L->line_start >= d->nbox && L->x == L->lx) return; /* bo'sh qator */
    int lh = L->line_h;
    int minx = 1 << 30, maxx = 0, center = top(L)->center, right = top(L)->right;
    for (int i = L->line_start; i < d->nbox; i++) {
        hbox_t *b = &d->box[i];
        if (b->oof || (b->kind == HB_RECT && b->w == 0)) continue;
        if (b->kind == HB_TEXT)
            b->y = L->y + lh - line_height(b->size) + (line_height(b->size) - (int)(b->size * 1.2f)) / 2 + b->rdy;
        else if (b->kind != HB_RECT)
            b->y = L->y + lh - b->h - (b->kind == HB_FIELD ? CSS(4) : 0) + b->rdy;
        if (b->x < minx) minx = b->x;
        if (b->x + b->w > maxx) maxx = b->x + b->w;
    }
    if (right && maxx > minx && !center) {
        int shift = L->width - maxx;
        if (shift > 0)
            for (int i = L->line_start; i < d->nbox; i++)
                if (!d->box[i].oof) d->box[i].x += shift;
    }
    if (center && maxx > minx) {
        int shift = L->lx + (L->width - L->lx - (maxx - minx)) / 2 - minx;
        if (shift > 0)
            for (int i = L->line_start; i < d->nbox; i++)
                if (!d->box[i].oof) d->box[i].x += shift;
    }
    L->y += lh;
    L->x = L->lx;
    L->line_start = d->nbox;
    L->line_h = line_height(top(L)->size);
    L->space = 0;
    L->last_margin = 0;
}

static void block_break(lay_t *L, int margin) {
    finish_line(L);
    if (margin > L->last_margin) {
        L->y += margin - L->last_margin;
        L->last_margin = margin;
    }
    L->lx = top(L)->indent;
    L->x = L->lx;
    L->line_start = L->d->nbox;
    L->line_h = line_height(top(L)->size);
}

static int utf8_len1(const char *w, int n) { /* birinchi belgining baytlari */
    int k = 1;
    while (k < n && ((unsigned char)w[k] & 0xC0) == 0x80) k++;
    return k;
}

static void place_text(lay_t *L, const char *w, int n, int add_space) {
    st_t *s = top(L);
    if (s->hidden || n <= 0) return;
    int ww = text_width_n((font_weight_t)s->efont, s->size, w, n);
    int sw = add_space && L->x > L->lx ? text_width((font_weight_t)s->efont, s->size, " ") : 0;
    if (L->x + sw + ww > L->width && L->x > L->lx) { finish_line(L); sw = 0; }
    /* juda uzun so'z — bo'laklarga (bitta belgi ustundan keng bo'lsa ham joylanadi) */
    if (ww > L->width - L->lx && n > 1 && utf8_len1(w, n) < n) {
        int i = 0;
        while (i < n) {
            int j = i, best = i;
            while (j < n) {
                int k = j + 1;
                while (k < n && ((unsigned char)w[k] & 0xC0) == 0x80) k++;
                if (text_width_n((font_weight_t)s->efont, s->size, w + i, k - i) > L->width - L->x && best > i) break;
                best = k;
                j = k;
            }
            place_text(L, w + i, best - i, 0);
            if (best < n) finish_line(L);
            i = best;
        }
        return;
    }
    hdoc_t *d = L->d;
    hbox_t *last = d->nbox > L->line_start ? &d->box[d->nbox - 1] : NULL;
    /* oldingi quti bilan birlashtirish (bir xil uslub, matn pool oxirida) */
    if (last && last->kind == HB_TEXT && last->font == s->efont && last->deco == s->tsh && last->size == s->size && last->color == s->color &&
        last->link == s->link && last->field == s->field && last->bg == s->ibg && last->off + last->len + 1 == d->plen &&
        last->x + last->w == L->x) {
        if (d->plen + n + 2 > d->pcap) {
            d->pcap = d->pcap * 2 + n + 64;
            d->pool = realloc(d->pool, (size_t)d->pcap);
        }
        d->plen--; /* NUL ustiga yozamiz */
        if (sw) d->pool[d->plen++] = ' ';
        memcpy(d->pool + d->plen, w, (size_t)n);
        d->plen += n;
        d->pool[d->plen++] = 0;
        last->len += n + (sw ? 1 : 0);
        last->w = text_width_n((font_weight_t)s->efont, s->size, d->pool + last->off, last->len);
        L->x = last->x + last->w;
        return;
    }
    L->x += sw;
    char *tmp = malloc((size_t)n + 1);
    memcpy(tmp, w, (size_t)n);
    int off = pool_add(d, tmp, n);
    free(tmp);
    hbox_t *b = add_box(L, HB_TEXT);
    if (!b) return;
    b->font = (uint8_t)s->efont;
    b->deco = s->tsh;
    b->size = s->size;
    b->color = s->color;
    b->bg = s->ibg;
    b->underline = (uint8_t)s->underline;
    b->button = (uint8_t)s->button;
    b->link = s->link;
    b->field = s->field;
    b->off = off;
    b->len = n;
    b->x = L->x;
    b->w = ww;
    b->h = (int)(s->size * 1.2f);
    L->x += ww;
    int lh = line_height(s->size);
    if (lh > L->line_h) L->line_h = lh;
}

static void layout_text(lay_t *L, const char *t, int n) {
    st_t *s = top(L);
    if (s->hidden) return;
    if (s->pre) {
        int i = 0;
        while (i < n) {
            int j = i;
            while (j < n && t[j] != '\n') j++;
            /* tablarni bo'sh joyga, qatorni so'zlar bo'yicha (bo'sh joylar saqlanadi) */
            int k = i;
            while (k < j) {
                int e = k;
                while (e < j && t[e] != ' ' && t[e] != '\t') e++;
                if (e > k) place_text(L, t + k, e - k, 0);
                while (e < j && (t[e] == ' ' || t[e] == '\t')) {
                    L->x += text_width((font_weight_t)s->efont, s->size, " ") * (t[e] == '\t' ? 4 : 1);
                    e++;
                }
                k = e;
            }
            if (j < n) {
                if (L->x == L->lx && L->line_start == L->d->nbox) L->y += line_height(s->size); /* bo'sh qator */
                else finish_line(L);
            }
            i = j + 1;
        }
        return;
    }
    int i = 0;
    while (i < n) {
        int ws = 0;
        while (i < n && (t[i] == ' ' || t[i] == '\n' || t[i] == '\t' || t[i] == '\r' || t[i] == '\f')) { ws = 1; i++; }
        if (ws) L->space = 1;
        int j = i;
        while (j < n && t[j] != ' ' && t[j] != '\n' && t[j] != '\t' && t[j] != '\r' && t[j] != '\f') j++;
        if (j > i) {
            place_text(L, t + i, j - i, L->space);
            L->space = 0;
        }
        i = j;
    }
}

static void place_img(lay_t *L, int idx, int alt_off, const css_decl_t *c) {
    st_t *s = top(L);
    if (s->hidden || idx < 0 || idx >= L->d->nimgs) return; /* JavaScript yaratgan src siz rasm */
    hdoc_t *d = L->d;
    himg_t *im = &d->imgs[idx];
    im->color = s->color; /* ichki SVG currentColor — rasm hali yuklanmagan bo'lsa ham kerak */
    /* tabiiy nisbat: atributlardan yoki yuklangan rasmdan */
    int rw = 0, rh = 0;
    if (im->attr_w > 0 && im->attr_h > 0) { rw = im->attr_w; rh = im->attr_h; }
    else if (im->nat_w > 0 && im->nat_h > 0) { rw = im->nat_w; rh = im->nat_h; }
    int cw = 0, ch = 0;
    if (c && (c->set & CP_WIDTH) && c->width_unit == CSS_LEN_PX && c->width > 0) cw = CSS(c->width);
    else if (c && (c->set & CP_WIDTH) && c->width_unit == CSS_LEN_PCT && c->width > 0)
        cw = (int)((long long)(L->width - L->lx) * c->width / 100);
    if (c && (c->set2 & CP2_HEIGHT) && c->height > 0) ch = CSS(c->height);
    int w = 0, h = 0;
    if (cw > 0 && ch > 0) { w = cw; h = ch; }
    else if (cw > 0 && rw > 0) { w = cw; h = (int)((long long)cw * rh / rw); }
    else if (ch > 0 && rh > 0) { h = ch; w = (int)((long long)ch * rw / rh); }
    else if (im->attr_w > 0 && im->attr_h > 0) { w = CSS(im->attr_w); h = CSS(im->attr_h); }
    else if (im->nat_w > 0) {
        /* rasm piksellari CSS px deb olinadi */
        w = CSS(im->nat_w);
        h = CSS(im->nat_h);
        if (im->attr_w > 0) { h = h * CSS(im->attr_w) / (w ? w : 1); w = CSS(im->attr_w); }
        else if (im->attr_h > 0) { w = w * CSS(im->attr_h) / (h ? h : 1); h = CSS(im->attr_h); }
    }
    if ((im->attr_w > 0 && im->attr_w <= 2) || (im->attr_h > 0 && im->attr_h <= 2)) return; /* kuzatuv piksellari */
    if (w <= 0 || h <= 0) {
        if (alt_off >= 0 && d->pool[alt_off]) { /* rasm hali yo'q — alt matni */
            int save = s->color;
            s->color = theme.text2;
            layout_text(L, d->pool + alt_off, (int)strlen(d->pool + alt_off));
            s->color = (uint32_t)save;
        }
        return;
    }
    int avail = L->width - L->lx;
    if (w > avail) { h = (int)((long long)h * avail / w); w = avail; }
    if (L->x + w > L->width && L->x > L->lx) finish_line(L);
    else if (L->space && L->x > L->lx) L->x += text_width((font_weight_t)s->efont, s->size, " ");
    L->space = 0;
    hbox_t *b = add_box(L, HB_IMG);
    if (!b) return;
    b->img = idx;
    b->link = s->link;
    b->x = L->x;
    b->w = w;
    b->h = h;
    L->x += w;
    if (h > L->line_h) L->line_h = h;
    if (w > avail / 2) finish_line(L);
}

static void place_field(lay_t *L, int fi) {
    st_t *s = top(L);
    if (s->hidden || fi < 0 || fi >= L->d->nfields) return;
    hfield_t *f = &L->d->fields[fi];
    int avail = L->width - L->lx;
    int w, h = CSS(36);
    if (HF_IS_CHECK(f->type)) { w = h = CSS(22); }
    else if (f->type == HF_TEXTAREA) { finish_line(L); w = avail; h = CSS(110); }
    else if (f->type == HF_SUBMIT || f->type == HF_BUTTON) w = text_width(FONT_MEDIUM, html_base_size(), f->value) + CSS(28);
    else if (f->type == HF_SELECT) {
        w = CSS(60);
        for (int i = 0; i < f->nopt; i++) {
            int tw = text_width(FONT_REGULAR, html_base_size(), f->opt_label[i]) + CSS(60);
            if (tw > w) w = tw;
        }
    } else if (f->type == HF_RANGE) { w = avail < CSS(220) ? avail : CSS(220); h = CSS(28); }
    else w = avail < CSS(260) ? avail : CSS(260);
    if (w > avail) w = avail;
    if (L->x + w > L->width && L->x > L->lx) finish_line(L);
    else if (L->x > L->lx) L->x += CSS(6);
    hbox_t *b = add_box(L, HB_FIELD);
    if (!b) return;
    b->field = fi;
    b->x = L->x;
    b->w = w;
    b->h = h;
    L->x += w + CSS(4);
    if (h + CSS(8) > L->line_h) L->line_h = h + CSS(8);
    L->space = 0;
    if (f->type == HF_TEXTAREA) finish_line(L);
}

/* font-family ro'yxatidagi birinchi @font-face oilasi (css_font_faces indeksi), -1 — yo'q */
static int match_family(const hdoc_t *d, const char *list) {
    const css_face_t *f;
    int n = css_font_faces(d->css, &f);
    const char *p = list;
    while (n > 0 && *p) {
        const char *e = strchr(p, ',');
        size_t l = e ? (size_t)(e - p) : strlen(p);
        for (int i = 0; i < n; i++)
            if (strlen(f[i].family) == l && !memcmp(f[i].family, p, l)) return i;
        if (!e) break;
        p = e + 1;
    }
    return -1;
}

/* oila + og'irlik + kursiv → yuklangan veb-shrift (yoki tizim shrifti) */
static void upd_efont(lay_t *L, st_t *s) {
    s->efont = s->font;
    const hdoc_t *d = L->d;
    const css_face_t *f;
    int n = css_font_faces(d->css, &f);
    if (s->fam < 0 || s->fam >= n || !d->face_font) return;
    int bold = s->font == FONT_SEMIBOLD || s->font == FONT_MEDIUM, best = -1, bs = -1;
    for (int i = 0; i < n && i < d->nface_font; i++) {
        if (strcmp(f[i].family, f[s->fam].family) || d->face_font[i] < 0) continue;
        int sc = (f[i].bold == bold) * 2 + (f[i].italic == (s->ital != 0));
        if (sc > bs) { bs = sc; best = i; }
    }
    if (best >= 0 && d->face_font[best] < 256) s->efont = d->face_font[best];
}

static void push(lay_t *L, int tag) {
    if (L->sp >= 255) return;
    L->st[L->sp + 1] = L->st[L->sp];
    L->sp++;
    st_t *s = top(L);
    s->tag = tag;
    s->list_n = 0;
    s->bg_box = -1;
    s->deco = s->deco_pb = s->wrestore = 0;
    s->mb = -1;
    s->id = s->cls = -1;
    s->block = is_block(tag);
    s->flex = s->fitem = s->fwr = s->anon = 0;
    s->pos = CSS_POS_STATIC;
    s->minh = 0;
    s->wexp = 0;
    s->pr = 0;
    s->clipb = -1;
    s->tfb = -1;
    s->exact = 0;
    s->maxh = 0;
    s->pe_ok = 0;
}

/* ---------- CSS position ---------- */
int html_view_h = 800, html_view_margin = 0;

static void shift_boxes(lay_t *L, int b0, int b1, int dx, int dy) {
    if (!dx && !dy) return;
    for (int i = b0; i < b1 && i < L->d->nbox; i++) { L->d->box[i].x += dx; L->d->box[i].y += dy; }
}

static int off_px(int unit, int v, int ref) { return unit == CSS_LEN_PCT ? ref * v / 100 : CSS(v); }

/* cb — o'rab turuvchi blok (stek indeksi, 0 — sahifa, -1 — oyna/fixed) uchun kutayotgan elementlar */
static void resolve_pend(lay_t *L, int cb, int x, int y, int w, int h) {
    for (int i = 0; i < L->npend;) {
        pend_t *p = &L->pend[i];
        if (p->cb != cb) { i++; continue; }
        int tx = p->ex, ty = p->ey;
        if (p->offu[3] != CSS_LEN_AUTO) tx = x + off_px(p->offu[3], p->off[3], w);
        else if (p->offu[1] != CSS_LEN_AUTO) tx = x + w - off_px(p->offu[1], p->off[1], w) - p->w;
        if (p->offu[0] != CSS_LEN_AUTO) ty = y + off_px(p->offu[0], p->off[0], h);
        else if (p->offu[2] != CSS_LEN_AUTO) ty = y + h - off_px(p->offu[2], p->off[2], h) - p->h;
        shift_boxes(L, p->box0, p->box1, tx - p->ex, ty - p->ey);
        if (cb < 0)
            for (int k = p->box0; k < p->box1 && k < L->d->nbox; k++) L->d->box[k].fixed = 1;
        *p = L->pend[--L->npend];
    }
}

/* Element ochilganda: position bo'yicha tayyorgarlik. Absolute/fixed uchun 1 (oqimdan chiqarildi). */
static int pos_open(lay_t *L, st_t *s, const css_decl_t *cs, int in_flex) {
    st_t *par = &L->st[L->sp - 1];
    s->box0 = L->d->nbox;
    s->cbx = L->x; s->cby = L->y; s->cbw = L->width - L->x; /* blok bo'lsa keyin aniqlanadi */
    if (!cs || !(cs->set2 & CP2_POS) || cs->pos == CSS_POS_STATIC || s->hidden) {
        if (cs && (cs->set2 & (CP2_HEIGHT | CP2_MINH))) {
            int h = (cs->set2 & CP2_HEIGHT) ? cs->height : 0;
            if ((cs->set2 & CP2_MINH) && cs->minh > h) h = cs->minh;
            s->minh = CSS(h);
        }
        return 0;
    }
    int pos = cs->pos;
    if ((pos == CSS_POS_ABSOLUTE || pos == CSS_POS_FIXED) && in_flex) pos = CSS_POS_RELATIVE; /* soddalashtirish */
    if (pos == CSS_POS_FIXED) s->clip = s->tf = -1; /* oynaga bog'langan — ota kesuvchilar ta'sir qilmaydi */
    s->pos = pos;
    for (int i = 0; i < 4; i++) {
        s->offu[i] = (cs->set2 & ((uint32_t)CP2_TOP << i)) ? cs->off_unit[i] : CSS_LEN_AUTO;
        s->off[i] = cs->off[i];
    }
    int z = (cs->set2 & CP2_Z) && cs->z != CSS_Z_AUTO ? 2 * cs->z + 1 : (par->zkey > 0 ? par->zkey : 1);
    if (z < -32000) z = -32000;
    if (z > 32000) z = 32000;
    s->zkey = z;
    if (z) L->any_z = 1;
    if (cs->set2 & (CP2_HEIGHT | CP2_MINH)) {
        int h = (cs->set2 & CP2_HEIGHT) ? cs->height : 0;
        if ((cs->set2 & CP2_MINH) && cs->minh > h) h = cs->minh;
        s->minh = CSS(h);
    }
    if (pos != CSS_POS_ABSOLUTE && pos != CSS_POS_FIXED) return 0;
    /* oqim holatini saqlash; element o'z qatorlaridan boshlanadi */
    int *v = s->sv;
    v[0] = L->x; v[1] = L->y; v[2] = L->lx; v[3] = L->line_start; v[4] = L->line_h; v[5] = L->space;
    v[6] = L->last_margin; v[7] = L->width;
    s->block = 1;
    s->ey = L->x > L->lx ? L->y + L->line_h : L->y;
    s->ex = L->lx;
    /* o'rab turuvchi blokning kengligi */
    int cbw = L->width - L->lx;
    if (pos == CSS_POS_FIXED) cbw = L->st[0].cbw + 2 * html_view_margin;
    else
        for (int j = L->sp - 1; j >= 1; j--)
            if (L->st[j].pos != CSS_POS_STATIC) { cbw = L->st[j].cbw; break; }
    int w = 0;
    if ((cs->set & CP_WIDTH) && cs->width_unit != CSS_LEN_AUTO) w = cs->width_unit == CSS_LEN_PCT ? cbw * cs->width / 100 : CSS(cs->width);
    else if (s->offu[1] != CSS_LEN_AUTO && s->offu[3] != CSS_LEN_AUTO)
        w = cbw - off_px(s->offu[1], s->off[1], cbw) - off_px(s->offu[3], s->off[3], cbw);
    if (w > 0) s->wexp = w;
    int avail = w > 0 ? w : cbw;
    if (avail < CSS(40)) avail = CSS(40);
    s->cbx = s->ex; s->cby = s->ey; s->cbw = avail;
    L->y = s->ey;
    L->x = L->lx = s->indent = s->ex;
    L->width = s->ex + avail;
    L->line_start = L->d->nbox;
    L->line_h = line_height(s->size);
    L->space = 0;
    L->last_margin = 0;
    return 1;
}

/* Element yopilganda (bezak va mazmun tugagach). Absolute/fixed uchun 1 — oqim tiklandi. */
static int pos_close(lay_t *L, st_t *s, int idx) {
    if (s->pos == CSS_POS_STATIC) return 0;
    hdoc_t *d = L->d;
    if (s->pos == CSS_POS_RELATIVE || s->pos == CSS_POS_STICKY) {
        resolve_pend(L, idx, s->cbx, s->cby, s->cbw, L->y - s->cby);
        int pw = L->st[idx - 1 >= 0 ? idx - 1 : 0].cbw;
        int dx = s->offu[3] != CSS_LEN_AUTO ? off_px(s->offu[3], s->off[3], pw)
               : s->offu[1] != CSS_LEN_AUTO ? -off_px(s->offu[1], s->off[1], pw) : 0;
        int dy = s->offu[0] == CSS_LEN_PX ? CSS(s->off[0]) : s->offu[2] == CSS_LEN_PX ? -CSS(s->off[2]) : 0;
        if (s->pos == CSS_POS_STICKY) { /* yopishqoq — oddiy joyida; siljishni brauzer chizishda hisoblaydi */
            dx = dy = 0;
            if (L->nstk < (int)(sizeof(L->stk) / sizeof(L->stk[0])) && d->nbox > s->box0) {
                int k = L->nstk++;
                L->stk[k].box0 = s->box0;
                L->stk[k].box1 = d->nbox;
                L->stk[k].pdepth = idx - 1;
                L->stk[k].pbox0 = L->st[idx - 1 >= 0 ? idx - 1 : 0].box0;
                L->stk[k].pbox1 = idx - 1 >= 1 ? -1 : 0; /* sahifa ildizi — hujjat oxirigacha */
                L->stk[k].top = s->offu[0] == CSS_LEN_PX ? CSS(s->off[0]) : s->offu[0] == CSS_LEN_PCT ? html_view_h * s->off[0] / 100 : HSTK_AUTO;
                L->stk[k].bottom = s->offu[2] == CSS_LEN_PX ? CSS(s->off[2]) : s->offu[2] == CSS_LEN_PCT ? html_view_h * s->off[2] / 100 : HSTK_AUTO;
                for (int i = s->box0; i < d->nbox; i++)
                    if (!d->box[i].sticky) d->box[i].sticky = (uint16_t)(k + 1);
            }
        }
        shift_boxes(L, s->box0, d->nbox, dx, 0);
        for (int i = s->box0; dy && i < d->nbox; i++) { /* hali tugamagan qatorda y keyin hisoblanadi */
            if (i >= L->line_start && !d->box[i].oof) d->box[i].rdy = (int16_t)(d->box[i].rdy + dy);
            else d->box[i].y += dy;
        }
        return 0;
    }
    finish_line(L);
    int w = s->wexp;
    if (!w) { /* mazmunga qarab (shrink-to-fit) */
        int maxx = s->ex;
        for (int i = s->box0; i < d->nbox; i++) {
            hbox_t *b = &d->box[i];
            if ((b->kind == HB_RECT && i == s->bg_box) || b->kind == HB_TF || b->kind == HB_CLIP) continue;
            if (b->x + b->w > maxx) maxx = b->x + b->w;
        }
        w = maxx - s->ex + s->pr;
        if (s->bg_box >= 0 && s->bg_box < d->nbox && d->box[s->bg_box].w > w) d->box[s->bg_box].w = w;
        if (s->tfb >= 0 && s->tfb < d->nbox && d->box[s->tfb].x + d->box[s->tfb].w > s->ex + w) /* transform qutisi ham */
            d->box[s->tfb].w = s->ex + w - d->box[s->tfb].x > 0 ? s->ex + w - d->box[s->tfb].x : 0;
        if (s->clipb >= 0 && s->clipb < d->nbox && d->box[s->clipb].x + d->box[s->clipb].w > s->ex + w)
            d->box[s->clipb].w = s->ex + w - d->box[s->clipb].x > 0 ? s->ex + w - d->box[s->clipb].x : 0;
    }
    int h = L->y - s->ey;
    resolve_pend(L, idx, s->ex, s->ey, w, h); /* o'z avlodlari */
    for (int i = s->box0; i < d->nbox; i++) d->box[i].oof = 1;
    int cb = 0;
    if (s->pos == CSS_POS_FIXED) cb = -1;
    else
        for (int j = idx - 1; j >= 1; j--)
            if (L->st[j].pos != CSS_POS_STATIC) { cb = j; break; }
    if (L->npend < MAX_PEND) {
        pend_t *p = &L->pend[L->npend++];
        p->box0 = s->box0; p->box1 = d->nbox; p->cb = cb; p->ex = s->ex; p->ey = s->ey; p->w = w; p->h = h;
        memcpy(p->offu, s->offu, 4);
        memcpy(p->off, s->off, sizeof(p->off));
    }
    int *v = s->sv;
    L->x = v[0]; L->y = v[1]; L->lx = v[2]; L->line_start = v[3]; L->line_h = v[4]; L->space = v[5];
    L->last_margin = v[6]; L->width = v[7];
    return 1;
}

typedef struct { int z, i; } zord_t;
static int z_cmp(const void *a, const void *b) {
    const zord_t *x = a, *y = b;
    if (x->z != y->z) return x->z < y->z ? -1 : 1;
    return x->i - y->i;
}

/* Qutilarni bo'yash qatlami bo'yicha barqaror tartiblash (tartib ichida — asl ketma-ketlik). */
static void z_sort(hdoc_t *d) {
    zord_t *o = malloc(sizeof(*o) * (size_t)(d->nbox ? d->nbox : 1));
    hbox_t *nb = malloc(sizeof(*nb) * (size_t)(d->cbox ? d->cbox : 1));
    if (!o || !nb) { free(o); free(nb); return; }
    for (int i = 0; i < d->nbox; i++) o[i] = (zord_t){ d->box[i].z, i };
    qsort(o, (size_t)d->nbox, sizeof(*o), z_cmp);
    int *map = malloc(sizeof(int) * (size_t)(d->nbox ? d->nbox : 1));
    if (!map) { free(o); free(nb); return; }
    for (int i = 0; i < d->nbox; i++) map[o[i].i] = i;
    for (int i = 0; i < d->nbox; i++) {
        nb[i] = d->box[o[i].i];
        if (nb[i].clip >= 0 && nb[i].clip < d->nbox) nb[i].clip = map[nb[i].clip];
        else nb[i].clip = -1;
        if (nb[i].tf >= 0 && nb[i].tf < d->nbox) nb[i].tf = map[nb[i].tf];
        else nb[i].tf = -1;
    }
    free(map);
    free(d->box);
    d->box = nb;
    free(o);
}

/* ---------- CSS ---------- */
static int css_active(const hdoc_t *d) { return (d->css && css_rule_count(d->css) > 0) || d->ninl > 0; }

static int luma(uint32_t c) { return (int)((((c >> 16) & 255) * 299 + ((c >> 8) & 255) * 587 + (c & 255) * 114) / 1000); }

/* Muallif rangini mavzuga moslash: tungi rejimda qora matn o'qilmaydi. */
/* bg — matn ostidagi fon (0 — sahifa foni). Kontrast yetarli bo'lmasa mavzu rangiga yaqinlashtiriladi. */
static uint32_t adapt_fg(uint32_t c, uint32_t bg) {
    if ((c >> 24) < 40) return 0;
    c |= 0xFF000000u;
    if (bg >> 24) {
        int d = luma(c) - luma(bg);
        if (d < 0) d = -d;
        return d >= 70 ? c : color_mix(c, luma(bg) > 128 ? RGB(0, 0, 0) : RGB(255, 255, 255), 170);
    }
    if (theme.dark && luma(c) < 150) return color_mix(c, theme.text, 160);
    if (!theme.dark && luma(c) > 225) return color_mix(c, theme.text, 160);
    return c;
}

static uint32_t adapt_bg(uint32_t c) {
    if ((c >> 24) < 40) return 0;
    if (theme.dark) return luma(c) > 110 ? 0 : c | 0xFF000000u; /* tungi rejimda och fonlar chizilmaydi */
    return c | 0xFF000000u;
}

/* ops daraxtidagi qo'shnilar (layout'dagi kabi avtomatik yopish bilan) */
static int sib_void(int t) { return t == T_BR || t == T_HR || t == T_IMG || t == T_INPUT || t == T_SELECT || t == T_CANVAS || t == T_AUDIO; }

static void sib_build(hdoc_t *d) {
    free(d->sib);
    d->sib = calloc((size_t)d->nops + 1, sizeof(hsib_t));
    if (!d->sib) return;
    enum { MAXD = 256 };
    static int stk[MAXD + 1], last[MAXD + 1];
    int sp = 0;
    stk[0] = -1;
    last[0] = -1;
    for (int i = 0; i < d->nops; i++) {
        const hop_t *o = &d->ops[i];
        d->sib[i].prev = -1;
        if (o->kind == OP_TEXT) {
            if (sp > 0 && o->b > 0) d->sib[stk[sp]].empty = 0;
            continue;
        }
        int t = o->tag;
        if (o->kind == OP_CLOSE) {
            int j = sp;
            while (j > 0 && d->ops[stk[j]].tag != t) j--;
            if (j > 0) sp = j - 1;
            continue;
        }
        if (t == T_LI || t == T_DT || t == T_DD) {
            for (int j = sp; j > 0; j--) {
                int tt = d->ops[stk[j]].tag;
                if (tt == T_UL || tt == T_OL || tt == T_DL) break;
                if (tt == T_LI || tt == T_DT || tt == T_DD) { sp = j - 1; break; }
            }
        } else if (t == T_TD || t == T_TH) {
            for (int j = sp; j > 0; j--) {
                int tt = d->ops[stk[j]].tag;
                if (tt == T_TR || tt == T_TABLE) break;
                if (tt == T_TD || tt == T_TH) { sp = j - 1; break; }
            }
        } else if (t == T_TR) {
            for (int j = sp; j > 0; j--) {
                int tt = d->ops[stk[j]].tag;
                if (tt == T_TABLE) break;
                if (tt == T_TR) { sp = j - 1; break; }
            }
        }
        if (is_block(t) && sp > 0 && d->ops[stk[sp]].tag == T_P) sp--;
        if (sp > 0) d->sib[stk[sp]].empty = 0;
        hsib_t *h = &d->sib[i];
        h->prev = last[sp];
        h->idx = 1;
        h->tidx = 1;
        for (int p = h->prev; p >= 0; p = d->sib[p].prev)
            if (d->ops[p].tag == t) { h->tidx = d->sib[p].tidx + 1; break; }
        if (h->prev >= 0) h->idx = d->sib[h->prev].idx + 1;
        h->empty = 1;
        last[sp] = i;
        if (!sib_void(t) && sp < MAXD) {
            stk[++sp] = i;
            last[sp] = -1;
        }
    }
    /* soni: oxirgisidan orqaga */
    for (int i = d->nops - 1; i >= 0; i--) {
        const hop_t *o = &d->ops[i];
        if (o->kind != OP_OPEN || d->sib[i].cnt) continue;
        /* i — oxirgi qo'shni (hali soni yozilmagan) */
        int cnt = d->sib[i].idx;
        int tc[T_COUNT];
        memset(tc, 0, sizeof(tc));
        for (int p = i; p >= 0; p = d->sib[p].prev) {
            hsib_t *h = &d->sib[p];
            h->cnt = cnt;
            int tg = d->ops[p].tag;
            if (tg >= 0 && tg < T_COUNT) {
                if (!tc[tg]) tc[tg] = h->tidx;
                h->tcnt = tc[tg];
            }
        }
    }
}

static const char *xa_get(const char *xa, const char *name) {
    size_t n = strlen(name);
    for (const char *p = xa; p && *p;) {
        const char *us = strchr(p, '\x1f');
        if (!us) break;
        if ((size_t)(us - p) == n && !strncmp(p, name, n)) return us + 1;
        const char *rs = strchr(us, '\x1e');
        if (!rs) break;
        p = rs + 1;
    }
    return NULL;
}

static int lay_prev(const css_elem_t *self, css_elem_t *out);

/* ops[oi] (OP_OPEN) → selektor elementi */
static void lay_elem(hdoc_t *d, int oi, css_elem_t *e, int need) {
    const hop_t *o = &d->ops[oi];
    *e = (css_elem_t){ .tag = tag_names[o->tag], .id = o->id >= 0 ? d->pool + o->id : NULL, .cls = o->cls >= 0 ? d->pool + o->cls : NULL };
    const char *xa = o->xa >= 0 ? d->pool + o->xa : NULL;
    if (need & CSS_NEED_ATTR) e->attrs = xa;
    if (d->sib && (need & (CSS_NEED_POS | CSS_NEED_PREV | CSS_NEED_STATE))) {
        const hsib_t *h = &d->sib[oi];
        e->idx = h->idx; e->cnt = h->cnt; e->tidx = h->tidx; e->tcnt = h->tcnt;
        e->ctx = d;
        e->ni = oi;
        e->prev = lay_prev;
        if (h->empty) e->st |= CSS_ST_EMPTY;
    }
    if (need & CSS_NEED_STATE) {
        if (o->tag == T_HTML) e->st |= CSS_ST_ROOT;
        if (o->tag == T_A && o->a >= 0) e->st |= CSS_ST_LINK;
        if (IS_FIELD_TAG(o->tag) && o->a >= 0 && o->a < d->nfields) {
            const hfield_t *f = &d->fields[o->a];
            e->st |= CSS_ST_FORM;
            if (HF_IS_CHECK(f->type) && f->checked) e->st |= CSS_ST_CHECKED;
            if (o->a == d->focus_field) e->st |= CSS_ST_FOCUS;
            if (xa_get(xa, "disabled")) e->st |= CSS_ST_DISABLED;
        }
    }
}

static int lay_prev(const css_elem_t *self, css_elem_t *out) {
    hdoc_t *d = (hdoc_t *)self->ctx;
    if (!d || !d->sib || self->ni < 0 || self->ni >= d->nops) return 0;
    int p = d->sib[self->ni].prev;
    if (p < 0) return 0;
    lay_elem(d, p, out, CSS_NEED_ATTR | CSS_NEED_POS | CSS_NEED_PREV | CSS_NEED_STATE);
    return 1;
}

void html_restyle(hdoc_t *d) {
    if (!d) return;
    free(d->ostyle_ok);
    d->ostyle_ok = NULL;
}

/* Element uchun hisoblangan uslub (kesh bilan). chain — st[1..sp] (+ o, agar extra). */
static const css_decl_t *style_of(lay_t *L, const hop_t *o, int extra) {
    hdoc_t *d = L->d;
    if (L->force_cs) return L->force_cs;
    if (!css_active(d)) return NULL;
    int idx = (int)(o - d->ops);
    int need = css_need(d->css);
    if (!d->ostyle_ok) {
        free(d->ostyle);
        d->ostyle = calloc((size_t)d->nops + 1, sizeof(css_decl_t));
        d->ostyle_ok = calloc((size_t)d->nops + 1, 1);
        if (!d->ostyle || !d->ostyle_ok) return NULL;
        if (need & (CSS_NEED_POS | CSS_NEED_PREV | CSS_NEED_STATE)) sib_build(d);
        else { free(d->sib); d->sib = NULL; }
    }
    if (!d->ostyle_ok[idx]) {
        css_elem_t chain[258];
        int n = 0;
        for (int i = 1; i <= L->sp; i++) {
            st_t *t = &L->st[i];
            if (t->anon) continue;
            if (need && t->op >= 0 && t->op < d->nops && d->ops[t->op].kind == OP_OPEN && d->ops[t->op].tag == t->tag &&
                (i == 1 || L->st[i - 1].op != t->op))
                lay_elem(d, t->op, &chain[n++], need);
            else
                chain[n++] = (css_elem_t){ .tag = tag_names[t->tag], .id = t->id >= 0 ? d->pool + t->id : NULL,
                                           .cls = t->cls >= 0 ? d->pool + t->cls : NULL };
        }
        if (extra) lay_elem(d, idx, &chain[n++], need);
        css_compute(d->css, chain, n, o->sty >= 0 ? &d->inl[o->sty] : NULL, &d->ostyle[idx]);
        d->ostyle_ok[idx] = 1;
    }
    return d->ostyle[idx].set || d->ostyle[idx].set2 ? &d->ostyle[idx] : NULL;
}

static void open_tag(lay_t *L, const hop_t *o);
static void layout_text(lay_t *L, const char *t, int n);
static void close_top(lay_t *L);

/* ::before (pe=1) yoki ::after (pe=2): oi — element (stek tepasida) */
static void gen_pe(lay_t *L, int oi, int pe) {
    hdoc_t *d = L->d;
    if (!d->css || L->pe_depth > 0 || oi < 0 || oi >= d->nops) return;
    int need = css_need(d->css);
    css_elem_t chain[258];
    int n = 0;
    for (int i = 1; i <= L->sp; i++) {
        st_t *t = &L->st[i];
        if (t->anon) continue;
        if (t->op >= 0 && t->op < d->nops && d->ops[t->op].kind == OP_OPEN && d->ops[t->op].tag == t->tag &&
            (i == 1 || L->st[i - 1].op != t->op))
            lay_elem(d, t->op, &chain[n++], need);
        else
            chain[n++] = (css_elem_t){ .tag = tag_names[t->tag], .id = t->id >= 0 ? d->pool + t->id : NULL,
                                       .cls = t->cls >= 0 ? d->pool + t->cls : NULL };
    }
    if (!n) return;
    static css_decl_t cs;
    css_compute_pe(d->css, chain, n, pe, &cs);
    if (!(cs.set2 & CP2_CONTENT) || cs.content_none) return;
    if ((cs.set & CP_DISPLAY) && cs.display == CSS_DISP_NONE) return;
    /* attr() qiymatlarini qo'yish */
    char buf[512];
    int bl = 0;
    const char *xa = d->ops[oi].xa >= 0 ? d->pool + d->ops[oi].xa : NULL;
    for (const char *p = cs.content; *p && bl < (int)sizeof(buf) - 1;) {
        if (*p == '\x01') {
            const char *q = strchr(p + 1, '\x01');
            if (!q) break;
            char nm[40];
            int l = (int)(q - p - 1);
            if (l > 39) l = 39;
            memcpy(nm, p + 1, (size_t)l);
            nm[l] = 0;
            const char *v = NULL;
            if (!strcmp(nm, "id")) v = d->ops[oi].id >= 0 ? d->pool + d->ops[oi].id : NULL;
            else if (!strcmp(nm, "class")) v = d->ops[oi].cls >= 0 ? d->pool + d->ops[oi].cls : NULL;
            else v = xa_get(xa, nm);
            for (; v && *v && *v != '\x1e' && bl < (int)sizeof(buf) - 1; v++) buf[bl++] = *v;
            p = q + 1;
        } else buf[bl++] = *p++;
    }
    buf[bl] = 0;
    css_decl_t pcs = cs;
    hop_t f = { OP_OPEN, T_SPAN, -1, 0, 0, -1, -1, -1, -1, -1 };
    int sp0 = L->sp;
    L->force_cs = &pcs;
    L->force_op = oi;
    L->pe_depth++;
    open_tag(L, &f);
    L->force_cs = NULL;
    if (L->sp > sp0) {
        if (bl && !top(L)->hidden) layout_text(L, buf, bl);
        while (L->sp > sp0) close_top(L);
    }
    L->pe_depth--;
}

static int leaf_hidden(lay_t *L, const hop_t *o) {
    const css_decl_t *c = style_of(L, o, 1);
    return c && (((c->set & CP_DISPLAY) && c->display == CSS_DISP_NONE) || ((c->set & CP_VIS) && c->hidden));
}

static void pop_to(lay_t *L, int tag);
static void close_top(lay_t *L);

/* ---------- Flexbox ---------- */
static int is_void_tag(int t) { return t == T_BR || t == T_HR || t == T_IMG || t == T_INPUT || t == T_SELECT || t == T_CANVAS || t == T_AUDIO; }


/* ops[i, end) dagi mazmunning tabiiy (bir qatorli) va eng kichik (eng uzun so'z) kengligi. */
static void flex_measure(lay_t *L, int i, int end, int size0, const css_decl_t *root, int *nat, int *mn) {
    hdoc_t *d = L->d;
    int cur = 0, best = 0, minw = 0;
    int ssz[64], sfn[64], sp = 0, size = size0, font = FONT_REGULAR;
    for (int k = i; k < end && k < d->nops; k++) {
        const hop_t *o = &d->ops[k];
        if (o->kind == OP_TEXT) {
            const char *t = d->pool + o->a;
            int n = o->b, q = 0, space = text_width((font_weight_t)font, size, " ");
            while (q < n) {
                int ws = 0;
                while (q < n && isspace((unsigned char)t[q])) { q++; ws = 1; }
                int e = q;
                while (e < n && !isspace((unsigned char)t[e])) e++;
                if (e > q) {
                    int w = text_width_n((font_weight_t)font, size, t + q, e - q);
                    if (cur > 0 && ws) cur += space;
                    cur += w;
                    if (w > minw) minw = w;
                }
                q = e;
            }
            continue;
        }
        int t = o->tag;
        if (o->kind == OP_OPEN) {
            if (t == T_BR || t == T_HR || (is_block(t) && k > i)) { if (cur > best) best = cur; cur = 0; }
            if ((t == T_IMG || t == T_CANVAS || t == T_AUDIO) && o->a >= 0) {
                himg_t *im = &d->imgs[o->a];
                int w = im->attr_w > 0 ? CSS(im->attr_w) : im->nat_w > 0 ? CSS(im->nat_w) : 0;
                cur += w;
                if (w > minw) minw = w;
            } else if ((t == T_INPUT || t == T_SELECT) && o->a >= 0) {
                hfield_t *f = &d->fields[o->a];
                int w = f->type == HF_HIDDEN ? 0 : HF_IS_CHECK(f->type) ? CSS(22) :
                        (f->type == HF_SUBMIT || f->type == HF_BUTTON) ? text_width(FONT_MEDIUM, html_base_size(), f->value) + CSS(28)
                                                                     : CSS(180);
                cur += w + CSS(6);
                if (w > minw) minw = w;
            } else if (!is_void_tag(t) && sp < 64) {
                ssz[sp] = size; sfn[sp] = font; sp++;
                switch (t) {
                case T_H1: size = CSS(27); font = FONT_SEMIBOLD; break;
                case T_H2: size = CSS(22); font = FONT_SEMIBOLD; break;
                case T_H3: size = CSS(19); font = FONT_SEMIBOLD; break;
                case T_H4: case T_H5: case T_H6: size = CSS(17); font = FONT_SEMIBOLD; break;
                case T_B: case T_STRONG: case T_TH: case T_BUTTON: font = FONT_SEMIBOLD; break;
                case T_SMALL: size = size * 82 / 100; break;
                }
                if (t == T_BUTTON) cur += CSS(28);
                if (k == i && root) { /* elementning o'z shrifti */
                    if (root->set & CP_FSIZE) size = root->fsize_unit == CSS_FS_PX ? CSS(root->fsize) : (int)(ssz[sp - 1] * root->fsize);
                    if (size < CSS(8)) size = CSS(8);
                    if (root->set & CP_WEIGHT) font = root->bold ? FONT_SEMIBOLD : FONT_REGULAR;
                }
            }
        } else {
            if (sp > 0) { sp--; size = ssz[sp]; font = sfn[sp]; }
            if (is_block(t)) { if (cur > best) best = cur; cur = 0; }
        }
    }
    if (cur > best) best = cur;
    *nat = best;
    *mn = minw;
}

typedef struct { int op, end, anon; } fchild_t;

static int in_stack(lay_t *L, int tag) {
    for (int i = L->sp; i > 0; i--)
        if (L->st[i].tag == tag) return 1;
    return 0;
}

/* ops[ci] da ochilgan konteynerning bevosita bolalari (open_tag'dagi avtomatik yopish qoidalari bilan). */
static int flex_children(lay_t *L, int ci, fchild_t *ch, int max) {
    hdoc_t *d = L->d;
    int stk[256], sp = 0, n = 0;
    int lim = ci + 1 + 50000 < d->nops ? ci + 1 + 50000 : d->nops; /* yopilmagan konteyner — kvadratik vaqt bo'lmasin */
    for (int k = ci + 1; k < lim; k++) {
        const hop_t *o = &d->ops[k];
        if (o->kind == OP_TEXT) {
            if (sp == 0 && !blank_text(d->pool + o->a, o->b)) {
                if (n > 0 && ch[n - 1].anon && ch[n - 1].end == k) ch[n - 1].end = k + 1;
                else if (n < max) ch[n++] = (fchild_t){ k, k + 1, 1 };
            }
            continue;
        }
        int t = o->tag;
        if (o->kind == OP_OPEN) {
            int was = sp;
            if (t == T_LI || t == T_DT || t == T_DD) {
                for (int j = sp - 1; j >= 0; j--) {
                    if (stk[j] == T_UL || stk[j] == T_OL || stk[j] == T_DL) break;
                    if (stk[j] == T_LI || stk[j] == T_DT || stk[j] == T_DD) { sp = j; break; }
                }
            } else if (t == T_TD || t == T_TH || t == T_TR) {
                for (int j = sp - 1; j >= 0; j--) {
                    if (stk[j] == T_TABLE || (t != T_TR && stk[j] == T_TR)) break;
                    if (stk[j] == t || (t != T_TR && (stk[j] == T_TD || stk[j] == T_TH))) { sp = j; break; }
                }
            }
            if (is_block(t) && sp > 0 && stk[sp - 1] == T_P) sp--;
            if (was > 0 && sp == 0 && n > 0) ch[n - 1].end = k;
            if (sp == 0) {
                if (t == T_BR || t == T_HR) continue;
                if (n < max) ch[n++] = (fchild_t){ k, k + 1, 0 };
            }
            if (!is_void_tag(t) && sp < 256) stk[sp++] = t;
            continue;
        }
        int j = sp - 1;
        while (j >= 0 && stk[j] != t) j--;
        if (j < 0) {
            if (t == d->ops[ci].tag || in_stack(L, t)) break; /* konteyner (yoki ajdod) yopildi */
            continue;
        }
        sp = j;
        if (sp == 0 && n > 0) ch[n - 1].end = k + 1;
    }
    return n;
}

static int css_len(int unit, int v, int avail) {
    return unit == CSS_LEN_PCT ? (int)((long long)avail * v / 100) : CSS(v);
}

/* Bitta flex qatoridagi [a, b) elementlarning kengligi va x o'rni. */
static void flex_line(flex_t *f, int a, int b, const int *basis, const int *minw, const float *grow, int avail) {
    int cnt = b - a, sum = f->gap_c * (cnt - 1);
    float gs = 0;
    for (int k = a; k < b; k++) { f->w[k] = basis[k]; sum += basis[k]; gs += grow[k]; }
    int free = avail - sum;
    if (free > 0 && gs > 0) {
        int given = 0, lastg = -1;
        for (int k = a; k < b; k++)
            if (grow[k] > 0) { int add = (int)(free * grow[k] / gs); f->w[k] += add; given += add; lastg = k; }
        if (lastg >= 0) f->w[lastg] += free - given;
    } else if (free < 0) {
        int shrinkable = 0;
        for (int k = a; k < b; k++) shrinkable += basis[k] > minw[k] ? basis[k] - minw[k] : 0;
        if (shrinkable > 0) {
            int take = -free < shrinkable ? -free : shrinkable;
            for (int k = a; k < b; k++)
                if (basis[k] > minw[k]) f->w[k] -= (int)((long long)take * (basis[k] - minw[k]) / shrinkable);
        }
    }
    /* min-width: auto — element o'z min-content kengligidan torayib ketmaydi (flex: 1 da basis 0 bo'lsa ham);
     * yetishmagan joy boshqa kengroq elementlardan olinadi */
    int need = 0, spare = 0;
    for (int k = a; k < b; k++) {
        if (f->w[k] < minw[k]) need += minw[k] - f->w[k];
        else spare += f->w[k] - minw[k];
    }
    if (need > 0 && spare > 0) {
        int take = need < spare ? need : spare, sp0 = spare;
        for (int k = a; k < b; k++) {
            if (f->w[k] < minw[k]) f->w[k] = minw[k];
            else f->w[k] -= (int)((long long)take * (f->w[k] - minw[k]) / sp0);
        }
    }
    int used = f->gap_c * (cnt - 1);
    for (int k = a; k < b; k++) { if (f->w[k] < CSS(4)) f->w[k] = CSS(4); used += f->w[k]; }
    free = avail - used;
    if (free < 0) free = 0;
    int x = 0, between = f->gap_c;
    switch (f->justify) {
    case CSS_JC_CENTER: x = free / 2; break;
    case CSS_JC_END: x = free; break;
    case CSS_JC_BETWEEN: if (cnt > 1) between += free / (cnt - 1); else x = 0; break;
    case CSS_JC_AROUND: x = free / cnt / 2; between += free / cnt; break;
    case CSS_JC_EVENLY: x = free / (cnt + 1); between += free / (cnt + 1); break;
    }
    for (int k = a; k < b; k++) { f->x[k] = x; x += f->w[k] + between; }
}

/* Konteyner ochildi (apply_box'dan keyin): bolalarni o'lchab, reja tuzadi. */
static void flex_plan(lay_t *L, st_t *s, const hop_t *o, const css_decl_t *cs) {
    if (L->nflex >= FLEX_DEPTH) return;
    hdoc_t *d = L->d;
    static fchild_t ch[FLEX_ITEMS];
    int nc = flex_children(L, (int)(o - d->ops), ch, FLEX_ITEMS);
    flex_t *f = &L->flex[L->nflex];
    memset(f, 0, sizeof(*f));
    f->dir = (cs->set & CP_FDIR) ? cs->fdir : 0;
    f->justify = (cs->set & CP_JUSTIFY) ? cs->justify : CSS_JC_START;
    f->align = (cs->set & CP_ALIGNI) ? cs->aligni : CSS_AI_STRETCH;
    f->gap_c = (cs->set & CP_GAP) ? CSS(cs->gap_c) : 0;
    f->gap_r = (cs->set & CP_GAP) ? CSS(cs->gap_r) : 0;
    f->cont_lx = L->lx;
    f->cont_w = L->width - L->lx;
    int avail = f->cont_w > 1 ? f->cont_w : 1;
    int basis[FLEX_ITEMS], minw[FLEX_ITEMS], nat[FLEX_ITEMS], expl[FLEX_ITEMS];
    float grow[FLEX_ITEMS];
    int m = 0;
    for (int i = 0; i < nc && m < FLEX_ITEMS; i++) {
        const hop_t *co = &d->ops[ch[i].op];
        const css_decl_t *ccs = NULL;
        if (!ch[i].anon) {
            if (!is_void_tag(co->tag) && (co->b & F_HIDDEN)) continue;
            ccs = style_of(L, co, 1);
            if (ccs && (((ccs->set & CP_DISPLAY) && ccs->display == CSS_DISP_NONE) || ((ccs->set & CP_VIS) && ccs->hidden)))
                continue;
        }
        int nw, mn;
        flex_measure(L, ch[i].op, ch[i].end, s->size, ccs, &nw, &mn);
        int extra = 0;
        if (ccs && (ccs->set & CP_DISPLAY) && ccs->display == CSS_DISP_FLEX && !((ccs->set & CP_FDIR) && ccs->fdir) &&
            (ccs->set & CP_GAP) && ccs->gap_c > 0) {
            /* ichki flex qatori: bolalar orasidagi gap ham kenglikka kiradi */
            static fchild_t sub[FLEX_ITEMS];
            int ns = flex_children(L, ch[i].op, sub, FLEX_ITEMS);
            if (ns > 1) nw += CSS(ccs->gap_c) * (ns - 1);
        }
        if (ccs) {
            extra = CSS(ccs->pad[1] + ccs->pad[3] + ccs->bw[1] + ccs->bw[3]);
            if (!(ccs->set & CP_PAD) && (ccs->set & CP_BG) && adapt_bg(ccs->bg)) extra += CSS(16);
        }
        nw += extra + CSS(1);
        mn += extra;
        int b = nw, ex = 0;
        float g = 0;
        if (ccs && (ccs->set & CP_GROW)) g = ccs->grow;
        if (ccs && (ccs->set & CP_BASIS) && ccs->basis_unit != CSS_LEN_AUTO) { b = css_len(ccs->basis_unit, ccs->basis, avail); ex = 1; }
        else if (ccs && (ccs->set & CP_WIDTH) && ccs->width_unit != CSS_LEN_AUTO) { b = css_len(ccs->width_unit, ccs->width, avail); ex = 1; }
        if (ccs && (ccs->set & CP_MAXW) && ccs->maxw > 0 && b > CSS(ccs->maxw)) b = CSS(ccs->maxw);
        if (b > avail) b = avail;
        if (mn > avail) mn = avail;
        if (ex && mn > b && (ccs->set & CP_WIDTH)) mn = b; /* aniq kenglik — so'z bo'linadi */
        basis[m] = b; minw[m] = mn; grow[m] = g; nat[m] = nw > avail ? avail : nw; expl[m] = ex;
        m++;
    }
    f->n = m;
    if (f->dir == 1) {
        for (int k = 0; k < m; k++) {
            int w = expl[k] ? basis[k] : f->align == CSS_AI_STRETCH ? avail : nat[k];
            if (w > avail) w = avail;
            f->w[k] = w;
            f->x[k] = f->align == CSS_AI_CENTER ? (avail - w) / 2 : f->align == CSS_AI_END ? avail - w : 0;
            f->line[k] = k;
        }
    } else {
        /* telefon ekrani tor: elementlar eng kichik kengligida ham sig'masa, keyingi qatorga o'tkaziladi */
        int summin = f->gap_c * (m > 0 ? m - 1 : 0);
        for (int k = 0; k < m; k++) summin += minw[k];
        int wrap = ((cs->set & CP_FWRAP) && cs->fwrap) || summin > avail;
        int start = 0, used = 0, line = 0;
        for (int k = 0; k < m; k++) {
            int need = basis[k] > minw[k] ? basis[k] : minw[k];
            if (k > start && wrap && used + f->gap_c + need > avail) {
                flex_line(f, start, k, basis, minw, grow, avail);
                start = k;
                used = 0;
                line++;
            }
            used += (k > start ? f->gap_c : 0) + need;
            f->line[k] = line;
        }
        if (m > start) flex_line(f, start, m, basis, minw, grow, avail);
    }
    f->line_y = f->max_bottom = L->y;
    f->cur_line = -1;
    s->flex = ++L->nflex;
}

/* Grid konteyner ochildi: ustunlar kengligini hisoblab, har bolaga ustun (x, kenglik) va qator beradi.
 * Joylashtirishning qolgani flex bilan umumiy (flex_item_begin / flex_end_line). */
static void grid_plan(lay_t *L, st_t *s, const hop_t *o, const css_decl_t *cs) {
    if (L->nflex >= FLEX_DEPTH) return;
    hdoc_t *d = L->d;
    static fchild_t ch[FLEX_ITEMS];
    int nc = flex_children(L, (int)(o - d->ops), ch, FLEX_ITEMS);
    flex_t *f = &L->flex[L->nflex];
    memset(f, 0, sizeof(*f));
    f->dir = 0;
    f->justify = CSS_JC_START;
    f->align = (cs->set & CP_ALIGNI) ? cs->aligni : CSS_AI_STRETCH;
    f->gap_c = (cs->set & CP_GAP) ? CSS(cs->gap_c) : 0;
    f->gap_r = (cs->set & CP_GAP) ? CSS(cs->gap_r) : 0;
    f->cont_lx = L->lx;
    f->cont_w = L->width - L->lx;
    int avail = f->cont_w > 1 ? f->cont_w : 1, gap = f->gap_c;
    /* ustunlar */
    int ncol = 1;
    uint8_t tu[CSS_MAX_TRACKS];
    int tv[CSS_MAX_TRACKS], tmin[CSS_MAX_TRACKS];
    tu[0] = CSS_TR_AUTO; tv[0] = 0; tmin[0] = 0;
    if ((cs->set2 & CP2_GRIDCOLS) && cs->ntrack > 0) {
        if (cs->autofill) {
            int mn = CSS(cs->trk_min[0]);
            if (mn < 1) mn = 1;
            ncol = (avail + gap) / (mn + gap);
            if (ncol < 1) ncol = 1;
            if (ncol > CSS_MAX_TRACKS) ncol = CSS_MAX_TRACKS;
            for (int c = 0; c < ncol; c++) { tu[c] = cs->trk_unit[0]; tv[c] = cs->trk_v[0]; tmin[c] = mn; }
            if (tu[0] == CSS_TR_PX) for (int c = 0; c < ncol; c++) tu[c] = CSS_TR_FR, tv[c] = 100; /* qolgan joy taqsimlanadi */
        } else {
            ncol = cs->ntrack > CSS_MAX_TRACKS ? CSS_MAX_TRACKS : cs->ntrack;
            for (int c = 0; c < ncol; c++) { tu[c] = cs->trk_unit[c]; tv[c] = cs->trk_v[c]; tmin[c] = CSS(cs->trk_min[c]); }
        }
    }
    /* grid-template-areas ustunlari ko'p bo'lsa — qo'shimcha auto ustunlar */
    int has_areas = (cs->set2 & CP2_AREAS) && cs->narea > 0;
    if (has_areas && cs->acols > ncol && !((cs->set2 & CP2_GRIDCOLS) && cs->autofill)) {
        for (int c = ncol; c < cs->acols && c < CSS_MAX_TRACKS; c++) { tu[c] = CSS_TR_AUTO; tv[c] = 0; tmin[c] = 0; }
        ncol = cs->acols > CSS_MAX_TRACKS ? CSS_MAX_TRACKS : cs->acols;
    }
    int nexp_rows = (cs->set2 & CP2_GRIDROWS) ? cs->nrtrack : 0;
    if (has_areas && cs->arows > nexp_rows) nexp_rows = cs->arows;
    /* bolalar: o'lchash va aniq joylar */
    int col[FLEX_ITEMS], span[FLEX_ITEMS], row[FLEX_ITEMS], rsp[FLEX_ITEMS], nat[FLEX_ITEMS], mnw[FLEX_ITEMS];
    int m = 0;
    for (int i = 0; i < nc && m < FLEX_ITEMS; i++) {
        const hop_t *co = &d->ops[ch[i].op];
        const css_decl_t *ccs = NULL;
        if (!ch[i].anon) {
            if (!is_void_tag(co->tag) && (co->b & F_HIDDEN)) continue;
            ccs = style_of(L, co, 1);
            if (ccs && (((ccs->set & CP_DISPLAY) && ccs->display == CSS_DISP_NONE) || ((ccs->set & CP_VIS) && ccs->hidden)))
                continue;
        }
        int nw, mn;
        flex_measure(L, ch[i].op, ch[i].end, s->size, ccs, &nw, &mn);
        if (ccs) {
            int extra = CSS(ccs->pad[1] + ccs->pad[3] + ccs->bw[1] + ccs->bw[3]);
            if (!(ccs->set & CP_PAD) && (ccs->set & CP_BG) && adapt_bg(ccs->bg)) extra += CSS(16);
            nw += extra;
            mn += extra;
        }
        nat[m] = nw + CSS(1);
        mnw[m] = mn;
        int sp = 1, st = -1, rs = 1, rst = -1;
        if (ccs && (ccs->set2 & CP2_GRIDAREA) && ccs->garea && has_areas) {
            for (int a = 0; a < cs->narea; a++)
                if (cs->area[a].h == ccs->garea) {
                    st = cs->area[a].c0; sp = cs->area[a].c1 - cs->area[a].c0 + 1;
                    rst = cs->area[a].r0; rs = cs->area[a].r1 - cs->area[a].r0 + 1;
                    break;
                }
        } else {
            if (ccs && (ccs->set2 & CP2_GRIDCOL)) {
                if (ccs->gc_span) sp = ccs->gc_span;
                if (ccs->gc_start) st = ccs->gc_start > 0 ? ccs->gc_start - 1 : ncol + 1 + ccs->gc_start;
                if (ccs->gc_end) {
                    int e = ccs->gc_end > 0 ? ccs->gc_end - 1 : ncol + 1 + ccs->gc_end;
                    if (st >= 0 && e > st) sp = e - st;
                    else if (st < 0 && e > 0 && !ccs->gc_span) { sp = 1; st = e - 1; }
                }
            }
            if (ccs && (ccs->set2 & CP2_GRIDROW)) {
                if (ccs->gr_span) rs = ccs->gr_span;
                if (ccs->gr_start) rst = ccs->gr_start > 0 ? ccs->gr_start - 1 : (nexp_rows ? nexp_rows + 1 + ccs->gr_start : -1);
                if (ccs->gr_end) {
                    int e = ccs->gr_end > 0 ? ccs->gr_end - 1 : (nexp_rows ? nexp_rows + 1 + ccs->gr_end : -1);
                    if (rst >= 0 && e > rst) rs = e - rst;
                    else if (rst < 0 && e > 0 && !ccs->gr_span) { rs = 1; rst = e - 1; }
                }
            }
        }
        if (sp > ncol) sp = ncol;
        if (sp < 1) sp = 1;
        if (st > ncol - sp) st = ncol - sp;
        if (rs < 1) rs = 1;
        if (rs > CSS_MAX_ROWS) rs = CSS_MAX_ROWS;
        if (rst >= GRID_ROWS - rs) rst = GRID_ROWS - rs;
        col[m] = st; span[m] = sp; row[m] = rst; rsp[m] = rs;
        m++;
    }
    /* joylashtirish (CSS auto-placement, siyrak): avval aniq qatorlilar, keyin qolganlari tartib bilan */
    static uint16_t occ[GRID_ROWS];
    memset(occ, 0, sizeof(occ));
    int maxrow = 0;
    for (int pass = 0; pass < 2; pass++) {
        int cr = 0, cc = 0;
        for (int k = 0; k < m; k++) {
            if ((row[k] >= 0) != (pass == 0)) continue;
            uint16_t mask = (uint16_t)(((1u << span[k]) - 1) << (col[k] >= 0 ? col[k] : 0));
            int r = row[k], c = col[k];
            if (pass == 0) {
                if (c < 0) { /* qatorda bo'sh joy */
                    c = 0;
                    for (int t = 0; t + span[k] <= ncol; t++) {
                        uint16_t mk = (uint16_t)(((1u << span[k]) - 1) << t);
                        int ok = 1;
                        for (int q = r; q < r + rsp[k] && ok; q++) if (occ[q] & mk) ok = 0;
                        if (ok) { c = t; break; }
                    }
                }
            } else if (c >= 0) { /* faqat ustun aniq */
                if (c < cc) cr++;
                for (r = cr; r < GRID_ROWS - rsp[k]; r++) {
                    int ok = 1;
                    for (int q = r; q < r + rsp[k] && ok; q++) if (occ[q] & mask) ok = 0;
                    if (ok) break;
                }
                cr = r; cc = c + span[k];
            } else { /* to'liq avtomatik: kursordan keyingi birinchi bo'sh joy */
                r = cr; c = cc;
                for (;; ) {
                    if (c + span[k] > ncol) { r++; c = 0; }
                    if (r >= GRID_ROWS - rsp[k]) { r = GRID_ROWS - rsp[k]; c = 0; break; }
                    uint16_t mk = (uint16_t)(((1u << span[k]) - 1) << c);
                    int ok = 1;
                    for (int q = r; q < r + rsp[k] && ok; q++) if (occ[q] & mk) ok = 0;
                    if (ok) break;
                    c++;
                }
                cr = r; cc = c + span[k];
            }
            if (r < 0) r = 0;
            row[k] = r; col[k] = c;
            mask = (uint16_t)(((1u << span[k]) - 1) << c);
            for (int q = r; q < r + rsp[k] && q < GRID_ROWS; q++) occ[q] |= mask;
            if (r + rsp[k] > maxrow) maxrow = r + rsp[k];
        }
    }
    /* qator o'lchamlari */
    int nrows = maxrow > nexp_rows ? maxrow : nexp_rows;
    if (nrows > GRID_ROWS) nrows = GRID_ROWS;
    f->grid = 1;
    f->nrows = nrows;
    for (int r = 0; r < nrows; r++) {
        int u = CSS_TR_AUTO, v = 0, mn = 0;
        if ((cs->set2 & CP2_GRIDROWS) && r < cs->nrtrack) { u = cs->rtrk_unit[r]; v = cs->rtrk_v[r]; mn = cs->rtrk_min[r]; }
        else if (cs->set2 & CP2_AUTOROWS) { u = cs->rauto_unit; v = cs->rauto_v; mn = cs->rauto_min; }
        f->rfix[r] = u == CSS_TR_PX ? CSS(v) : -1;
        f->rmin[r] = mn > 0 ? CSS(mn) : 0;
    }
    /* ustun kengliklari */
    int w[CSS_MAX_TRACKS], fixed = gap * (ncol - 1), frsum = 0, autosum = 0, nauto = 0;
    for (int c = 0; c < ncol; c++) {
        w[c] = 0;
        switch (tu[c]) {
        case CSS_TR_PX: w[c] = CSS(tv[c]); break;
        case CSS_TR_PCT: w[c] = avail * tv[c] / 100; break;
        case CSS_TR_FR: frsum += tv[c]; break;
        default:
            for (int k = 0; k < m; k++)
                if (col[k] == c && span[k] == 1 && nat[k] > w[c]) w[c] = nat[k];
            if (w[c] < tmin[c]) w[c] = tmin[c];
            autosum += w[c];
            nauto++;
        }
        if (tu[c] != CSS_TR_FR) fixed += w[c];
    }
    int free_ = avail - fixed;
    if (frsum > 0) {
        for (int c = 0; c < ncol; c++)
            if (tu[c] == CSS_TR_FR) {
                w[c] = free_ > 0 ? (int)((long)free_ * tv[c] / frsum) : 0;
                if (w[c] < tmin[c]) w[c] = tmin[c];
            }
    } else if (nauto > 0 && free_ > 0) {
        for (int c = 0; c < ncol; c++)
            if (tu[c] == CSS_TR_AUTO) w[c] += free_ / nauto;
    } else if (nauto > 0 && free_ < 0 && autosum > 0) { /* sig'masa auto ustunlar torayadi */
        int target = autosum + free_;
        if (target < 0) target = 0;
        for (int c = 0; c < ncol; c++)
            if (tu[c] == CSS_TR_AUTO) {
                int mn = 0;
                for (int k = 0; k < m; k++)
                    if (col[k] == c && span[k] == 1 && mnw[k] > mn) mn = mnw[k];
                int nwc = (int)((long)w[c] * target / autosum);
                w[c] = nwc > mn ? nwc : (mn < w[c] ? mn : w[c]);
            }
    }
    int x[CSS_MAX_TRACKS + 1];
    x[0] = 0;
    for (int c = 0; c < ncol; c++) x[c + 1] = x[c] + w[c] + gap;
    for (int k = 0; k < m; k++) {
        int c0 = col[k], c1 = col[k] + span[k] - 1;
        f->x[k] = x[c0];
        f->w[k] = x[c1] + w[c1] - x[c0];
        if (f->w[k] < 1) f->w[k] = 1;
        f->line[k] = row[k];
        f->rspan[k] = rsp[k];
    }
    f->n = m;
    f->line_y = f->max_bottom = L->y;
    f->cur_line = -1;
    s->flex = ++L->nflex;
}

/* Flex qatori tugadi: elementlarni vertikal tekislash (align-items) va fonlarni cho'zish. */
static void flex_end_line(lay_t *L, flex_t *f) {
    if (f->cur_line < 0 || f->line_first < 0) return;
    int line_h = 0;
    for (int k = f->line_first; k <= f->line_last; k++)
        if (f->bottom[k] - f->line_y > line_h) line_h = f->bottom[k] - f->line_y;
    for (int k = f->line_first; k <= f->line_last; k++) {
        int h = f->bottom[k] - f->line_y, dy = 0;
        if (f->align == CSS_AI_CENTER) dy = (line_h - h) / 2;
        else if (f->align == CSS_AI_END) dy = line_h - h;
        if (dy > 0)
            for (int i = f->box0[k]; i < f->box1[k] && i < L->d->nbox; i++) L->d->box[i].y += dy;
        if (f->align == CSS_AI_STRETCH && f->bgbox[k] >= 0 && f->bgbox[k] < L->d->nbox) L->d->box[f->bgbox[k]].h = line_h;
    }
}

/* Element flex konteyner ichida ochildi: o'z ustuniga joylanadi. */
static void flex_item_begin(lay_t *L, st_t *s) {
    st_t *par = &L->st[L->sp - 1];
    flex_t *f = &L->flex[par->flex - 1];
    finish_line(L);
    int k = f->next < f->n ? f->next : -1;
    f->next++;
    if (f->grid && k >= 0) {
        L->y = f->line_y; /* katakka keyin suriladi */
    } else if (f->dir == 1 || k < 0) {
        L->y = f->placed ? f->max_bottom + (k >= 0 ? f->gap_r : 0) : f->line_y;
        if (!f->grid) f->line_y = L->y;
    } else {
        if (f->line[k] != f->cur_line) {
            if (f->cur_line >= 0) {
                flex_end_line(L, f);
                f->line_y = f->max_bottom + f->gap_r;
            }
            f->cur_line = f->line[k];
            f->line_first = k;
        }
        f->line_last = k;
        L->y = f->line_y;
    }
    f->placed++;
    int left = f->cont_lx + (k >= 0 ? f->x[k] : 0), w = k >= 0 ? f->w[k] : f->cont_w;
    s->fitem = k >= 0 ? k + 1 : -1;
    s->block = 1;
    s->fwr = L->width - (left + w);
    L->width = left + w;
    s->indent = left;
    L->lx = L->x = left;
    L->line_start = L->d->nbox;
    L->line_h = line_height(s->size);
    L->last_margin = 0;
    L->space = 0;
    if (k >= 0) { f->box0[k] = L->d->nbox; f->bgbox[k] = -1; f->bottom[k] = L->y; }
}

/* Flex element yopilmoqda (close_top ichida, deco'dan keyin). */
static void flex_item_end(lay_t *L, st_t *s) {
    finish_line(L);
    st_t *par = &L->st[L->sp - 1];
    flex_t *f = &L->flex[par->flex - 1];
    int k = s->fitem - 1, bottom = L->y;
    if (bottom > f->max_bottom) f->max_bottom = bottom;
    if (k >= 0) {
        f->bottom[k] = bottom;
        f->box1[k] = L->d->nbox;
        f->bgbox[k] = s->bg_box;
    }
    L->width += s->fwr;
    if (L->sp > 0) L->sp--;
    L->y = f->dir == 1 || k < 0 ? bottom : f->line_y;
    L->lx = L->x = top(L)->indent;
    L->line_start = L->d->nbox;
    L->line_h = line_height(top(L)->size);
    L->last_margin = 0;
    L->space = 0;
}

/* Flex konteyner yopilmoqda: oxirgi qatorni tekislab, y'ni eng pastki elementga qo'yadi. */
/* Grid yopilmoqda: qator balandliklari (mazmun, aniq px, minmax), elementlarni qatoriga surish va cho'zish. */
static void grid_finish(lay_t *L, flex_t *f) {
    hdoc_t *d = L->d;
    int nr = f->nrows, h[GRID_ROWS];
    for (int r = 0; r < nr; r++) h[r] = f->rfix[r] >= 0 ? f->rfix[r] : f->rmin[r];
    /* bitta qatorli elementlar, keyin bir necha qatorni egallaganlar (yetmasa oxirgi auto qatorga) */
    for (int pass = 0; pass < 2; pass++)
        for (int k = 0; k < f->n && k < f->placed; k++) {
            int r0 = f->line[k], sp = f->rspan[k], ih = f->bottom[k] - f->line_y;
            if (r0 < 0 || r0 >= nr || (sp == 1) != (pass == 0)) continue;
            if (r0 + sp > nr) sp = nr - r0;
            int have = f->gap_r * (sp - 1), last = -1;
            for (int r = r0; r < r0 + sp; r++) {
                have += h[r];
                if (f->rfix[r] < 0) last = r;
            }
            if (ih > have && last >= 0) h[last] += ih - have;
        }
    int y[GRID_ROWS + 1];
    y[0] = f->line_y;
    for (int r = 0; r < nr; r++) y[r + 1] = y[r] + h[r] + (r + 1 < nr ? f->gap_r : 0);
    for (int k = 0; k < f->n && k < f->placed; k++) {
        int r0 = f->line[k], sp = f->rspan[k];
        if (r0 < 0 || r0 >= nr) continue;
        if (r0 + sp > nr) sp = nr - r0;
        int cell_h = y[r0 + sp] - y[r0] - (r0 + sp < nr ? f->gap_r : 0), ih = f->bottom[k] - f->line_y;
        int dy = y[r0] - f->line_y;
        if (f->align == CSS_AI_CENTER) dy += (cell_h - ih) / 2;
        else if (f->align == CSS_AI_END) dy += cell_h - ih;
        if (dy)
            for (int i = f->box0[k]; i < f->box1[k] && i < d->nbox; i++)
                if (!d->box[i].fixed) d->box[i].y += dy;
        if (f->align == CSS_AI_STRETCH && f->bgbox[k] >= 0 && f->bgbox[k] < d->nbox) d->box[f->bgbox[k]].h = cell_h;
    }
    f->max_bottom = y[nr]; /* aniq qator balandligidan oshgan mazmun keyingi oqimga ta'sir qilmaydi */
}

static void flex_close(lay_t *L, st_t *s) {
    flex_t *f = &L->flex[s->flex - 1];
    if (f->grid) grid_finish(L, f);
    else if (f->dir == 0) flex_end_line(L, f);
    if (f->placed) L->y = f->max_bottom;
    L->x = L->lx;
    L->line_start = L->d->nbox;
    if (L->nflex == s->flex) L->nflex--;
    s->flex = 0;
}

/* Flex konteyner ichidagi yalang'och matn yoki rasm — anonim element. */
static void flex_anon_begin(lay_t *L) {
    push(L, T_SPAN);
    st_t *s = top(L);
    s->anon = 1;
    flex_item_begin(L, s);
}

/* CSS blok qutisi: max-width (+ margin: auto), chegara, padding va fon. */
static void apply_box(lay_t *L, st_t *s, const css_decl_t *cs, int t) {
    uint32_t bg = (cs->set & CP_BG) ? adapt_bg(cs->bg) : 0;
    int root = t == T_BODY || t == T_HTML;
    if (bg && root) { L->d->bg = bg; bg = 0; }
    /* width: oddiy oqimdagi blok (flex/grid elementi va absolute o'z kengligini oladi) */
    int wset = (cs->set & CP_WIDTH) && cs->width_unit != CSS_LEN_AUTO && !s->fitem && s->block &&
               s->pos != CSS_POS_ABSOLUTE && s->pos != CSS_POS_FIXED && t != T_TD && t != T_TH && t != T_TR &&
               !root;
    int any = (cs->set & (CP_PAD | CP_BORDER | CP_MAXW)) || wset;
    if (!bg && !any) return;
    /* max-width / width: o'ng tomondan toraytirish, margin: auto bo'lsa — markazlash */
    int mw = (cs->set & CP_MAXW) && cs->maxw > 0 ? CSS(cs->maxw) : 0;
    if (wset) {
        int avail = L->width - L->lx;
        int w = cs->width_unit == CSS_LEN_PCT ? avail * cs->width / 100 : CSS(cs->width);
        if (!((cs->set2 & CP2_BOXSIZING) && cs->bsz)) { /* content-box: padding va chegara qo'shiladi */
            for (int i = 1; i <= 3; i += 2) {
                int b = cs->bw[i] ? CSS(cs->bw[i]) : 0;
                if (cs->bw[i] && b < 1) b = 1;
                w += b + ((cs->set & CP_PAD) ? CSS(cs->pad[i]) : 0);
            }
        }
        if (w < 1) w = 1;
        if (!mw || w < mw) mw = w;
    }
    if (mw > 0) {
        int avail = L->width - L->lx;
        if (mw < avail) {
            int extra = avail - mw, left = cs->mauto ? extra / 2 : 0;
            s->indent += left;
            L->width -= extra - left;
            s->wrestore += extra - left;
            L->lx = L->x = s->indent;
        }
    }
    int bw[4], pad[4], has_border = 0;
    for (int i = 0; i < 4; i++) {
        bw[i] = cs->bw[i] ? CSS(cs->bw[i]) : 0;
        if (cs->bw[i] && bw[i] < 1) bw[i] = 1;
        has_border |= bw[i];
        pad[i] = CSS(cs->pad[i]);
    }
    if (!(cs->set & CP_PAD) && !(cs->set2 & CP2_HEIGHT) && bg) { /* fonli blok: matn chetga yopishmasin */
        pad[0] = pad[2] = CSS(6);
        pad[1] = pad[3] = CSS(8);
    }
    int has_grad = (cs->set2 & CP2_GRAD) && cs->grad.kind, has_shadow = (cs->set2 & CP2_SHADOW) && (cs->shadow.color >> 24);
    if ((bg || has_border || has_grad || has_shadow) && !root) {
        hbox_t *b = add_box(L, HB_RECT);
        if (b) {
            b->x = L->lx; b->y = L->y; b->w = L->width - L->lx; b->h = 0; b->color = bg;
            if (has_grad || has_shadow) {
                hdoc_t *dd = L->d;
                GROW(dd->decos, dd->ndeco, dd->cdeco);
                hdeco_t *dc = &dd->decos[dd->ndeco];
                memset(dc, 0, sizeof(*dc));
                if (has_grad) dc->grad = cs->grad;
                if (has_shadow) {
                    dc->sx = CSS(cs->shadow.x); dc->sy = CSS(cs->shadow.y);
                    dc->blur = CSS(cs->shadow.blur); dc->spread = CSS(cs->shadow.spread);
                    dc->scolor = cs->shadow.color;
                }
                b->deco = ++dd->ndeco;
            }
            uint32_t bc = (cs->bcolor >> 24) ? cs->bcolor | 0xFF000000u : s->color;
            if (theme.dark && luma(bc) > 150) bc = color_mix(bc, theme.divider, 200); /* och chiziqlar xira */
            b->bcolor = bc;
            for (int i = 0; i < 4; i++) b->bw[i] = (uint8_t)(bw[i] > 255 ? 255 : bw[i]);
            b->radius = (cs->set & CP_RADIUS) ? CSS(cs->radius) : 0;
            s->bg_box = L->d->nbox - 1;
        }
    }
    s->bg_y0 = L->y;
    s->deco = 1;
    L->y += bw[0] + pad[0];
    s->indent += bw[3] + pad[3];
    L->width -= bw[1] + pad[1];
    s->wrestore += bw[1] + pad[1];
    s->deco_pb = bw[2] + pad[2];
    s->pr = bw[1] + pad[1];
    /* juda tor bo'lib qolmasin */
    if (L->width - s->indent < CSS(60) && !wset && !s->fitem) { /* flex elementi kengligini flex belgilaydi */
        int fix = CSS(60) - (L->width - s->indent);
        L->width += fix;
        s->wrestore -= fix;
    }
    L->lx = L->x = s->indent;
    L->line_start = L->d->nbox;
    L->last_margin = 0;
}

static void open_tag(lay_t *L, const hop_t *o) {
    int t = o->tag;
    /* yopilmay qolgan teglarni avtomatik yopish */
    if (t == T_LI || t == T_DT || t == T_DD) {
        for (int i = L->sp; i > 0; i--) {
            int tt = L->st[i].tag;
            if (tt == T_UL || tt == T_OL || tt == T_DL) break;
            if (tt == T_LI || tt == T_DT || tt == T_DD) { pop_to(L, tt); break; }
        }
    } else if (t == T_TD || t == T_TH) {
        for (int i = L->sp; i > 0; i--) {
            int tt = L->st[i].tag;
            if (tt == T_TR || tt == T_TABLE) break;
            if (tt == T_TD || tt == T_TH) { pop_to(L, tt); break; }
        }
    } else if (t == T_TR) {
        for (int i = L->sp; i > 0; i--) {
            int tt = L->st[i].tag;
            if (tt == T_TABLE) break;
            if (tt == T_TR) { pop_to(L, tt); break; }
        }
    }
    if (is_block(t) && top(L)->tag == T_P) pop_to(L, T_P);

    if (t == T_BR) {
        if (L->x == L->lx && L->line_start == L->d->nbox) L->y += line_height(top(L)->size);
        else finish_line(L);
        return;
    }
    if (t == T_HR) {
        block_break(L, CSS(10));
        hbox_t *b = add_box(L, HB_RECT);
        if (b) { b->x = L->lx; b->y = L->y; b->w = L->width - L->lx; b->h = DP(2) > 1 ? DP(2) : 1; b->color = theme.divider; }
        L->line_start = L->d->nbox;
        L->y += CSS(10);
        L->last_margin = CSS(10);
        return;
    }
    int in_flex = top(L)->flex && !top(L)->hidden;
    if (in_flex && (t == T_BR || t == T_HR)) return;
    if (t == T_SELECT) t = T_INPUT; /* maketda — oddiy maydon */
    if (t == T_CANVAS || t == T_AUDIO) t = T_IMG;
    if (in_flex && (t == T_IMG || t == T_INPUT)) {
        if (leaf_hidden(L, o) || (t == T_INPUT && o->a < 0)) return;
        flex_anon_begin(L);
        if (t == T_IMG) place_img(L, o->a, o->c, style_of(L, o, 1));
        else place_field(L, o->a);
        close_top(L);
        return;
    }
    if (t == T_IMG) { if (!leaf_hidden(L, o)) place_img(L, o->a, o->c, style_of(L, o, 1)); return; }
    if (t == T_INPUT) { if (o->a >= 0 && !leaf_hidden(L, o)) place_field(L, o->a); return; }
    if (t == T_TEXTAREA) { if (o->a >= 0) place_field(L, o->a); push(L, t); top(L)->hidden = 1; return; }

    int bs = html_base_size();
    push(L, t);
    st_t *s = top(L);
    s->id = o->id;
    s->cls = o->cls;
    s->op = L->force_cs ? L->force_op : (int)(o - L->d->ops);
    if (o->b & F_HIDDEN) s->hidden = 1;
    if (o->b & F_CENTER) s->center = 1;
    switch (t) {
    case T_A:
        if (o->a >= 0) { s->link = o->a; s->color = theme.accent; s->underline = 1; }
        break;
    case T_B: case T_STRONG: case T_TH: case T_DT: case T_SUMMARY: case T_LEGEND:
        s->font = FONT_SEMIBOLD;
        break;
    case T_MARK: s->font = FONT_MEDIUM; break;
    case T_EM: case T_I: s->font = s->font == FONT_REGULAR ? FONT_LIGHT : s->font; s->ital = 1; break;
    case T_U: s->underline = 1; break;
    case T_CODE: case T_KBD: case T_SAMP: case T_TT: s->color = theme.dark ? RGB(255, 170, 120) : RGB(170, 60, 40); break;
    case T_SMALL: case T_SUP: case T_SUB: s->size = s->size * 82 / 100; break;
    case T_H1: s->size = CSS(27); s->font = FONT_SEMIBOLD; break;
    case T_H2: s->size = CSS(22); s->font = FONT_SEMIBOLD; break;
    case T_H3: s->size = CSS(19); s->font = FONT_SEMIBOLD; break;
    case T_H4: case T_H5: case T_H6: s->size = CSS(17); s->font = FONT_SEMIBOLD; break;
    case T_PRE: s->pre = 1; s->size = bs * 9 / 10; break;
    case T_FIGCAPTION: case T_CAPTION: s->size = bs * 88 / 100; s->color = theme.text2; break;
    case T_UL: case T_OL: s->indent += CSS(24); s->list_ord = t == T_OL; s->list_n = o->c ? o->c : 1; break;
    case T_DD: s->indent += CSS(24); break;
    case T_BLOCKQUOTE: s->indent += CSS(18); s->color = theme.text2; break;
    case T_BUTTON:
        if (o->a >= 0) { s->button = 1; s->field = o->a; s->font = FONT_MEDIUM; }
        break;
    case T_LABEL: {
        /* <label>: matnini bosish maydonni bosish bilan teng (for="id" yoki ichidagi birinchi maydon) */
        hdoc_t *d = L->d;
        int k0 = (int)(o - d->ops), fi = -1;
        if (o->c > 0) {
            const char *want = d->pool + o->c - 1;
            for (int k = 0; k < d->nops && fi < 0; k++) {
                const hop_t *q = &d->ops[k];
                if (q->kind == OP_OPEN && IS_FIELD_TAG(q->tag) && q->a >= 0 && q->id >= 0 && !strcmp(d->pool + q->id, want))
                    fi = q->a;
            }
        } else {
            int depth = 0;
            for (int k = k0 + 1; k < d->nops && k < k0 + 400 && fi < 0; k++) {
                const hop_t *q = &d->ops[k];
                if (q->tag == T_LABEL) { if (q->kind == OP_OPEN) depth++; else if (q->kind == OP_CLOSE && depth-- == 0) break; }
                if (q->kind == OP_OPEN && IS_FIELD_TAG(q->tag) && q->a >= 0) fi = q->a;
            }
        }
        if (fi >= 0 && fi < d->nfields && d->fields[fi].type != HF_HIDDEN) s->field = fi;
        break;
    }
    }
    /* Muallif uslublari (CSS) — standart uslublar ustidan */
    const css_decl_t *cs = style_of(L, o, 0);
    int css_mt = -1;
    /* CSS bilan bezatilgan tugma (o'z foni yoki flex elementi): standart "pill" foni chizilmaydi,
     * matn markazda (brauzerlardagi kabi) */
    if (t == T_BUTTON && s->button && ((cs && (cs->set & CP_BG)) || in_flex)) { s->button = 0; s->center = 1; s->vcenter = 1; }
    if (cs) {
        st_t *par = &L->st[L->sp - 1];
        if (cs->set & CP_DISPLAY) {
            if (cs->display == CSS_DISP_NONE) s->hidden = 1;
            else if (t != T_TD && t != T_TH) s->block = cs->display != CSS_DISP_INLINE;
        }
        if ((cs->set & CP_VIS) && cs->hidden) s->hidden = 1;
        if (cs->set & CP_BG) { /* o'z foni — matn rangi shunga nisbatan tekshiriladi */
            uint32_t ob = adapt_bg(cs->bg);
            if (ob) s->pbg = ob;
        }
        if (cs->set & CP_COLOR) {
            uint32_t c = adapt_fg(cs->color, s->pbg ? s->pbg : L->d->bg);
            if (c) s->color = c;
        }
        if (cs->set & CP_FSIZE) {
            int sz = cs->fsize_unit == CSS_FS_PX ? CSS(cs->fsize) : (int)((float)par->size * cs->fsize + 0.5f);
            if (sz < CSS(8)) sz = CSS(8);
            if (sz > CSS(80)) sz = CSS(80);
            s->size = sz;
        }
        if (cs->set & CP_WEIGHT) s->font = cs->bold ? FONT_SEMIBOLD : FONT_REGULAR;
        if ((cs->set & CP_ITALIC) && cs->italic && s->font == FONT_REGULAR) s->font = FONT_LIGHT;
        if (cs->set & CP_ITALIC) s->ital = cs->italic;
        if (cs->set2 & CP2_FFAM) s->fam = match_family(L->d, cs->ffam);
        if (cs->set2 & CP2_TSHADOW) {
            s->tsh = 0;
            if (cs->tshadow.color >> 24) {
                hdoc_t *dd = L->d;
                GROW(dd->decos, dd->ndeco, dd->cdeco);
                hdeco_t *dc = &dd->decos[dd->ndeco];
                memset(dc, 0, sizeof(*dc));
                dc->sx = CSS(cs->tshadow.x); dc->sy = CSS(cs->tshadow.y);
                if (cs->tshadow.x < 0) dc->sx = -CSS(-cs->tshadow.x);
                if (cs->tshadow.y < 0) dc->sy = -CSS(-cs->tshadow.y);
                dc->blur = CSS(cs->tshadow.blur);
                dc->scolor = cs->tshadow.color;
                s->tsh = ++dd->ndeco;
            }
        }
        if (cs->set & CP_ALIGN) {
            s->center = cs->align == CSS_ALIGN_CENTER;
            s->right = cs->align == CSS_ALIGN_RIGHT;
        }
        if (cs->set & CP_DECO) s->underline = cs->underline;
        if (cs->set & CP_MT) css_mt = CSS(cs->mt);
        if (cs->set & CP_MB) s->mb = CSS(cs->mb);
        if ((cs->set & CP_ML) && s->block) s->indent += CSS(cs->ml);
    }
    upd_efont(L, s);
    int oof = pos_open(L, s, cs, in_flex);
    if (in_flex && !s->hidden) {
        flex_item_begin(L, s);
        if (cs) apply_box(L, s, cs, t);
    } else if (oof) {
        if (cs) apply_box(L, s, cs, t);
    } else if (s->block) {
        int margin = 0;
        switch (t) {
        case T_P: case T_UL: case T_OL: case T_DL: case T_PRE: case T_BLOCKQUOTE: case T_TABLE: case T_FIGURE:
            margin = CSS(10); break;
        case T_H1: case T_H2: margin = CSS(16); break;
        case T_H3: case T_H4: case T_H5: case T_H6: margin = CSS(12); break;
        case T_LI: case T_TR: margin = CSS(3); break;
        }
        if ((t == T_UL || t == T_OL) && L->sp >= 2 && (L->st[L->sp - 1].tag == T_LI)) margin = 0;
        if (css_mt >= 0) margin = css_mt;
        /* oldingi (ota-ona) qatori ota-onaning tekislanishi bilan yakunlanadi */
        if (L->sp > 0) {
            int c0 = s->center, r0 = s->right;
            s->center = L->st[L->sp - 1].center;
            s->right = L->st[L->sp - 1].right;
            finish_line(L);
            s->center = c0;
            s->right = r0;
        }
        /* indent o'zgarishi block_break'da hisobga olinishi uchun */
        block_break(L, margin);
        if (t == T_BLOCKQUOTE) {
            hbox_t *b = add_box(L, HB_RECT);
            if (b) { b->x = L->lx - CSS(12); b->y = L->y; b->w = DP(4) > 2 ? DP(4) : 2; b->h = 0; b->color = theme.divider; }
            s->quote_box = L->d->nbox - 1;
            s->y0 = L->y;
            L->line_start = L->d->nbox;
        }
        s->cbx = L->lx; s->cby = L->y; s->cbw = L->width - L->lx;
        if (cs && !s->hidden) apply_box(L, s, cs, t);
        if (t == T_LI && !s->hidden) {
            st_t *par = L->sp >= 1 ? &L->st[L->sp - 1] : NULL;
            char mark[16];
            if (par && par->list_ord) snprintf(mark, sizeof(mark), "%d.", par->list_n++);
            else snprintf(mark, sizeof(mark), "•");
            int mw = text_width((font_weight_t)s->efont, s->size, mark);
            int save_x = L->x;
            L->x = L->lx - mw - CSS(8);
            if (L->x < 0) L->x = 0;
            int save_link = s->link;
            s->link = -1;
            place_text(L, mark, (int)strlen(mark), 0);
            s->link = save_link;
            L->x = save_x;
        }
    } else {
        if (t == T_TD || t == T_TH) {
            if (L->x > L->lx) L->x += CSS(14);
            L->space = 0;
        }
        if (cs && (cs->set & CP_BG) && !s->hidden) s->ibg = adapt_bg(cs->bg);
    }
    if (L->force_cs) {} /* psevdo-element: bolalari yo'q */
    else if (cs && (cs->set & CP_DISPLAY) && cs->display == CSS_DISP_FLEX && !s->hidden && s->block) flex_plan(L, s, o, cs);
    else if (cs && (cs->set & CP_DISPLAY) && cs->display == CSS_DISP_GRID && !s->hidden && s->block) grid_plan(L, s, o, cs);
    s->cy0 = L->y;
    s->cbox0 = L->d->nbox;
    int has_tf = cs && (cs->set2 & CP2_TRANSFORM) &&
                 (cs->tf[0] != 1 || cs->tf[1] != 1 || cs->tf[2] || cs->tf[3] || cs->tf[4] || cs->tf[5] || cs->tf[6] || cs->tf[7]);
    int has_op = cs && (cs->set2 & CP2_OPACITY) && cs->opacity < 1;
    int has_flt = cs && (cs->set2 & CP2_FILTER) && cs->filter.n;
    const css_kf_t *ckf = NULL;
    int nckf = cs && (cs->set2 & CP2_ANIM) && cs->anim_name && cs->anim_dur > 0 && cs->anim_iter != 0 ?
               css_keyframes(L->d->css, cs->anim_name, &ckf) : 0;
    uint8_t tr_on = 0;
    float tr_dur[2] = { 0, 0 }, tr_delay[2] = { 0, 0 };
    css_ease_t tr_ease[2] = { css_ease_default, css_ease_default };
    if (cs && (cs->set2 & CP2_TRANS)) {
        int n = cs->tr_n ? cs->tr_n : 1;
        for (int i = 0; i < n; i++) {
            uint8_t pm = cs->tr_n ? cs->tr_prop[i] : (CSS_TP_TRANSFORM | CSS_TP_OPACITY);
            float du = cs->tr_nd ? cs->tr_dur[i % cs->tr_nd] : 0;
            if (!pm || du <= 0) continue;
            for (int k = 0; k < 2; k++)
                if (pm & (1 << k)) {
                    tr_on |= (uint8_t)(1 << k);
                    tr_dur[k] = du;
                    tr_delay[k] = cs->tr_ndl ? cs->tr_delay[i % cs->tr_ndl] : 0;
                    tr_ease[k] = cs->tr_ne ? cs->tr_ease[i % cs->tr_ne] : css_ease_default;
                }
        }
    }
    if ((has_tf || has_op || has_flt || nckf || tr_on) && !s->hidden && s->block) {
        hdoc_t *d = L->d;
        if (d->ntf >= d->ctf) {
            int nc = d->ctf ? d->ctf * 2 : 16;
            htf_t *nt = realloc(d->tfs, sizeof(htf_t) * (size_t)nc);
            if (nt) { d->tfs = nt; d->ctf = nc; }
        }
        hbox_t *a = d->ntf < d->ctf ? add_box(L, HB_TF) : NULL;
        if (a) {
            float k = html_css_scale();
            htf_t *t = &d->tfs[d->ntf];
            memset(t, 0, sizeof(*t));
            t->sx = t->sy = 1;
            if (cs->set2 & CP2_TRANSFORM) {
                t->sx = cs->tf[0]; t->sy = cs->tf[1];
                t->tx = cs->tf[2] * k; t->txp = cs->tf[3] / 100;
                t->ty = cs->tf[4] * k; t->typ = cs->tf[5] / 100;
                t->rot = cs->tf[6]; t->skx = cs->tf[7];
            }
            t->opacity = (cs->set2 & CP2_OPACITY) ? cs->opacity : 1;
            if (has_flt) t->filter = cs->filter;
            t->op = s->op;
            if (nckf && d->nkf + nckf <= 4096) {
                if (d->nkf + nckf > d->ckf) {
                    int nc = d->ckf ? d->ckf * 2 : 32;
                    while (nc < d->nkf + nckf) nc *= 2;
                    hkf_t *nk = realloc(d->kfs, sizeof(hkf_t) * (size_t)nc);
                    if (nk) { d->kfs = nk; d->ckf = nc; }
                }
                if (d->nkf + nckf <= d->ckf) {
                    t->kf0 = d->nkf;
                    t->nkf = nckf;
                    for (int q = 0; q < nckf; q++) {
                        hkf_t *h = &d->kfs[d->nkf++];
                        const css_kf_t *c = &ckf[q];
                        h->off = c->off; h->has = c->has; h->ease = c->ease; h->opacity = c->opacity;
                        h->sx = c->tf[0]; h->sy = c->tf[1];
                        h->tx = c->tf[2] * k; h->txp = c->tf[3] / 100;
                        h->ty = c->tf[4] * k; h->typ = c->tf[5] / 100;
                        h->rot = c->tf[6]; h->skx = c->tf[7];
                    }
                    t->a_name = cs->anim_name;
                    t->a_dur = cs->anim_dur;
                    t->a_delay = (cs->anim_set & CA_DELAY) ? cs->anim_delay : 0;
                    t->a_iter = (cs->anim_set & CA_ITER) ? cs->anim_iter : 1;
                    t->a_dir = cs->anim_dir;
                    t->a_fill = cs->anim_fill;
                    t->a_paused = cs->anim_paused;
                    t->a_ease = (cs->anim_set & CA_EASE) ? cs->anim_ease : css_ease_default;
                }
            }
            t->tr_on = tr_on;
            memcpy(t->tr_dur, tr_dur, sizeof(tr_dur));
            memcpy(t->tr_delay, tr_delay, sizeof(tr_delay));
            memcpy(t->tr_ease, tr_ease, sizeof(tr_ease));
            if (cs->set2 & CP2_TORIGIN) { t->oxp = cs->tor[0] / 100; t->ox = cs->tor[1] * k; t->oyp = cs->tor[2] / 100; t->oy = cs->tor[3] * k; }
            else { t->oxp = t->oyp = 0.5f; t->ox = t->oy = 0; }
            a->off = d->ntf++;
            a->oof = 1;
            a->x = s->cbx; a->y = s->cby; a->w = 0;
            s->tfb = s->tf = d->nbox - 1;
            for (int i = s->box0; i < s->tfb; i++) d->box[i].tf = s->tfb; /* o'z foni/chegarasi ham */
            if (L->line_start == s->tfb) L->line_start = d->nbox;
        }
    }
    if (cs && (cs->set2 & CP2_OVERFLOW) && cs->overflow && !s->hidden && s->block) { /* overflow: hidden */
        hbox_t *a = add_box(L, HB_CLIP);
        if (a) {
            a->oof = 1;
            a->bw[0] = cs->overflow;
            a->x = s->cbx; a->y = L->y; a->w = s->cbw;
            s->clipb = s->clip = L->d->nbox - 1;
            if (L->line_start == s->clipb) L->line_start = L->d->nbox; /* qatorni bo'sh deb hisoblash */
        }
        if ((cs->overflow & 2) && (cs->set2 & CP2_HEIGHT)) s->exact = 1; /* mazmun ko'p bo'lsa ham balandlik aniq */
        if ((cs->overflow & 2) && (cs->set2 & CP2_MAXH)) s->maxh = CSS(cs->maxh);
    }
    if (!L->force_cs && !s->hidden && !s->flex && L->d->css && (css_need(L->d->css) & CSS_NEED_PE) && !is_void_tag(o->tag)) {
        s->pe_ok = 1;
        gen_pe(L, s->op, 1);
    }
}

static void close_top(lay_t *L) {
    if (top(L)->pe_ok) {
        top(L)->pe_ok = 0;
        if (!top(L)->hidden) gen_pe(L, top(L)->op, 2);
    }
    st_t *s = top(L);
    int t = s->tag;
    if (s->flex) flex_close(L, s);
    if (t == T_BLOCKQUOTE && s->quote_box >= 0 && s->quote_box < L->d->nbox) {
        finish_line(L);
        L->d->box[s->quote_box].h = L->y - s->y0;
    }
    if (s->minh > 0 || s->exact || s->maxh > 0) { /* height / min-height / max-height */
        finish_line(L);
        if (s->vcenter && L->y - s->cy0 < s->minh) /* tugma: mazmun balandlik o'rtasida */
            shift_boxes(L, s->cbox0, L->d->nbox, 0, (s->minh - (L->y - s->cy0)) / 2);
        if (s->exact || L->y - s->cy0 < s->minh) L->y = s->cy0 + s->minh;
        if (s->maxh > 0 && L->y - s->cy0 > s->maxh) L->y = s->cy0 + (s->maxh > s->minh ? s->maxh : s->minh);
    }
    if (s->deco) {
        finish_line(L);
        L->y += s->deco_pb;
        if (s->bg_box >= 0 && s->bg_box < L->d->nbox) L->d->box[s->bg_box].h = L->y - s->bg_y0;
        L->last_margin = 0;
        L->width += s->wrestore;
    }
    if (s->clipb >= 0 && s->clipb < L->d->nbox) { /* kesish to'rtburchagi: chegara qutisi yoki mazmun */
        finish_line(L);
        hbox_t *a = &L->d->box[s->clipb];
        if (s->bg_box >= 0 && s->bg_box < L->d->nbox) {
            hbox_t *bb = &L->d->box[s->bg_box];
            /* padding qutisi: chegara ichida */
            a->x = bb->x + bb->bw[3]; a->y = bb->y + bb->bw[0];
            a->w = bb->w - bb->bw[1] - bb->bw[3]; a->h = bb->h - bb->bw[0] - bb->bw[2];
            if (a->w < 0) a->w = 0;
        } else {
            a->h = L->y - a->y;
        }
        if (a->h < 0) a->h = 0;
        /* aylantiriladigan blok: mazmun o'lchami (off — kenglik, len — balandlik), anchor'ga nisbatan */
        int mr = a->x + a->w, mb = a->y + a->h;
        for (int i = s->clipb + 1; i < L->d->nbox; i++) {
            const hbox_t *b = &L->d->box[i];
            if (b->kind == HB_CLIP || b->kind == HB_TF || b->fixed) continue;
            if (b->x + b->w > mr) mr = b->x + b->w;
            if (b->y + b->h > mb) mb = b->y + b->h;
        }
        int pad_b = s->bg_box >= 0 ? CSS(8) : 0; /* oxirgi qator chetga yopishmasin */
        a->off = mr - a->x;
        a->len = mb - a->y + (mb > a->y + a->h ? pad_b : 0);
    }
    if (s->tfb >= 0 && s->tfb < L->d->nbox) { /* transform: elementning chegara qutisi */
        finish_line(L);
        hbox_t *a = &L->d->box[s->tfb];
        if (s->bg_box >= 0 && s->bg_box < L->d->nbox) {
            const hbox_t *bb = &L->d->box[s->bg_box];
            a->x = bb->x; a->y = bb->y; a->w = bb->w; a->h = bb->h;
        } else { /* fonsiz: mazmun chegarasi */
            int x0 = 1 << 30, x1 = -(1 << 30);
            for (int i = s->tfb + 1; i < L->d->nbox; i++) {
                const hbox_t *b = &L->d->box[i];
                if (b->kind == HB_CLIP || b->kind == HB_TF || b->fixed) continue;
                if (b->x < x0) x0 = b->x;
                if (b->x + b->w > x1) x1 = b->x + b->w;
            }
            if (x1 > x0) { a->x = x0; a->w = x1 - x0; }
            a->h = L->y - a->y;
        }
        if (a->h < 0) a->h = 0;
    }
    for (int k = 0; k < L->nstk; k++) /* sticky elementlarning ota bloki yopilmoqda */
        if (L->stk[k].pdepth == L->sp && L->stk[k].pbox1 < 0) L->stk[k].pbox1 = L->d->nbox;
    if (pos_close(L, s, L->sp)) { /* absolute/fixed: oqim tiklandi */
        if (L->sp > 0) L->sp--;
        return;
    }
    if (s->fitem) { flex_item_end(L, s); return; }
    int block = s->block;
    int margin = 0;
    switch (t) {
    case T_P: case T_UL: case T_OL: case T_DL: case T_PRE: case T_BLOCKQUOTE: case T_TABLE: case T_FIGURE:
        margin = CSS(10); break;
    case T_H1: case T_H2: case T_H3: case T_H4: case T_H5: case T_H6: margin = CSS(8); break;
    }
    if (s->mb >= 0) margin = s->mb;
    if (block) finish_line(L); /* oxirgi qator shu elementning tekislanishi bilan */
    if (L->sp > 0) L->sp--;
    if (block) block_break(L, margin);
}

static void pop_to(lay_t *L, int tag) {
    for (int i = L->sp; i > 0; i--)
        if (L->st[i].tag == tag) {
            while (L->sp >= i) close_top(L);
            return;
        }
}

void html_layout(hdoc_t *d, int width) {
    d->nbox = 0;
    d->plen = d->plen0;
    /* Joylashuv matnni pool'ga nusxalaydi; manba ham pool'da — joylashuv paytida realloc bo'lmasligi kerak. */
    int need = d->plen0 * 2 + d->nops * 24 + 65536;
    if (d->pcap < need) {
        d->pcap = need;
        d->pool = realloc(d->pool, (size_t)d->pcap);
        if (!d->pool) abort();
    }
    static lay_t L;
    memset(&L, 0, sizeof(L));
    L.d = d;
    L.nflex = 0;
    L.width = width;
    d->bg = 0;
    st_t *s = &L.st[0];
    s->id = s->cls = s->bg_box = s->mb = s->op = -1;
    s->font = s->efont = FONT_REGULAR;
    s->fam = -1;
    s->ital = s->tsh = 0;
    s->size = html_base_size();
    s->color = theme.text;
    s->link = -1;
    s->field = -1;
    s->quote_box = -1;
    s->cbx = s->cby = 0;
    s->cbw = width;
    s->clip = s->clipb = -1;
    s->tf = s->tfb = -1;
    d->ntf = 0;
    d->ndeco = 0;
    d->nkf = 0;
    L.line_h = line_height(s->size);
    for (int i = 0; i < d->nops; i++) {
        const hop_t *o = &d->ops[i];
        if (L.st[L.sp].anon && o->kind != OP_TEXT) close_top(&L);
        if (o->kind == OP_TEXT) {
            if (L.st[L.sp].flex && !L.st[L.sp].hidden) {
                if (blank_text(d->pool + o->a, o->b)) continue;
                flex_anon_begin(&L);
            }
            layout_text(&L, d->pool + o->a, o->b);
        } else if (o->kind == OP_OPEN) open_tag(&L, o);
        else pop_to(&L, o->tag);
        if (d->nbox >= MAX_BOXES) break;
    }
    while (L.sp > 0) close_top(&L);
    finish_line(&L);
    int vh = html_view_h, m = html_view_margin;
    resolve_pend(&L, 0, 0, 0, width, L.y > vh ? L.y : vh);
    resolve_pend(&L, -1, -m, -m, width + 2 * m, vh);
    int bottom = L.y;
    for (int i = 0; i < d->nbox; i++)
        if (!d->box[i].fixed && d->box[i].y + d->box[i].h > bottom) bottom = d->box[i].y + d->box[i].h;
    d->height = bottom + CSS(24);
    /* sticky: o'z va ota blok qutilarining chegaralari (flex/grid surishlaridan keyin, tartiblashdan oldin) */
    d->nstk = 0;
    for (int k = 0; k < L.nstk; k++) {
        int y0 = 1 << 30, y1 = -(1 << 30), p0 = 1 << 30, p1 = -(1 << 30);
        for (int i = L.stk[k].box0; i < L.stk[k].box1 && i < d->nbox; i++) {
            const hbox_t *b = &d->box[i];
            if (b->oof || b->fixed || b->kind == HB_TF || b->kind == HB_CLIP) continue;
            if (b->y < y0) y0 = b->y;
            if (b->y + b->h > y1) y1 = b->y + b->h;
        }
        if (y1 < y0) {
            for (int i = L.stk[k].box0; i < L.stk[k].box1 && i < d->nbox; i++)
                if (d->box[i].sticky == k + 1) d->box[i].sticky = 0;
            continue;
        }
        if (L.stk[k].pbox1 > 0) {
            for (int i = L.stk[k].pbox0; i < L.stk[k].pbox1 && i < d->nbox; i++) {
                const hbox_t *b = &d->box[i];
                if (b->oof || b->fixed || b->kind == HB_TF || b->kind == HB_CLIP) continue;
                if (b->y < p0) p0 = b->y;
                if (b->y + b->h > p1) p1 = b->y + b->h;
            }
        }
        if (p1 < p0) { p0 = 0; p1 = d->height; }
        GROW(d->stk, d->nstk, d->cstk);
        d->stk[d->nstk] = (hsticky_t){ y0, y1 - y0, L.stk[k].top, L.stk[k].bottom, p0, p1 };
        /* qutilardagi raqam yangi indeksga */
        for (int i = L.stk[k].box0; i < L.stk[k].box1 && i < d->nbox; i++)
            if (d->box[i].sticky == k + 1) d->box[i].sticky = (uint16_t)(d->nstk + 1);
        d->nstk++;
    }
    if (L.any_z) z_sort(d);
}
