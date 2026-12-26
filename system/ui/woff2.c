/* Nur OS — WOFF2 shriftlarini oddiy TTF/OTF ga aylantirish (W3C WOFF 2.0, 2018).
 *
 * Fayl: 48 baytli sarlavha, jadvallar katalogi (teg indeksi yoki to'liq teg, UIntBase128 hajmlar),
 * keyin hamma jadvallar bitta Brotli oqimida. glyf/loca jadvallari "transform" qilingan bo'ladi
 * (konturlar, nuqtalar, bayroqlar va koordinatalar alohida oqimlarda) — ularni qaytadan TrueType
 * glyf/loca ko'rinishiga yig'amiz. hmtx ham transform qilingan bo'lishi mumkin (lsb = glif xMin).
 * Ishonchsiz kirish: har o'qish chegarasi tekshiriladi, natija hajmi cheklangan. */
#include "woff2.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "compress.h"

#define MAX_OUT (24u << 20)
#define MAX_TABLES 128

static const char known_tags[63][5] = {
    "cmap", "head", "hhea", "hmtx", "maxp", "name", "OS/2", "post", "cvt ", "fpgm", "glyf", "loca", "prep",
    "CFF ", "VORG", "EBDT", "EBLC", "gasp", "hdmx", "kern", "LTSH", "PCLT", "VDMX", "vhea", "vmtx", "BASE",
    "GDEF", "GPOS", "GSUB", "EBSC", "JSTF", "MATH", "CBDT", "CBLC", "COLR", "CPAL", "SVG ", "sbix", "acnt",
    "avar", "bdat", "bloc", "bsln", "cvar", "fdsc", "feat", "fmtx", "fvar", "gvar", "hsty", "just", "lcar",
    "mort", "morx", "opbd", "prop", "trak", "Zapf", "Silf", "Glat", "Gloc", "Feat", "Sill",
};

/* ---------- o'qish oqimi ---------- */
typedef struct { const uint8_t *p; size_t n, i; int bad; } rd_t;

static unsigned u8(rd_t *r) {
    if (r->i >= r->n) { r->bad = 1; return 0; }
    return r->p[r->i++];
}
static unsigned u16(rd_t *r) { unsigned a = u8(r); return a << 8 | u8(r); }
static int s16(rd_t *r) { return (int16_t)u16(r); }
static uint32_t u32(rd_t *r) { uint32_t a = u16(r); return a << 16 | u16(r); }
static const uint8_t *take(rd_t *r, size_t k) {
    if (k > r->n - r->i || r->i > r->n) { r->bad = 1; return NULL; }
    const uint8_t *q = r->p + r->i;
    r->i += k;
    return q;
}
static uint32_t base128(rd_t *r) {
    uint32_t v = 0;
    for (int i = 0; i < 5; i++) {
        unsigned b = u8(r);
        if (i == 0 && b == 0x80) { r->bad = 1; return 0; } /* boshida 0 bo'lmaydi */
        if (v & 0xfe000000u) { r->bad = 1; return 0; }
        v = v << 7 | (b & 0x7f);
        if (!(b & 0x80)) return v;
    }
    r->bad = 1;
    return 0;
}
static unsigned u255(rd_t *r) {
    unsigned c = u8(r);
    if (c == 253) return u16(r);
    if (c == 255) return u8(r) + 253;
    if (c == 254) return u8(r) + 506;
    return c;
}

/* ---------- yozish buferi ---------- */
typedef struct { uint8_t *p; size_t n, cap; int bad; } wb_t;

