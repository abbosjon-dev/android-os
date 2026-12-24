/* Nur OS — brauzer uchun DOM daraxti. Qarang: dom.h */
#include "dom.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "css.h"
#include "html_int.h"
#include "net.h"
#include "canvas.h"

#define MAX_NODES 300000

static int count_nodes(dom_t *m) { return m->nnodes; }

static char *xstrdup(const char *s) { return s ? strdup(s) : NULL; }
static char *pool_str(const hdoc_t *d, int off) { return off >= 0 ? strdup(d->pool + off) : NULL; }

/* Alohida saqlanadigan atributlar (attrs ro'yxatiga tushmaydi) */
static int special_attr(int tag, const char *nm) {
    static const char *const all[] = { "id", "class", "style", "onclick", "hidden" };
    for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); i++)
        if (!strcasecmp(nm, all[i])) return 1;
    if (tag == T_IMG && !strcasecmp(nm, "alt")) return 1;
    if (tag == T_LABEL && !strcasecmp(nm, "for")) return 1;
    if (IS_FIELD_TAG(tag) && (!strcasecmp(nm, "name") || !strcasecmp(nm, "placeholder") || !strcasecmp(nm, "value") ||
                              !strcasecmp(nm, "type") || !strcasecmp(nm, "checked")))
        return 1;
    return 0;
}

/* xa ("nom\x1fqiymat\x1e...") → attrs ro'yxati (tartib saqlanadi) */
static void import_xa(dnode_t *e, const char *xa) {
    dattr_t **tail = &e->attrs;
    while (*tail) tail = &(*tail)->next;
    for (const char *p = xa; p && *p;) {
        const char *us = strchr(p, '\x1f');
        if (!us) break;
        const char *rs = strchr(us, '\x1e');
        if (!rs) break;
        char *nm = strndup(p, (size_t)(us - p));
        if (nm && !special_attr(e->tag, nm)) {
            dattr_t *a = calloc(1, sizeof(*a));
            if (a) {
                a->name = nm;
                a->value = strndup(us + 1, (size_t)(rs - us - 1));
                *tail = a;
                tail = &a->next;
                nm = NULL;
            }
        }
        free(nm);
        p = rs + 1;
    }
}

static dnode_t *new_node(dom_t *m, int type, int tag) {
    dnode_t *n = calloc(1, sizeof(*n));
    if (!n) abort();
    n->type = type;
    n->tag = tag;
    n->a = -1;
    n->sty0 = n->sty = -1;
    n->all_next = m->all;
    m->all = n;
    m->nnodes++;
    return n;
}

static void append(dnode_t *p, dnode_t *c) {
    c->parent = p;
    c->prev = p->last;
    c->next = NULL;
    if (p->last) p->last->next = c;
    else p->first = c;
    p->last = c;
}

static void unlink_node(dnode_t *c) {
    dnode_t *p = c->parent;
    if (!p) return;
    if (c->prev) c->prev->next = c->next;
    else p->first = c->next;
    if (c->next) c->next->prev = c->prev;
    else p->last = c->prev;
    c->parent = c->prev = c->next = NULL;
}

static int is_void(int t) { return t == T_BR || t == T_HR || t == T_IMG || t == T_INPUT || t == T_SELECT || t == T_CANVAS || t == T_AUDIO; }

/* ---------- Resurslar (havola, rasm, maydon, forma) ---------- */
static int add_link(hdoc_t *d, const char *url) {
    char abs_[2048];
    url_resolve(d->base, url, abs_, sizeof(abs_));
    GROW(d->links, d->nlinks, d->clinks);
    d->links[d->nlinks] = strdup(abs_);
    return d->nlinks++;
}

static int add_img(hdoc_t *d, const char *url, int w, int h) {
    char abs_[2048];
    url_resolve(d->base, url, abs_, sizeof(abs_));
    GROW(d->imgs, d->nimgs, d->cimgs);
    himg_t *im = &d->imgs[d->nimgs];
    memset(im, 0, sizeof(*im));
    im->url = strdup(abs_);
    im->attr_w = w;
    im->attr_h = h;
    if (d->dom) d->dom->res_changed = 1;
    return d->nimgs++;
}

static int add_canvas(hdoc_t *d, int w, int h) {
    GROW(d->imgs, d->nimgs, d->cimgs);
    himg_t *im = &d->imgs[d->nimgs];
    memset(im, 0, sizeof(*im));
    im->url = strdup("");
    im->canvas = 1;
    im->attr_w = w;
    im->attr_h = h;
    if (d->dom) d->dom->res_changed = 1;
    return d->nimgs++;
}

static int add_audio(hdoc_t *d, const char *url, int flags) {
    GROW(d->imgs, d->nimgs, d->cimgs);
    himg_t *im = &d->imgs[d->nimgs];
    memset(im, 0, sizeof(*im));
    char abs_[2048];
    if (url && *url && strncasecmp(url, "data:", 5)) url_resolve(d->base, url, abs_, sizeof(abs_));
    else abs_[0] = 0;
    im->url = url && !strncasecmp(url, "data:", 5) ? strdup(url) : strdup(abs_);
    im->audio = flags | HA_AUDIO;
    html_audio_size(im);
    if (d->dom) d->dom->res_changed = 1;
    return d->nimgs++;
}

static int add_field(hdoc_t *d, const hfield_t *src) {
    GROW(d->fields, d->nfields, d->cfields);
    hfield_t *f = &d->fields[d->nfields];
    memset(f, 0, sizeof(*f));
    f->form = src ? src->form : -1;
    f->type = src ? src->type : HF_TEXT;
    f->name = xstrdup(src ? src->name : NULL);
    f->value = strdup(src && src->value ? src->value : "");
    f->placeholder = xstrdup(src ? src->placeholder : NULL);
    f->sel = -1;
    if (src) {
        f->tname = xstrdup(src->tname);
        f->checked = src->checked;
        f->rmin = src->rmin; f->rmax = src->rmax; f->rstep = src->rstep;
        if (src->nopt > 0) {
            f->opt_label = calloc((size_t)src->nopt, sizeof(char *));
            f->opt_value = calloc((size_t)src->nopt, sizeof(char *));
            if (f->opt_label && f->opt_value) {
                for (int i = 0; i < src->nopt; i++) {
                    f->opt_label[i] = strdup(src->opt_label[i]);
                    f->opt_value[i] = strdup(src->opt_value[i]);
                }
                f->nopt = src->nopt;
                f->sel = src->sel;
            }
        }
    }
    if (d->dom) d->dom->res_changed = 1;
    return d->nfields++;
}