static uint8_t *wb_room(wb_t *w, size_t k) {
    if (w->bad) return NULL;
    if (w->n + k > w->cap) {
        size_t nc = w->cap ? w->cap * 2 : 65536;
        while (nc < w->n + k) nc *= 2;
        if (nc > MAX_OUT) { w->bad = 1; return NULL; }
        uint8_t *np = realloc(w->p, nc);
        if (!np) { w->bad = 1; return NULL; }
        w->p = np;
        w->cap = nc;
    }
    uint8_t *q = w->p + w->n;
    w->n += k;
    return q;
}
static void w8(wb_t *w, unsigned v) { uint8_t *q = wb_room(w, 1); if (q) q[0] = (uint8_t)v; }
static void w16(wb_t *w, unsigned v) { uint8_t *q = wb_room(w, 2); if (q) { q[0] = (uint8_t)(v >> 8); q[1] = (uint8_t)v; } }
static void wput(wb_t *w, const void *d, size_t k) { uint8_t *q = wb_room(w, k); if (q && k) memcpy(q, d, k); }
static void wpad4(wb_t *w) { while (w->n & 3) w8(w, 0); }
static void put32(uint8_t *q, uint32_t v) { q[0] = (uint8_t)(v >> 24); q[1] = (uint8_t)(v >> 16); q[2] = (uint8_t)(v >> 8); q[3] = (uint8_t)v; }
static void put16(uint8_t *q, unsigned v) { q[0] = (uint8_t)(v >> 8); q[1] = (uint8_t)v; }
static unsigned get16(const uint8_t *q) { return (unsigned)q[0] << 8 | q[1]; }

/* ---------- glyf/loca tiklash ---------- */
static int with_sign(int flag, int base) { return (flag & 1) ? base : -base; }

/* Bitta nuqta (triplet kodlash, spetsifikatsiya 5.2). 0 — xato. */
static int triplet(unsigned flag, rd_t *g, int *dx, int *dy) {
    unsigned b0, b1, b2, b3;
    if (flag < 10) { b0 = u8(g); *dx = 0; *dy = with_sign((int)flag, (int)(((flag & 14) << 7) + b0)); }
    else if (flag < 20) { b0 = u8(g); *dx = with_sign((int)flag, (int)((((flag - 10) & 14) << 7) + b0)); *dy = 0; }
    else if (flag < 84) {
        unsigned f = flag - 20;
        b0 = u8(g);
        *dx = with_sign((int)flag, (int)(1 + (f & 0x30) + (b0 >> 4)));
        *dy = with_sign((int)(flag >> 1), (int)(1 + ((f & 0x0c) << 2) + (b0 & 0x0f)));
    } else if (flag < 120) {
        unsigned f = flag - 84;
        b0 = u8(g); b1 = u8(g);
        *dx = with_sign((int)flag, (int)(1 + ((f / 12) << 8) + b0));
        *dy = with_sign((int)(flag >> 1), (int)(1 + (((f % 12) >> 2) << 8) + b1));
    } else if (flag < 124) {
        b0 = u8(g); b1 = u8(g); b2 = u8(g);
        *dx = with_sign((int)flag, (int)((b0 << 4) + (b1 >> 4)));
        *dy = with_sign((int)(flag >> 1), (int)(((b1 & 0x0f) << 8) + b2));
    } else {
        b0 = u8(g); b1 = u8(g); b2 = u8(g); b3 = u8(g);
        *dx = with_sign((int)flag, (int)((b0 << 8) + b1));
        *dy = with_sign((int)(flag >> 1), (int)((b2 << 8) + b3));
    }
    return !g->bad;
}

typedef struct { int x, y, on; } pt_t;