static int add_form(hdoc_t *d, const hform_t *src) {
    GROW(d->forms, d->nforms, d->cforms);
    hform_t *f = &d->forms[d->nforms];
    f->action = strdup(src && src->action ? src->action : d->base);
    f->post = src ? src->post : 0;
    return d->nforms++;
}

/* ---------- Qurish (ops → daraxt) ---------- */
/* src hujjatidagi ops'dan tugunlar; src != dst bo'lsa resurslar dst'ga ko'chiriladi (innerHTML). */
static void build_from(dom_t *m, hdoc_t *dst, const hdoc_t *src, dnode_t *parent, dnode_t **by_op) {
    dnode_t *stk[256];
    int sp = 0;
    stk[0] = parent;
    int foreign = src != dst;
    int field_form_base = -1; /* innerHTML ichidagi formalar */
    int *form_map = foreign && src->nforms ? calloc((size_t)src->nforms, sizeof(int)) : NULL;
    for (int i = 0; foreign && i < src->nforms; i++) form_map[i] = add_form(dst, &src->forms[i]);
    (void)field_form_base;
    for (int k = 0; k < src->nops; k++) {
        const hop_t *o = &src->ops[k];
        if (o->kind == OP_TEXT) {
            dnode_t *t = new_node(m, DN_TEXT, 0);
            t->text = malloc((size_t)o->b + 1);
            memcpy(t->text, src->pool + o->a, (size_t)o->b);
            t->text[o->b] = 0;
            append(stk[sp], t);
            if (by_op) by_op[k] = t;
            continue;
        }
        int tg = o->tag;
        if (o->kind == OP_CLOSE) {
            int j = sp;
            while (j > 0 && stk[j]->tag != tg) j--;
            if (j > 0) sp = j - 1;
            continue;
        }
        /* layout bilan bir xil avtomatik yopish qoidalari */
        if (tg == T_LI || tg == T_DT || tg == T_DD) {
            for (int j = sp; j > 0; j--) {
                int tt = stk[j]->tag;
                if (tt == T_UL || tt == T_OL || tt == T_DL) break;
                if (tt == T_LI || tt == T_DT || tt == T_DD) { sp = j - 1; break; }
            }
        } else if (tg == T_TD || tg == T_TH) {
            for (int j = sp; j > 0; j--) {
                int tt = stk[j]->tag;
                if (tt == T_TR || tt == T_TABLE) break;
                if (tt == T_TD || tt == T_TH) { sp = j - 1; break; }
            }
        } else if (tg == T_TR) {
            for (int j = sp; j > 0; j--) {
                int tt = stk[j]->tag;
                if (tt == T_TABLE) break;
                if (tt == T_TR) { sp = j - 1; break; }
            }
        }
        if (html_is_block(tg) && sp > 0 && stk[sp]->tag == T_P) sp--;
        dnode_t *e = new_node(m, DN_ELEM, tg);
        e->flags = o->b;
        e->a = o->a;
        e->c = o->c;
        e->id = pool_str(src, o->id);
        e->cls = pool_str(src, o->cls);
        e->onclick = pool_str(src, o->js);
        if (tg == T_IMG && o->c >= 0) { e->text = pool_str(src, o->c); e->c = -1; }
        if (o->xa >= 0) import_xa(e, src->pool + o->xa);
        if (tg == T_LABEL) {
            if (o->c > 0) { /* for="…" — oddiy atribut sifatida */
                dattr_t *fa = calloc(1, sizeof(*fa));
                if (fa) { fa->name = strdup("for"); fa->value = strdup(src->pool + o->c - 1); fa->next = e->attrs; e->attrs = fa; }
            }
            e->c = 0;
        }
        if (foreign) {
            e->sty0 = o->sty >= 0 ? html_add_inline(dst, &src->inl[o->sty]) : -1;
            if (tg == T_A && o->a >= 0) e->a = add_link(dst, src->links[o->a]);
            else if (tg == T_CANVAS && o->a >= 0) e->a = add_canvas(dst, src->imgs[o->a].attr_w, src->imgs[o->a].attr_h);
            else if (tg == T_AUDIO && o->a >= 0) e->a = add_audio(dst, src->imgs[o->a].url, src->imgs[o->a].audio);
            else if (tg == T_IMG && o->a >= 0) {
                e->a = add_img(dst, src->imgs[o->a].url, src->imgs[o->a].attr_w, src->imgs[o->a].attr_h);
            } else if (IS_FIELD_TAG(tg) && o->a >= 0) {
                hfield_t f = src->fields[o->a];
                f.form = f.form >= 0 && form_map ? form_map[f.form] : -1;
                e->a = add_field(dst, &f);
            } else if (tg == T_FORM && o->a >= 0 && form_map) e->a = form_map[o->a];
        } else {
            e->sty0 = o->sty;
        }
        e->sty = e->sty0;
        append(stk[sp], e);
        if (by_op) by_op[k] = e;
        if (!is_void(tg) && sp < 255) stk[++sp] = e;
    }
    free(form_map);
}

dom_t *dom_build(hdoc_t *d) {
    if (d->dom) return d->dom;
    dom_t *m = calloc(1, sizeof(*m));
    if (!m) return NULL;
    d->dom = m;
    m->root = new_node(m, DN_DOC, T_OTHER);
    m->by_op = calloc((size_t)d->nops + 1, sizeof(dnode_t *));
    m->nby_op = d->nops;
    build_from(m, d, d, m->root, m->by_op);
    return m;
}

static void free_attrs(dattr_t *a) {
    while (a) {
        dattr_t *n = a->next;
        free(a->name);
        free(a->value);
        free(a);
        a = n;
    }
}

void dom_free(hdoc_t *d) {
    dom_t *m = d ? d->dom : NULL;
    if (!m) return;
    for (dnode_t *n = m->all, *nx; n; n = nx) {
        nx = n->all_next;
        free(n->text); free(n->id); free(n->cls); free(n->onclick); free(n->style);
        free_attrs(n->attrs);
        free(n);
    }
    free(m->by_op);
    free(m);
    d->dom = NULL;
}

dnode_t *dom_node_at(hdoc_t *d, int op) {
    dom_t *m = d->dom;
    if (!m || op < 0 || op >= m->nby_op) return NULL;
    return m->by_op[op];
}

dnode_t *dom_find_res(hdoc_t *d, int kind, int idx) {
    dom_t *m = d->dom;
    if (!m) return NULL;
    for (int i = 0; i < m->nby_op; i++) {
        dnode_t *n = m->by_op[i];
        if (!n || n->type != DN_ELEM || n->a != idx) continue;
        if (kind == DOM_RES_FORM && n->tag == T_FORM) return n;
        if (kind == DOM_RES_FIELD && IS_FIELD_TAG(n->tag)) return n;
    }
    return NULL;
}

/* ---------- Yozish (daraxt → ops) ---------- */
static void style_resolve(hdoc_t *d, dnode_t *n) {
    if (!n->sty_dirty) return;
    n->sty_dirty = 0;
    if (!n->style || !n->style[0]) { n->sty = n->sty0; return; }
    css_decl_t dc;
    memset(&dc, 0, sizeof(dc));
    if (n->sty0 >= 0) dc = d->inl[n->sty0];
    css_decl_t js;
    memset(&js, 0, sizeof(js));
    css_parse_decls(n->style, (int)strlen(n->style), &js);
    css_decl_merge(&dc, &js);
    if (n->sty >= 0 && n->sty != n->sty0) d->inl[n->sty] = dc; /* o'z katagini qayta ishlatamiz */
    else n->sty = html_add_inline(d, &dc);
}

/* Barcha atributlar (selektorlar uchun): "nom\x1fqiymat\x1e..." (malloc) */
static char *ser_attrs(hdoc_t *d, const dnode_t *n) {
    size_t len = 0, cap = 64;
    char *b = malloc(cap);
    if (!b) return NULL;
    b[0] = 0;
    static const char *const sp[] = { "href", "src", "alt", "name", "type", "value", "placeholder", "checked", "hidden", "for" };
    const dattr_t *a = n->attrs;
    size_t si = 0;
    for (;;) {
        const char *nm, *v;
        char *tmp = NULL;
        if (a) { nm = a->name; v = a->value; a = a->next; }
        else if (si < sizeof(sp) / sizeof(sp[0])) {
            nm = sp[si++];
            if (!special_attr(n->tag, nm) && strcmp(nm, "hidden")) continue;
            tmp = dom_get_attr(d, n, nm);
            if (!tmp) continue;
            v = tmp;
        } else break;
        if (!nm) { free(tmp); continue; }
        if (!v) v = "";
        size_t nl = strlen(nm), vl = strlen(v);
        if (len + nl + vl + 3 > 65536) { free(tmp); break; }
        if (len + nl + vl + 3 > cap) {
            cap = (len + nl + vl + 3) * 2;
            char *nb = realloc(b, cap);
            if (!nb) { free(tmp); break; }
            b = nb;
        }
        for (size_t i = 0; i < nl; i++) b[len++] = nm[i] == '\x1f' || nm[i] == '\x1e' ? '_' : (char)tolower((unsigned char)nm[i]);
        b[len++] = '\x1f';
        for (size_t i = 0; i < vl; i++) b[len++] = v[i] == '\x1f' || v[i] == '\x1e' ? ' ' : v[i];
        b[len++] = '\x1e';
        b[len] = 0;
        free(tmp);
    }
    return b;
}

static int str_pool(hdoc_t *d, const char *s) { return s ? html_pool_add(d, s, (int)strlen(s)) : -1; }

static void emit(hdoc_t *d, dnode_t *n, dnode_t **by_op, int cap) {
    for (dnode_t *c = n->first; c; c = c->next) {
        if (d->nops >= cap) return;
        if (c->type == DN_TEXT) {
            int len = c->text ? (int)strlen(c->text) : 0;
            if (!len) continue;
            by_op[d->nops] = c;
            html_op(d, OP_TEXT, 0, html_pool_add(d, c->text, len), len, 0);
            continue;
        }
        if (c->type != DN_ELEM) continue;
        style_resolve(d, c);
        int idx = d->nops;
        int cc = c->c;
        if (c->tag == T_IMG) cc = str_pool(d, c->text);
        if (c->tag == T_LABEL) {
            cc = 0;
            for (const dattr_t *a = c->attrs; a; a = a->next)
                if (!strcasecmp(a->name, "for") && a->value && a->value[0]) { cc = str_pool(d, a->value) + 1; break; }
        }
        html_op(d, OP_OPEN, c->tag, c->a, c->flags, cc);
        if (d->nops == idx) return;
        hop_t *o = &d->ops[idx];
        o->id = str_pool(d, c->id);
        o->cls = str_pool(d, c->cls);
        o->js = str_pool(d, c->onclick);
        o->sty = c->sty;
        {
            char *xa = ser_attrs(d, c);
            if (xa && *xa) o->xa = html_pool_add(d, xa, (int)strlen(xa));
            free(xa);
        }
        by_op[idx] = c;
        if (is_void(c->tag)) continue;
        emit(d, c, by_op, cap);
        html_op(d, OP_CLOSE, c->tag, 0, 0, 0);
    }
}

int dom_sync(hdoc_t *d) {
    dom_t *m = d->dom;
    if (!m || !m->dirty) return 0;
    m->dirty = 0;
    /* yangi pool: eski matnlar qolib ketib, xotira o'smasin */
    free(d->pool);
    d->pool = NULL;
    d->plen = d->pcap = 0;
    d->nops = 0;
    int cap = count_nodes(m) * 2 + 16;
    free(m->by_op);
    m->by_op = calloc((size_t)cap + 1, sizeof(dnode_t *));
    emit(d, m->root, m->by_op, cap);
    m->nby_op = d->nops;
    d->plen0 = d->plen;
    free(d->ostyle_ok);  /* uslub keshi ops indekslariga bog'langan */
    d->ostyle_ok = NULL;
    d->nbox = 0;         /* eski qutilar eski pool'ga ishora qiladi */
    return 1;
}

/* ---------- Yaratish va o'zgartirish ---------- */
static void touch(hdoc_t *d) { if (d->dom) d->dom->dirty = 1; }

static int too_many(hdoc_t *d) {
    static int warned;
    int n = count_nodes(d->dom);
    if (n < MAX_NODES) return 0;
    if (!warned) { fprintf(stderr, "dom: tugunlar juda ko'p\n"); warned = 1; }
    return 1;
}