/* glyf jadvali (transform 0) → glyf + loca; xmin[] — hmtx uchun. 0 — muvaffaqiyat. */
static int rebuild_glyf(const uint8_t *src, size_t len, wb_t *glyf, wb_t *loca, int *index_fmt, int **xmin_out,
                        unsigned *nglyphs_out) {
    rd_t h = { src, len, 0, 0 };
    u16(&h); /* reserved / version */
    unsigned opt = u16(&h), ng = u16(&h), ifmt = u16(&h);
    uint32_t sz[7];
    for (int i = 0; i < 7; i++) sz[i] = u32(&h);
    if (h.bad) return -1;
    size_t off = h.i;
    rd_t s[7];
    for (int i = 0; i < 7; i++) {
        if (sz[i] > len - off) return -1;
        s[i] = (rd_t){ src + off, sz[i], 0, 0 };
        off += sz[i];
    }
    rd_t *nc = &s[0], *np = &s[1], *fl = &s[2], *gs = &s[3], *cs = &s[4], *bb = &s[5], *is = &s[6];
    const uint8_t *overlap = NULL;
    if (opt & 1) {
        if ((ng + 7) / 8 > len - off) return -1;
        overlap = src + off;
    }
    size_t bmlen = 4 * ((ng + 31) / 32);
    const uint8_t *bbmap = take(bb, bmlen);
    if (!bbmap) return -1;
    int *xmin = calloc(ng ? ng : 1, sizeof(int));
    uint32_t *offs = malloc(sizeof(uint32_t) * (ng + 1));
    pt_t *pts = NULL;
    size_t ptcap = 0;
    uint16_t *ends = NULL;
    size_t endcap = 0;
    int ok = xmin && offs;
    for (unsigned gi = 0; ok && gi < ng; gi++) {
        offs[gi] = (uint32_t)glyf->n;
        int ncont = s16(nc);
        int has_bb = (bbmap[gi >> 3] >> (7 - (gi & 7))) & 1;
        if (nc->bad) { ok = 0; break; }
        if (ncont == 0) { /* bo'sh glif */
            if (has_bb) { ok = 0; break; }
            continue;
        }
        if (ncont > 0) { /* oddiy glif */
            if ((size_t)ncont > endcap) {
                endcap = (size_t)ncont * 2;
                uint16_t *ne = realloc(ends, endcap * sizeof(uint16_t));
                if (!ne) { ok = 0; break; }
                ends = ne;
            }
            unsigned total = 0;
            for (int c = 0; c < ncont; c++) {
                unsigned k = u255(np);
                total += k;
                if (np->bad || total > 0xffff) { ok = 0; break; }
                ends[c] = (uint16_t)(total - 1);
            }
            if (!ok || total == 0) { ok = 0; break; }
            if (total > ptcap) {
                ptcap = total * 2;
                pt_t *nppt = realloc(pts, ptcap * sizeof(pt_t));
                if (!nppt) { ok = 0; break; }
                pts = nppt;
            }
            int x = 0, y = 0, x0 = 0x7fffffff, y0 = 0x7fffffff, x1 = -0x7fffffff, y1 = -0x7fffffff;
            for (unsigned p = 0; p < total; p++) {
                unsigned f = u8(fl);
                int dx, dy;
                if (fl->bad || !triplet(f & 0x7f, gs, &dx, &dy)) { ok = 0; break; }
                x += dx;
                y += dy;
                pts[p] = (pt_t){ x, y, !(f & 0x80) };
                if (x < x0) x0 = x;
                if (x > x1) x1 = x;
                if (y < y0) y0 = y;
                if (y > y1) y1 = y;
            }
            if (!ok) break;
            unsigned ilen = u255(gs);
            const uint8_t *ins = take(is, ilen);
            if (gs->bad || (ilen && !ins)) { ok = 0; break; }
            if (has_bb) { x0 = s16(bb); y0 = s16(bb); x1 = s16(bb); y1 = s16(bb); if (bb->bad) { ok = 0; break; } }
            xmin[gi] = x0;
            w16(glyf, (unsigned)ncont);
            w16(glyf, (unsigned)(x0 & 0xffff)); w16(glyf, (unsigned)(y0 & 0xffff));
            w16(glyf, (unsigned)(x1 & 0xffff)); w16(glyf, (unsigned)(y1 & 0xffff));
            for (int c = 0; c < ncont; c++) w16(glyf, ends[c]);
            w16(glyf, ilen);
            wput(glyf, ins, ilen);
            /* bayroqlar va koordinatalar (qisqa shakl, takrorsiz) */
            int ov = overlap && ((overlap[gi >> 3] >> (7 - (gi & 7))) & 1);
            int px = 0, py = 0;
            for (unsigned p = 0; p < total; p++) {
                int dx = pts[p].x - px, dy = pts[p].y - py;
                unsigned f = pts[p].on ? 1 : 0;
                if (dx == 0) f |= 0x10;
                else if (dx > -256 && dx < 256) f |= 0x02 | (dx > 0 ? 0x10 : 0);
                if (dy == 0) f |= 0x20;
                else if (dy > -256 && dy < 256) f |= 0x04 | (dy > 0 ? 0x20 : 0);
                if (p == 0 && ov) f |= 0x40;
                w8(glyf, f);
                px = pts[p].x;
                py = pts[p].y;
            }
            px = 0;
            for (unsigned p = 0; p < total; p++) {
                int dx = pts[p].x - px;
                if (dx != 0) {
                    if (dx > -256 && dx < 256) w8(glyf, (unsigned)(dx < 0 ? -dx : dx));
                    else w16(glyf, (unsigned)(dx & 0xffff));
                }
                px = pts[p].x;
            }
            py = 0;
            for (unsigned p = 0; p < total; p++) {
                int dy = pts[p].y - py;
                if (dy != 0) {
                    if (dy > -256 && dy < 256) w8(glyf, (unsigned)(dy < 0 ? -dy : dy));
                    else w16(glyf, (unsigned)(dy & 0xffff));
                }
                py = pts[p].y;
            }
        } else if (ncont == -1) { /* tarkibiy glif: bbox albatta beriladi */
            if (!has_bb) { ok = 0; break; }
            int x0 = s16(bb), y0 = s16(bb), x1 = s16(bb), y1 = s16(bb);
            size_t start = cs->i;
            int have_ins = 0;
            for (;;) {
                unsigned f = u16(cs);
                u16(cs); /* glif indeksi */
                size_t arg = (f & 1) ? 4 : 2;
                if (f & 8) arg += 2;
                else if (f & 0x40) arg += 4;
                else if (f & 0x80) arg += 8;
                if (!take(cs, arg)) break;
                if (f & 0x100) have_ins = 1;
                if (!(f & 0x20)) break;
            }
            if (cs->bad || bb->bad) { ok = 0; break; }
            xmin[gi] = x0;
            w16(glyf, 0xffff);
            w16(glyf, (unsigned)(x0 & 0xffff)); w16(glyf, (unsigned)(y0 & 0xffff));
            w16(glyf, (unsigned)(x1 & 0xffff)); w16(glyf, (unsigned)(y1 & 0xffff));
            wput(glyf, cs->p + start, cs->i - start);
            if (have_ins) {
                unsigned ilen = u255(gs);
                const uint8_t *ins = take(is, ilen);
                if (gs->bad || (ilen && !ins)) { ok = 0; break; }
                w16(glyf, ilen);
                wput(glyf, ins, ilen);
            }
        } else { ok = 0; break; }
        wpad4(glyf);
        if (glyf->bad) ok = 0;
    }
    if (ok) {
        offs[ng] = (uint32_t)glyf->n;
        if (ifmt == 0 && glyf->n > 0x1fffe) ok = 0; /* qisqa loca sig'maydi */
        for (unsigned gi = 0; ok && gi <= ng; gi++) {
            if (ifmt == 0) w16(loca, offs[gi] / 2);
            else { w16(loca, offs[gi] >> 16); w16(loca, offs[gi] & 0xffff); }
        }
        if (loca->bad) ok = 0;
    }
    free(offs);
    free(pts);
    free(ends);
    if (!ok) { free(xmin); return -1; }
    *index_fmt = (int)ifmt;
    *xmin_out = xmin;
    *nglyphs_out = ng;
    return 0;
}