dnode_t *dom_create_element(hdoc_t *d, const char *tagname) {
    if (!d->dom || too_many(d)) return NULL;
    char low[24];
    int n = 0;
    for (; tagname[n] && n < 23; n++) low[n] = (char)tolower((unsigned char)tagname[n]);
    low[n] = 0;
    int tg = html_lookup_tag(low, n);
    if (tg == T_OTHER) tg = T_SPAN; /* noma'lum teglar — oddiy matn konteyneri */
    dnode_t *e = new_node(d->dom, DN_ELEM, tg);
    if IS_FIELD_TAG(tg) {
        hfield_t f = { .form = -1, .sel = -1,
                       .type = tg == T_TEXTAREA ? HF_TEXTAREA : tg == T_BUTTON ? HF_BUTTON : tg == T_SELECT ? HF_SELECT : HF_TEXT };
        e->a = add_field(d, &f);
    }
    if (tg == T_CANVAS) e->a = add_canvas(d, 300, 150);
    if (tg == T_AUDIO) e->a = add_audio(d, "", 0);
    return e;
}

dnode_t *dom_create_text(hdoc_t *d, const char *text) {
    if (!d->dom || too_many(d)) return NULL;
    dnode_t *t = new_node(d->dom, DN_TEXT, 0);
    t->text = strdup(text ? text : "");
    return t;
}

static dattr_t *attr_copy(const dattr_t *a) {
    dattr_t *h = NULL, **tail = &h;
    for (; a; a = a->next) {
        dattr_t *c = calloc(1, sizeof(*c));
        c->name = strdup(a->name);
        c->value = strdup(a->value);
        *tail = c;
        tail = &c->next;
    }
    return h;
}

dnode_t *dom_clone(hdoc_t *d, dnode_t *n, int deep) {
    if (!d->dom || !n || n->type == DN_DOC || too_many(d)) return NULL;
    dnode_t *c = new_node(d->dom, n->type, n->tag);
    c->flags = n->flags;
    c->a = n->a;
    c->c = n->c;
    c->text = xstrdup(n->text);
    c->id = xstrdup(n->id);
    c->cls = xstrdup(n->cls);
    c->onclick = xstrdup(n->onclick);
    c->style = xstrdup(n->style);
    c->sty0 = n->sty0;
    c->sty = n->sty0;
    c->sty_dirty = c->style != NULL;
    c->attrs = attr_copy(n->attrs);
    if (n->type == DN_ELEM && IS_FIELD_TAG(n->tag) && n->a >= 0)
        c->a = add_field(d, &d->fields[n->a]);
    if (n->type == DN_ELEM && n->tag == T_CANVAS && n->a >= 0 && n->a < d->nimgs)
        c->a = add_canvas(d, d->imgs[n->a].attr_w, d->imgs[n->a].attr_h);
    if (n->type == DN_ELEM && n->tag == T_AUDIO && n->a >= 0 && n->a < d->nimgs)
        c->a = add_audio(d, d->imgs[n->a].url, d->imgs[n->a].audio);
    if (deep)
        for (dnode_t *k = n->first; k; k = k->next) {
            dnode_t *kc = dom_clone(d, k, 1);
            if (kc) append(c, kc);
        }
    return c;
}

int dom_insert(hdoc_t *d, dnode_t *parent, dnode_t *child, dnode_t *ref) {
    if (!parent || !child || child->type == DN_DOC || parent->type == DN_TEXT) return -1;
    for (dnode_t *p = parent; p; p = p->parent)
        if (p == child) return -1; /* o'zining ichiga */
    if (ref && ref->parent != parent) return -1;
    if (ref == child) return 0;
    unlink_node(child);
    if (!ref) append(parent, child);
    else {
        child->parent = parent;
        child->next = ref;
        child->prev = ref->prev;
        if (ref->prev) ref->prev->next = child;
        else parent->first = child;
        ref->prev = child;
    }
    touch(d);
    return 0;
}

void dom_remove(hdoc_t *d, dnode_t *n) {
    if (!n || !n->parent) return;
    unlink_node(n);
    touch(d);
}

void dom_remove_children(hdoc_t *d, dnode_t *n) {
    while (n->first) unlink_node(n->first);
    touch(d);
}

/* ---------- Matn ---------- */
const char *dom_tag_name(const dnode_t *n) {
    if (n->type == DN_TEXT) return "#text";
    if (n->type == DN_DOC) return "#document";
    static char buf[24];
    const char *t = tag_names[n->tag];
    int i = 0;
    for (; t[i] && i < 23; i++) buf[i] = (char)toupper((unsigned char)t[i]);
    buf[i] = 0;
    return buf;
}

typedef struct { char *s; size_t n, cap; } sbuf_t;

static void sb_add(sbuf_t *b, const char *s, size_t n) {
    if (b->n + n + 1 > b->cap) {
        size_t nc = (b->cap ? b->cap * 2 : 256);
        while (nc < b->n + n + 1) nc *= 2;
        char *p = realloc(b->s, nc);
        if (!p) abort();
        b->s = p;
        b->cap = nc;
    }
    memcpy(b->s + b->n, s, n);
    b->n += n;
    b->s[b->n] = 0;
}
static void sb_str(sbuf_t *b, const char *s) { sb_add(b, s, strlen(s)); }

static void text_rec(const dnode_t *n, sbuf_t *b) {
    for (const dnode_t *c = n->first; c; c = c->next) {
        if (c->type == DN_TEXT) { if (c->text) sb_str(b, c->text); }
        else text_rec(c, b);
    }
}

char *dom_text_content(const dnode_t *n) {
    if (n->type == DN_TEXT) return strdup(n->text ? n->text : "");
    sbuf_t b = { 0 };
    sb_add(&b, "", 0);
    text_rec(n, &b);
    return b.s;
}

void dom_set_text_content(hdoc_t *d, dnode_t *n, const char *text) {
    if (n->type == DN_TEXT) {
        free(n->text);
        n->text = strdup(text ? text : "");
        touch(d);
        return;
    }
    dom_remove_children(d, n);
    if (text && *text) {
        dnode_t *t = dom_create_text(d, text);
        if (t) append(n, t);
    }
    touch(d);
}

static void esc(sbuf_t *b, const char *s, int attr) {
    for (; s && *s; s++) {
        if (*s == '<') sb_str(b, "&lt;");
        else if (*s == '>') sb_str(b, "&gt;");
        else if (*s == '&') sb_str(b, "&amp;");
        else if (attr && *s == '"') sb_str(b, "&quot;");
        else sb_add(b, s, 1);
    }
}

static void attr_out(sbuf_t *b, const char *name, const char *v) {
    if (!v) return;
    sb_str(b, " ");
    sb_str(b, name);
    sb_str(b, "=\"");
    esc(b, v, 1);
    sb_str(b, "\"");
}

static void html_rec(hdoc_t *d, const dnode_t *n, sbuf_t *b) {
    if (n->type == DN_TEXT) { esc(b, n->text, 0); return; }
    if (n->type == DN_ELEM) {
        const char *t = tag_names[n->tag];
        sb_str(b, "<");
        sb_str(b, t);
        attr_out(b, "id", n->id);
        attr_out(b, "class", n->cls);
        attr_out(b, "style", n->style);
        if (n->tag == T_A && n->a >= 0 && n->a < d->nlinks) attr_out(b, "href", d->links[n->a]);
        if (n->tag == T_IMG && n->a >= 0 && n->a < d->nimgs) attr_out(b, "src", d->imgs[n->a].url);
        if (n->flags & F_HIDDEN) sb_str(b, " hidden");
        for (const dattr_t *a = n->attrs; a; a = a->next) attr_out(b, a->name, a->value);
        sb_str(b, ">");
        if (is_void(n->tag)) return;
    }
    for (const dnode_t *c = n->first; c; c = c->next) html_rec(d, c, b);
    if (n->type == DN_ELEM) {
        sb_str(b, "</");
        sb_str(b, tag_names[n->tag]);
        sb_str(b, ">");
    }
}

char *dom_inner_html(hdoc_t *d, const dnode_t *n, int outer) {
    sbuf_t b = { 0 };
    sb_add(&b, "", 0);
    if (outer) html_rec(d, n, &b);
    else
        for (const dnode_t *c = n->first; c; c = c->next) html_rec(d, c, &b);
    return b.s;
}

void dom_set_inner_html(hdoc_t *d, dnode_t *n, const char *html) {
    if (!d->dom || n->type == DN_TEXT) return;
    dom_remove_children(d, n);
    if (html && *html) {
        hdoc_t *t = html_parse(html, (int)strlen(html), d->base, "text/html");
        if (t) {
            build_from(d->dom, d, t, n, NULL);
            html_free(t);
        }
    }
    touch(d);
}

/* ---------- Atributlar ---------- */
static dattr_t **attr_slot(dnode_t *n, const char *name) {
    dattr_t **p = &n->attrs;
    while (*p && strcasecmp((*p)->name, name)) p = &(*p)->next;
    return p;
}

void dom_set_class(hdoc_t *d, dnode_t *n, const char *cls) {
    free(n->cls);
    n->cls = cls && *cls ? strdup(cls) : NULL;
    touch(d);
}

void dom_set_id(hdoc_t *d, dnode_t *n, const char *id) {
    free(n->id);
    n->id = id && *id ? strdup(id) : NULL;
    touch(d);
}

void dom_set_hidden(hdoc_t *d, dnode_t *n, int hidden) {
    int f = hidden ? (n->flags | F_HIDDEN) : (n->flags & ~F_HIDDEN);
    if (f != n->flags) { n->flags = f; touch(d); }
}

/* checkbox/radio holati; radio yoqilsa — shu formadagi shu nomli boshqalari o'chadi */
void dom_set_checked(hdoc_t *d, dnode_t *n, int on) {
    if (n->type != DN_ELEM || n->tag != T_INPUT || n->a < 0 || n->a >= d->nfields) return;
    hfield_t *f = &d->fields[n->a];
    if (!HF_IS_CHECK(f->type)) return;
    on = !!on;
    if (on && f->type == HF_RADIO && f->name)
        for (int i = 0; i < d->nfields; i++) {
            hfield_t *g = &d->fields[i];
            if (i != n->a && g->type == HF_RADIO && g->form == f->form && g->name && !strcmp(g->name, f->name)) g->checked = 0;
        }
    if (f->checked != on || on) { f->checked = on; touch(d); }
}

/* <select> variantlari JSON: [[matn, qiymat], ...] */
static void json_str(char **b, size_t *len, size_t *cap, const char *s) {
    for (const char *p = "\""; ; p = NULL) {
        const char *src = p ? p : s;
        for (; *src; src++) {
            char tmp[8];
            const char *add = tmp;
            unsigned char ch = (unsigned char)*src;
            if (p) { tmp[0] = '"'; tmp[1] = 0; }
            else if (ch == '"' || ch == '\\') { tmp[0] = '\\'; tmp[1] = (char)ch; tmp[2] = 0; }
            else if (ch < 32) snprintf(tmp, sizeof(tmp), "\\u%04x", ch);
            else { tmp[0] = (char)ch; tmp[1] = 0; }
            size_t al = strlen(add);
            if (*len + al + 1 > *cap) { *cap = (*cap + al) * 2 + 64; *b = realloc(*b, *cap); if (!*b) return; }
            memcpy(*b + *len, add, al);
            *len += al;
            (*b)[*len] = 0;
            if (p) break;
        }
        if (!p) { /* yopuvchi qo'shtirnoq */
            if (*len + 2 > *cap) { *cap = *cap * 2 + 64; *b = realloc(*b, *cap); if (!*b) return; }
            (*b)[(*len)++] = '"';
            (*b)[*len] = 0;
            return;
        }
    }
}

static char *opts_json(const hfield_t *f) {
    size_t len = 1, cap = 256;
    char *b = malloc(cap);
    if (!b) return NULL;
    b[0] = '[';
    b[1] = 0;
    for (int i = 0; i < f->nopt && b; i++) {
        const char *sep = i ? ",[" : "[";
        for (const char *q = sep; *q && b; q++) { if (len + 2 > cap) { cap *= 2; b = realloc(b, cap); if (!b) break; } b[len++] = *q; b[len] = 0; }
        if (!b) break;
        json_str(&b, &len, &cap, f->opt_label[i]);
        if (!b) break;
        if (len + 2 > cap) { cap *= 2; b = realloc(b, cap); if (!b) break; }
        b[len++] = ',';
        b[len] = 0;
        json_str(&b, &len, &cap, f->opt_value[i]);
        if (!b) break;
        if (len + 2 > cap) { cap *= 2; b = realloc(b, cap); if (!b) break; }
        b[len++] = ']';
        b[len] = 0;
    }
    if (!b) return NULL;
    if (len + 2 > cap) { cap += 4; char *nb = realloc(b, cap); if (!nb) { free(b); return NULL; } b = nb; }
    b[len++] = ']';
    b[len] = 0;
    return b;
}