/* hmtx transform 1 → oddiy hmtx */
static int rebuild_hmtx(const uint8_t *src, size_t len, unsigned nhm, unsigned ng, const int *xmin, wb_t *out) {
    rd_t r = { src, len, 0, 0 };
    unsigned flags = u8(&r);
    if (nhm == 0 || nhm > ng || (flags & 0xfc)) return -1;
    uint16_t *adv = malloc(sizeof(uint16_t) * nhm);
    if (!adv) return -1;
    for (unsigned i = 0; i < nhm; i++) adv[i] = (uint16_t)u16(&r);
    for (unsigned i = 0; i < nhm; i++) {
        int lsb = (flags & 1) ? (xmin ? xmin[i] : 0) : s16(&r);
        w16(out, adv[i]);
        w16(out, (unsigned)(lsb & 0xffff));
    }
    for (unsigned i = nhm; i < ng; i++) {
        int lsb = (flags & 2) ? (xmin ? xmin[i] : 0) : s16(&r);
        w16(out, (unsigned)(lsb & 0xffff));
    }
    free(adv);
    return r.bad || out->bad ? -1 : 0;
}

typedef struct {
    uint8_t tag[4];
    unsigned xform;
    uint32_t olen, tlen, src_off; /* tlen — siqilgan oqimdagi hajmi */
    const uint8_t *data;
    size_t dlen;
    wb_t built;                   /* tiklangan (transform) jadval */
} tbl_t;