char *dom_get_attr(hdoc_t *d, const dnode_t *n, const char *name) {
    if (n->type != DN_ELEM) return NULL;
    if (!strcasecmp(name, "id")) return xstrdup(n->id);
    if (!strcasecmp(name, "class")) return xstrdup(n->cls);
    if (!strcasecmp(name, "style")) return xstrdup(n->style);
    if (!strcasecmp(name, "onclick")) return xstrdup(n->onclick);
    if (!strcasecmp(name, "hidden")) return n->flags & F_HIDDEN ? strdup("") : NULL;
    /* href/src: asl yozuv (attrs) — getAttribute; "\x01href" — to'liq manzil (xususiyat) */
    int abs = name[0] == '\x01' && (!strcasecmp(name + 1, "href") || !strcasecmp(name + 1, "src"));
    if (abs) name++;
    if (!strcasecmp(name, "href") && n->tag == T_A) {
        dattr_t *r = abs ? NULL : *attr_slot((dnode_t *)n, "href");
        if (r) return strdup(r->value);
        return n->a >= 0 && n->a < d->nlinks ? strdup(d->links[n->a]) : NULL;
    }
    if (!strcasecmp(name, "src") && n->tag == T_IMG) {
        dattr_t *r = abs ? NULL : *attr_slot((dnode_t *)n, "src");
        if (r) return strdup(r->value);
        return n->a >= 0 && n->a < d->nimgs ? strdup(d->imgs[n->a].url) : NULL;
    }
    if (!strcasecmp(name, "alt") && n->tag == T_IMG) return xstrdup(n->text);
    if (!strcasecmp(name, "src") && n->tag == T_AUDIO && n->a >= 0 && n->a < d->nimgs) {
        dattr_t *r = abs ? NULL : *attr_slot((dnode_t *)n, "src");
        if (r) return strdup(r->value);
        return d->imgs[n->a].url[0] ? strdup(d->imgs[n->a].url) : NULL;
    }
    if (IS_FIELD_TAG(n->tag) && n->a >= 0 && n->a < d->nfields) {
        hfield_t *f = &d->fields[n->a];
        if (!strcasecmp(name, "name")) return xstrdup(f->name);
        if (!strcasecmp(name, "placeholder")) return xstrdup(f->placeholder);
        if (!strcasecmp(name, "value")) return xstrdup(f->value);
        if (!strcasecmp(name, "type")) {
            if (f->tname) return xstrdup(f->tname);
            if (n->tag == T_BUTTON) return strdup(f->type == HF_BUTTON ? "button" : "submit");
            if (n->tag == T_INPUT) {
                static const char *const tn[] = { "text", "password", "hidden", "submit", NULL, "button", "checkbox", "radio",
                                                  NULL, "range" };
                return f->type != HF_TEXT && f->type >= 0 && f->type < 10 && tn[f->type] ? strdup(tn[f->type]) : NULL;
            }
            if (n->tag == T_SELECT) return strdup("select-one");
        }
        if (!strcasecmp(name, "checked") && HF_IS_CHECK(f->type)) return f->checked ? strdup("") : NULL;
        if (f->type == HF_SELECT && !strcmp(name, "\x01si")) {
            char b[16];
            snprintf(b, sizeof(b), "%d", f->sel);
            return strdup(b);
        }
        if (f->type == HF_SELECT && !strcmp(name, "\x01opts")) return opts_json(f);
    }
    dattr_t *a = *attr_slot((dnode_t *)n, name);
    return a ? strdup(a->value) : NULL;
}