static int tag_is(const tbl_t *t, const char *s) { return !memcmp(t->tag, s, 4); }

static uint32_t checksum(const uint8_t *p, size_t n) {
    uint32_t s = 0;
    size_t i = 0;
    for (; i + 4 <= n; i += 4) s += (uint32_t)p[i] << 24 | (uint32_t)p[i + 1] << 16 | (uint32_t)p[i + 2] << 8 | p[i + 3];
    if (i < n) {
        uint8_t t[4] = { 0 };
        memcpy(t, p + i, n - i);
        s += (uint32_t)t[0] << 24 | (uint32_t)t[1] << 16 | (uint32_t)t[2] << 8 | t[3];
    }
    return s;
}

static int cmp_tag(const void *a, const void *b) { return memcmp(((const tbl_t *)a)->tag, ((const tbl_t *)b)->tag, 4); }

unsigned char *woff2_decode(const unsigned char *in, size_t len, size_t *out_len) {
    rd_t r = { in, len, 0, 0 };
    if (len < 48 || memcmp(in, "wOF2", 4)) return NULL;
    take(&r, 4);
    uint32_t flavor = u32(&r);
    uint32_t length = u32(&r);
    unsigned nt = u16(&r);
    u16(&r);
    uint32_t total_sfnt = u32(&r), total_comp = u32(&r);
    take(&r, 4 + 20); /* versiya, meta, private */
    if (r.bad || length != len || nt == 0 || nt > MAX_TABLES || flavor == 0x74746366u /* ttcf */ || total_sfnt > MAX_OUT)
        return NULL;
    tbl_t *t = calloc(nt, sizeof(tbl_t));
    if (!t) return NULL;
    uint64_t sum = 0;
    for (unsigned i = 0; i < nt; i++) {
        unsigned f = u8(&r), ti = f & 63;
        if (ti == 63) { const uint8_t *q = take(&r, 4); if (q) memcpy(t[i].tag, q, 4); }
        else memcpy(t[i].tag, known_tags[ti], 4);
        t[i].xform = f >> 6;
        t[i].olen = base128(&r);
        t[i].tlen = t[i].olen;
        int glyf_loca = tag_is(&t[i], "glyf") || tag_is(&t[i], "loca");
        int transformed = glyf_loca ? t[i].xform != 3 : t[i].xform != 0;
        if (transformed) {
            t[i].tlen = base128(&r);
            if (!glyf_loca && !(tag_is(&t[i], "hmtx") && t[i].xform == 1)) r.bad = 1; /* noma'lum transform */
            if (glyf_loca && t[i].xform != 0) r.bad = 1;
            if (tag_is(&t[i], "loca") && t[i].tlen != 0) r.bad = 1;
        } else t[i].xform = 0xff; /* o'zgarmagan */
        if (t[i].olen > MAX_OUT) r.bad = 1;
        t[i].src_off = (uint32_t)sum;
        sum += t[i].tlen;
    }
    unsigned char *dec = NULL, *out = NULL;
    int *xmin = NULL;
    if (r.bad || sum > MAX_OUT || total_comp > len - r.i) goto fail;
    dec = malloc(sum ? sum : 1);
    if (!dec || z_brotli_exact(in + r.i, total_comp, dec, (size_t)sum)) goto fail;

    for (unsigned i = 0; i < nt; i++) { t[i].data = dec + t[i].src_off; t[i].dlen = t[i].tlen; }
    /* glyf/loca juftligi */
    tbl_t *tg = NULL, *tl = NULL, *th = NULL, *thh = NULL, *tm = NULL, *thead = NULL;
    for (unsigned i = 0; i < nt; i++) {
        if (tag_is(&t[i], "glyf")) tg = &t[i];
        else if (tag_is(&t[i], "loca")) tl = &t[i];
        else if (tag_is(&t[i], "hmtx")) th = &t[i];
        else if (tag_is(&t[i], "hhea")) thh = &t[i];
        else if (tag_is(&t[i], "maxp")) tm = &t[i];
        else if (tag_is(&t[i], "head")) thead = &t[i];
    }
    if ((tg && !tl) || (tl && !tg) || (tg && tg->xform != tl->xform)) goto fail;
    unsigned ng = 0;
    if (tg && tg->xform == 0) {
        int ifmt = 0;
        if (rebuild_glyf(tg->data, tg->dlen, &tg->built, &tl->built, &ifmt, &xmin, &ng)) goto fail;
        if (tl->built.n != tl->olen && tl->olen) goto fail;
        if (thead && thead->dlen >= 54) { /* indexToLocFormat glyf sarlavhasiga mos bo'lishi kerak */
            if ((int)get16(thead->data + 50) != ifmt) goto fail;
        }
        tg->data = tg->built.p; tg->dlen = tg->built.n;
        tl->data = tl->built.p; tl->dlen = tl->built.n;
    }
    if (th && th->xform == 1) {
        if (!thh || thh->dlen < 36 || !tm || tm->dlen < 6 || !tg || tg->xform != 0) goto fail;
        unsigned nhm = get16(thh->data + 34), ngm = get16(tm->data + 4);
        if (ngm != ng) goto fail;
        if (rebuild_hmtx(th->data, th->dlen, nhm, ng, xmin, &th->built)) goto fail;
        th->data = th->built.p; th->dlen = th->built.n;
    }
    /* sfnt yig'amiz: jadvallar teg bo'yicha tartiblangan */
    qsort(t, nt, sizeof(tbl_t), cmp_tag);
    size_t total = 12 + 16 * (size_t)nt;
    for (unsigned i = 0; i < nt; i++) total += (t[i].dlen + 3) & ~(size_t)3;
    if (total > MAX_OUT) goto fail;
    out = calloc(1, total);
    if (!out) goto fail;
    put32(out, flavor);
    put16(out + 4, nt);
    unsigned es = 0;
    while ((2u << es) <= nt) es++;
    put16(out + 6, 16u << es);
    put16(out + 8, es);
    put16(out + 10, nt * 16 - (16u << es));
    size_t pos = 12 + 16 * (size_t)nt;
    for (unsigned i = 0; i < nt; i++) {
        uint8_t *d = out + 12 + 16 * i;
        memcpy(d, t[i].tag, 4);
        memcpy(out + pos, t[i].data, t[i].dlen);
        if (tag_is(&t[i], "head") && t[i].dlen >= 12) put32(out + pos + 8, 0); /* checkSumAdjustment */
        put32(d + 4, checksum(out + pos, t[i].dlen));
        put32(d + 8, (uint32_t)pos);
        put32(d + 12, (uint32_t)t[i].dlen);
        pos += (t[i].dlen + 3) & ~(size_t)3;
    }
    for (unsigned i = 0; i < nt; i++) free(t[i].built.p);
    free(t);
    free(dec);
    free(xmin);
    *out_len = total;
    return out;
fail:
    for (unsigned i = 0; i < nt; i++) free(t[i].built.p);
    free(t);
    free(dec);
    free(xmin);
    free(out);
    return NULL;
}