void dom_set_attr(hdoc_t *d, dnode_t *n, const char *name, const char *v) {
    if (n->type != DN_ELEM || !name) return;
    if (!v) v = "";
    if (!strcasecmp(name, "id")) { dom_set_id(d, n, v); return; }
    if (!strcasecmp(name, "class")) { dom_set_class(d, n, v); return; }
    if (!strcasecmp(name, "style")) {
        free(n->style);
        n->style = strdup(v);
        n->sty0 = -1; /* style="" butunlay almashtirildi */
        n->sty_dirty = 1;
        touch(d);
        return;
    }
    if (!strcasecmp(name, "onclick")) { free(n->onclick); n->onclick = strdup(v); touch(d); return; }
    if (!strcasecmp(name, "hidden")) { dom_set_hidden(d, n, 1); return; }
    if (!strcasecmp(name, "href") && n->tag == T_A) { n->a = add_link(d, v); touch(d); }
    if (!strcasecmp(name, "src") && n->tag == T_IMG) { n->a = add_img(d, v, 0, 0); touch(d); }
    if (!strcasecmp(name, "alt") && n->tag == T_IMG) { free(n->text); n->text = strdup(v); touch(d); return; }
    if (n->tag == T_AUDIO && n->a >= 0 && n->a < d->nimgs) {
        himg_t *im = &d->imgs[n->a];
        if (!strcasecmp(name, "src")) {
            char abs_[2048];
            if (!strncasecmp(v, "data:", 5)) { free(im->url); im->url = strdup(v); }
            else { url_resolve(d->base, v, abs_, sizeof(abs_)); free(im->url); im->url = strdup(v[0] ? abs_ : ""); }
            im->src_gen++;
            d->dom->res_changed = 1;
        }
        int f = html_audio_flag(name);
        if (f && !(im->audio & f)) { im->audio |= f; html_audio_size(im); d->dom->res_changed = 1; touch(d); }
    }
    if (IS_FIELD_TAG(n->tag) && n->a >= 0 && n->a < d->nfields) {
        hfield_t *f = &d->fields[n->a];
        if (!strcasecmp(name, "name")) { free(f->name); f->name = strdup(v); return; }
        if (!strcasecmp(name, "placeholder")) { free(f->placeholder); f->placeholder = strdup(v); d->dom->res_changed = 1; touch(d); return; }
        if (!strcasecmp(name, "value")) { free(f->value); f->value = strdup(v); d->dom->res_changed = 1; touch(d); return; }
        if (!strcasecmp(name, "type")) {
            int ty = !strcasecmp(v, "password") ? HF_PASSWORD : !strcasecmp(v, "hidden") ? HF_HIDDEN :
                     !strcasecmp(v, "submit") ? HF_SUBMIT : !strcasecmp(v, "button") ? HF_BUTTON :
                     !strcasecmp(v, "checkbox") ? HF_CHECKBOX : !strcasecmp(v, "radio") ? HF_RADIO : HF_TEXT;
            if (n->tag == T_INPUT) {
                if (HF_IS_CHECK(ty) && !HF_IS_CHECK(f->type) && (!f->value || !f->value[0])) { free(f->value); f->value = strdup("on"); }
                f->type = ty;
                free(f->tname);
                f->tname = strdup(v);
                d->dom->res_changed = 1;
                touch(d);
            }
            return;
        }
        if (!strcasecmp(name, "checked") && HF_IS_CHECK(f->type)) {
            dom_set_checked(d, n, 1);
            return;
        }
        if (f->type == HF_SELECT && !strcmp(name, "\x01si")) {
            int i = atoi(v);
            html_select_set(f, i >= -1 && i < f->nopt ? i : -1);
            d->dom->res_changed = 1;
            touch(d);
            return;
        }
    }
    if (n->tag == T_CANVAS && (!strcasecmp(name, "width") || !strcasecmp(name, "height")) && n->a >= 0 && n->a < d->nimgs) {
        himg_t *im = &d->imgs[n->a];
        int x = atoi(v);
        if (x < 0 || x > 16384) x = name[0] == 'w' || name[0] == 'W' ? 300 : 150;
        if (name[0] == 'w' || name[0] == 'W') im->attr_w = x;
        else im->attr_h = x;
        if (im->cv) canvas_resize(im->cv, im->attr_w, im->attr_h);
        touch(d);
    }
    if (n->tag == T_IMG && (!strcasecmp(name, "width") || !strcasecmp(name, "height")) && n->a >= 0 && n->a < d->nimgs) {
        if (name[0] == 'w' || name[0] == 'W') d->imgs[n->a].attr_w = atoi(v);
        else d->imgs[n->a].attr_h = atoi(v);
        touch(d);
    }
    dattr_t **p = attr_slot(n, name);
    if (*p) { free((*p)->value); (*p)->value = strdup(v); return; }
    dattr_t *a = calloc(1, sizeof(*a));
    a->name = strdup(name);
    for (char *c = a->name; *c; c++) *c = (char)tolower((unsigned char)*c);
    a->value = strdup(v);
    *p = a;
}

void dom_remove_attr(hdoc_t *d, dnode_t *n, const char *name) {
    if (n->type != DN_ELEM) return;
    if (!strcasecmp(name, "id")) { dom_set_id(d, n, NULL); return; }
    if (!strcasecmp(name, "class")) { dom_set_class(d, n, NULL); return; }
    if (!strcasecmp(name, "style")) { free(n->style); n->style = NULL; n->sty0 = -1; n->sty_dirty = 1; touch(d); return; }
    if (!strcasecmp(name, "hidden")) { dom_set_hidden(d, n, 0); return; }
    if (!strcasecmp(name, "onclick")) { free(n->onclick); n->onclick = NULL; return; }
    if (!strcasecmp(name, "href") && n->tag == T_A) { n->a = -1; touch(d); return; }
    if (n->tag == T_AUDIO && n->a >= 0 && n->a < d->nimgs) {
        himg_t *im = &d->imgs[n->a];
        int f = html_audio_flag(name);
        if (f && (im->audio & f)) { im->audio &= ~f; html_audio_size(im); d->dom->res_changed = 1; touch(d); }
        if (!strcasecmp(name, "src") && im->url[0]) { free(im->url); im->url = strdup(""); im->src_gen++; d->dom->res_changed = 1; }
    }
    if (!strcasecmp(name, "checked") && n->tag == T_INPUT && n->a >= 0 && n->a < d->nfields && HF_IS_CHECK(d->fields[n->a].type)) {
        dom_set_checked(d, n, 0);
        return;
    }
    dattr_t **p = attr_slot(n, name);
    if (*p) {
        dattr_t *a = *p;
        *p = a->next;
        a->next = NULL;
        free_attrs(a);
    }
}

/* ---------- Inline uslub ---------- */
/* style matnidan "prop: qiymat" ni topadi. */
static int style_find(const char *st, const char *prop, int *vs, int *ve, int *ds, int *de) {
    if (!st) return 0;
    size_t pl = strlen(prop);
    const char *p = st;
    while (*p) {
        const char *s = p;
        while (*p && *p != ';') p++;
        const char *e = p;
        const char *k = s;
        while (k < e && isspace((unsigned char)*k)) k++;
        const char *ke = k;
        while (ke < e && *ke != ':') ke++;
        const char *kk = ke;
        while (kk > k && isspace((unsigned char)kk[-1])) kk--;
        if ((size_t)(kk - k) == pl && !strncasecmp(k, prop, pl) && ke < e) {
            const char *v = ke + 1;
            while (v < e && isspace((unsigned char)*v)) v++;
            const char *ve_ = e;
            while (ve_ > v && isspace((unsigned char)ve_[-1])) ve_--;
            *vs = (int)(v - st); *ve = (int)(ve_ - st);
            *ds = (int)(s - st); *de = (int)(*p ? p + 1 - st : p - st);
            return 1;
        }
        if (*p) p++;
    }
    return 0;
}

char *dom_style_get(const dnode_t *n, const char *prop) {
    int vs, ve, ds, de;
    if (!style_find(n->style, prop, &vs, &ve, &ds, &de)) return strdup("");
    char *r = malloc((size_t)(ve - vs) + 1);
    memcpy(r, n->style + vs, (size_t)(ve - vs));
    r[ve - vs] = 0;
    return r;
}

void dom_style_set(hdoc_t *d, dnode_t *n, const char *prop, const char *value) {
    if (n->type != DN_ELEM || !prop || strpbrk(prop, ";:{}") || (value && strpbrk(value, ";{}"))) return;
    sbuf_t b = { 0 };
    sb_add(&b, "", 0);
    int vs, ve, ds, de;
    const char *st = n->style ? n->style : "";
    if (style_find(st, prop, &vs, &ve, &ds, &de)) {
        sb_add(&b, st, (size_t)ds);
        sb_str(&b, st + de);
    } else sb_str(&b, st);
    /* oxiridagi bo'sh joy va ; */
    while (b.n > 0 && (isspace((unsigned char)b.s[b.n - 1]) || b.s[b.n - 1] == ';')) b.s[--b.n] = 0;
    if (value && *value) {
        if (b.n) sb_str(&b, "; ");
        sb_str(&b, prop);
        sb_str(&b, ": ");
        sb_str(&b, value);
    }
    free(n->style);
    n->style = b.s;
    n->sty_dirty = 1;
    touch(d);
}

/* ---------- Qidirish ---------- */
/* Selektor elementlari uchun vaqtinchalik matnlar (atributlar) */
static char *arena[512];
static int narena;
static void arena_reset(void) {
    for (int i = 0; i < narena; i++) free(arena[i]);
    narena = 0;
}

static hdoc_t *chain_doc;
static int chain_need;
static int dn_prev(const css_elem_t *self, css_elem_t *out);

static void dn_elem(const dnode_t *e, css_elem_t *o) {
    *o = (css_elem_t){ .tag = tag_names[e->tag], .id = e->id, .cls = e->cls };
    int need = chain_need;
    hdoc_t *d = chain_doc;
    if (!need) return;
    if ((need & CSS_NEED_ATTR) && d && narena < 512) {
        char *a = ser_attrs(d, e);
        if (a) { arena[narena++] = a; o->attrs = a; }
    }
    if (need & (CSS_NEED_POS | CSS_NEED_PREV)) {
        const dnode_t *par = e->parent;
        int i = 0, ti = 0, c = 0, tc = 0;
        if (par) {
            for (const dnode_t *s = par->first; s; s = s->next) {
                if (s->type != DN_ELEM) continue;
                c++;
                if (s->tag == e->tag) tc++;
                if (s == e) { i = c; ti = tc; }
            }
        }
        o->idx = i; o->cnt = c; o->tidx = ti; o->tcnt = tc;
        o->node = e;
        o->prev = dn_prev;
    }
    if (need & CSS_NEED_STATE) {
        int empty = 1;
        for (const dnode_t *s = e->first; s && empty; s = s->next)
            if (s->type == DN_ELEM || (s->text && s->text[0])) empty = 0;
        if (empty) o->st |= CSS_ST_EMPTY;
        if (e->tag == T_HTML || (e->parent && e->parent->type == DN_DOC)) o->st |= CSS_ST_ROOT;
        if (e->tag == T_A && e->a >= 0) o->st |= CSS_ST_LINK;
        if (d && IS_FIELD_TAG(e->tag) && e->a >= 0 && e->a < d->nfields) {
            const hfield_t *f = &d->fields[e->a];
            o->st |= CSS_ST_FORM;
            if (HF_IS_CHECK(f->type) && f->checked) o->st |= CSS_ST_CHECKED;
            if (e->a == d->focus_field) o->st |= CSS_ST_FOCUS;
            if (*attr_slot((dnode_t *)e, "disabled")) o->st |= CSS_ST_DISABLED;
        }
    }
}

static int dn_prev(const css_elem_t *self, css_elem_t *out) {
    const dnode_t *n = self->node;
    if (!n) return 0;
    for (const dnode_t *p = n->prev; p; p = p->prev)
        if (p->type == DN_ELEM) { dn_elem(p, out); return 1; }
    return 0;
}

static int chain_of(const dnode_t *n, css_elem_t *ch, int max) {
    const dnode_t *st[64];
    int k = 0;
    arena_reset();
    for (const dnode_t *p = n; p && p->type == DN_ELEM && k < 64; p = p->parent) st[k++] = p;
    if (k > max) k = max;
    for (int i = 0; i < k; i++) dn_elem(st[k - 1 - i], &ch[i]);
    return k;
}

static int walk(hdoc_t *d, dnode_t *n, const css_sel_t *s, int (*cb)(dnode_t *, void *), void *ud) {
    for (dnode_t *c = n->first; c; c = c->next) {
        if (c->type != DN_ELEM) continue;
        css_elem_t ch[64];
        int k = chain_of(c, ch, 64);
        if (css_sel_match(s, ch, k) && !cb(c, ud)) return 0;
        if (!walk(d, c, s, cb, ud)) return 0;
    }
    return 1;
}

int dom_query(hdoc_t *d, dnode_t *root, const char *selector, int (*cb)(dnode_t *, void *), void *ud) {
    css_sel_t *s = css_sel_compile(selector);
    if (!s) return -1;
    chain_doc = d;
    chain_need = css_sel_need(s);
    walk(d, root, s, cb, ud);
    arena_reset();
    css_sel_free(s);
    return 0;
}

int dom_matches(hdoc_t *d, dnode_t *n, const char *selector) {
    if (n->type != DN_ELEM) return 0;
    css_sel_t *s = css_sel_compile(selector);
    if (!s) return -1;
    chain_doc = d;
    chain_need = css_sel_need(s);
    css_elem_t ch[64];
    int k = chain_of(n, ch, 64);
    int r = css_sel_match(s, ch, k);
    arena_reset();
    css_sel_free(s);
    return r;
}

static dnode_t *find_id(dnode_t *n, const char *id) {
    for (dnode_t *c = n->first; c; c = c->next) {
        if (c->type != DN_ELEM) continue;
        if (c->id && !strcmp(c->id, id)) return c;
        dnode_t *r = find_id(c, id);
        if (r) return r;
    }
    return NULL;
}

dnode_t *dom_by_id(hdoc_t *d, const char *id) { return d->dom && id && *id ? find_id(d->dom->root, id) : NULL; }

static dnode_t *find_tag(dnode_t *n, int tag) {
    for (dnode_t *c = n->first; c; c = c->next) {
        if (c->type != DN_ELEM) continue;
        if (c->tag == tag) return c;
        dnode_t *r = find_tag(c, tag);
        if (r) return r;
    }
    return NULL;
}

dnode_t *dom_body(hdoc_t *d) {
    if (!d->dom) return NULL;
    dnode_t *b = find_tag(d->dom->root, T_BODY);
    if (b) return b;
    /* <body> yo'q sahifa: ildizga yangi body qo'shmaymiz — ildizning o'zi */
    return d->dom->root;
}
