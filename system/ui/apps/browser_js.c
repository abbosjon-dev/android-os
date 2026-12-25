/* Nur OS — brauzer uchun JavaScript (QuickJS). Qarang: browser_js.h */
#include "browser_js.h"
#include "browser_audio.h"
#include "webaudio.h"

extern const char webaudio_js[]; /* webaudio_js.c (webaudio.js dan yaratiladi) */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <pthread.h>
#include <poll.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>

#include "../html_int.h"
#include <math.h>

#include "../cookies.h"
#include "../webstore.h"
#include "../net.h"
#include "../canvas.h"
#include "../css.h"
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wcast-function-type"
#include "quickjs.h"
#pragma GCC diagnostic pop

#define JS_MEM_LIMIT   (64u << 20)
#define JS_STACK       (512u << 10)
#define SCRIPT_BUDGET  0.5   /* soniya: bitta skript */
#define EVENT_BUDGET   0.2   /* soniya: hodisa yoki taymer */
#define MAX_TIMERS     1000
#define MAX_JOBS       10000
#define MAX_REQS       16          /* bir vaqtda tarmoq so'rovlari */
#define REQ_MAX_BODY   (8u << 20)

/* fetch/XMLHttpRequest so'rovi. Oqim va sahifa ikkalasi ushlaydi (refs); kim oxirgi bo'lsa ozod qiladi. */
typedef struct {
    int refs, done;
    char method[16];
    char *url, *body;
    size_t blen;
    char ctype[128];
    char origin[256];
    int cookies, cross, cred;
    int status;
    unsigned char *resp;
    size_t rlen;
    char err[128];
    http_info_t info;
} jreq_t;

static pthread_mutex_t rq_mu = PTHREAD_MUTEX_INITIALIZER;

#define MAX_WS        16           /* bir sahifada WebSocket'lar */
#define WS_MAX_MSG    (4u << 20)   /* bitta kiruvchi xabar */
#define WS_MAX_OUT    (16u << 20)  /* yuborish navbati */

/* WebSocket navbatidagi element. Kiruvchi: type 1 open (data — protokol), 2 matn, 3 binar,
 * 4 xato, 5 yopildi (code, data — sabab, clean). Chiquvchi: type — opcode. */
typedef struct wsq {
    struct wsq *next;
    int type, code, clean;
    unsigned char *data;
    size_t len;
} wsq_t;

/* WebSocket: o'z oqimi ulanadi, o'qiydi va yozadi; sahifa bilan navbatlar orqali (ws_mu). */
typedef struct {
    int refs;
    char *url;
    char origin[256];
    char protocols[512];
    wsq_t *in_h, *in_t, *out_h, *out_t;
    size_t out_bytes;
    int close_req, close_code;  /* sahifa yopishni so'radi */
    char close_reason[124];
    int abandoned;              /* sahifa yopildi */
    int wake[2];                /* oqimni uyg'otish */
} jws_t;

static pthread_mutex_t ws_mu = PTHREAD_MUTEX_INITIALIZER;

typedef struct {
    int id;
    double when;
    int interval;   /* ms, 0 — bir martalik */
    JSValue fn;
} jtimer_t;

typedef struct {
    JSRuntime *rt;
    JSContext *ctx;
    hdoc_t *d;
    bjs_host_t host;
    double deadline;
    int killed;            /* vaqt tugadi — bu skript to'xtatildi */
    jtimer_t *timers;
    int ntimers, ctimers, next_id;
    JSValue dispatch;      /* prelyudiyadagi __dispatch */
    JSValue wa_tick;       /* webaudio.js: tugagan manbalar hodisalari */
    double wa_gc;          /* oxirgi GC (Web Audio tugunlari uchun) */
    JSValue run_timer;     /* prelyudiyadagi __runTimer (string kod ham) */
    jreq_t *reqs[MAX_REQS];
    JSValue req_cb[MAX_REQS];
    jws_t *ws[MAX_WS];
    JSValue ws_cb[MAX_WS];
} jsx_t;

static JSClassID node_class;

static double mono(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + ts.tv_nsec / 1e9;
}

static int interrupt(JSRuntime *rt, void *op) {
    (void)rt;
    jsx_t *x = op;
    if (x->deadline > 0 && mono() > x->deadline) { x->killed = 1; return 1; }
    return 0;
}

static jsx_t *X(JSContext *ctx) { return JS_GetContextOpaque(ctx); }

/* ---------- Tugun ↔ obyekt ---------- */
static JSValue wrap(JSContext *ctx, dnode_t *n) {
    if (!n) return JS_NULL;
    if (n->js) return JS_DupValue(ctx, *(JSValue *)n->js);
    JSValue o = JS_NewObjectClass(ctx, (int)node_class);
    if (JS_IsException(o)) return o;
    JS_SetOpaque(o, n);
    JSValue *p = malloc(sizeof(*p));
    if (!p) { JS_FreeValue(ctx, o); return JS_ThrowOutOfMemory(ctx); }
    *p = JS_DupValue(ctx, o);
    n->js = p;
    return o;
}

static dnode_t *unwrap(JSValueConst v) { return JS_GetOpaque(v, node_class); }

static dnode_t *arg_node(JSContext *ctx, int argc, JSValueConst *argv, int i) {
    (void)ctx;
    return i < argc ? unwrap(argv[i]) : NULL;
}

/* argv[i] → yangi satr (malloc) */
static char *arg_str(JSContext *ctx, int argc, JSValueConst *argv, int i) {
    if (i >= argc || JS_IsUndefined(argv[i]) || JS_IsNull(argv[i])) return NULL;
    size_t n;
    const char *s = JS_ToCStringLen(ctx, &n, argv[i]);
    if (!s) return NULL;
    char *r = malloc(n + 1);
    if (r) { memcpy(r, s, n); r[n] = 0; }
    JS_FreeCString(ctx, s);
    return r;
}

static JSValue str_or_null(JSContext *ctx, char *s) {
    if (!s) return JS_NULL;
    JSValue v = JS_NewString(ctx, s);
    free(s);
    return v;
}

#define NODE0()                                              \
    dnode_t *n = arg_node(ctx, argc, argv, 0);               \
    if (!n) return JS_ThrowTypeError(ctx, "tugun kutilgan"); \
    hdoc_t *d = X(ctx)->d;                                   \
    (void)d

static JSValue n_type(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t; NODE0();
    return JS_NewInt32(ctx, n->type);
}
static JSValue n_tag(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t; NODE0();
    return JS_NewString(ctx, dom_tag_name(n));
}
static JSValue n_rel(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t; NODE0();
    int w = 0;
    if (argc > 1) JS_ToInt32(ctx, &w, argv[1]);
    dnode_t *r = w == 0 ? n->parent : w == 1 ? n->first : w == 2 ? n->last : w == 3 ? n->next : n->prev;
    return wrap(ctx, r);
}
static JSValue n_kids(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t; NODE0();
    int elems = argc > 1 && JS_ToBool(ctx, argv[1]);
    JSValue a = JS_NewArray(ctx);
    uint32_t i = 0;
    for (dnode_t *c = n->first; c; c = c->next) {
        if (elems && c->type != DN_ELEM) continue;
        JS_SetPropertyUint32(ctx, a, i++, wrap(ctx, c));
    }
    return a;
}
static JSValue n_text(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t; NODE0();
    return str_or_null(ctx, dom_text_content(n));
}
static JSValue n_set_text(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t; NODE0();
    char *s = arg_str(ctx, argc, argv, 1);
    dom_set_text_content(d, n, s ? s : "");
    free(s);
    return JS_UNDEFINED;
}
static JSValue n_html(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t; NODE0();
    int outer = argc > 1 && JS_ToBool(ctx, argv[1]);
    return str_or_null(ctx, dom_inner_html(d, n, outer));
}
static JSValue n_set_html(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t; NODE0();
    char *s = arg_str(ctx, argc, argv, 1);
    dom_set_inner_html(d, n, s ? s : "");
    free(s);
    return JS_UNDEFINED;
}
static JSValue n_get_attr(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t; NODE0();
    char *k = arg_str(ctx, argc, argv, 1);
    if (!k) return JS_NULL;
    char *v = dom_get_attr(d, n, k);
    free(k);
    return str_or_null(ctx, v);
}
static JSValue n_set_attr(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t; NODE0();
    char *k = arg_str(ctx, argc, argv, 1), *v = arg_str(ctx, argc, argv, 2);
    if (k) dom_set_attr(d, n, k, v ? v : "");
    free(k);
    free(v);
    return JS_UNDEFINED;
}
static JSValue n_rm_attr(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t; NODE0();
    char *k = arg_str(ctx, argc, argv, 1);
    if (k) dom_remove_attr(d, n, k);
    free(k);
    return JS_UNDEFINED;
}
static JSValue n_attr_names(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t; NODE0();
    JSValue a = JS_NewArray(ctx);
    uint32_t i = 0;
    for (dattr_t *at = n->attrs; at; at = at->next) JS_SetPropertyUint32(ctx, a, i++, JS_NewString(ctx, at->name));
    return a;
}
static JSValue n_hidden(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t; NODE0();
    if (argc > 1) dom_set_hidden(d, n, JS_ToBool(ctx, argv[1]));
    return JS_NewBool(ctx, (n->flags & F_HIDDEN) != 0);
}
static JSValue n_style_get(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t; NODE0();
    char *p = arg_str(ctx, argc, argv, 1);
    if (!p) return JS_NewString(ctx, "");
    JSValue v = str_or_null(ctx, dom_style_get(n, p));
    free(p);
    return v;
}
static JSValue n_style_set(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t; NODE0();
    char *p = arg_str(ctx, argc, argv, 1), *v = arg_str(ctx, argc, argv, 2);
    if (p) dom_style_set(d, n, p, v ? v : "");
    free(p);
    free(v);
    return JS_UNDEFINED;
}
static JSValue n_style_text(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t; NODE0();
    return JS_NewString(ctx, n->style ? n->style : "");
}
static JSValue n_insert(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t; NODE0();
    dnode_t *c = arg_node(ctx, argc, argv, 1), *ref = arg_node(ctx, argc, argv, 2);
    if (!c) return JS_ThrowTypeError(ctx, "tugun kutilgan");
    if (argc > 2 && !ref && !JS_IsNull(argv[2]) && !JS_IsUndefined(argv[2]))
        return JS_ThrowTypeError(ctx, "tugun kutilgan");
    if (dom_insert(d, n, c, ref) < 0) return JS_ThrowTypeError(ctx, "HierarchyRequestError");
    return JS_DupValue(ctx, argv[1]);
}
static JSValue n_remove(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t; NODE0();
    dom_remove(d, n);
    return JS_UNDEFINED;
}
static JSValue n_clone(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t; NODE0();
    int deep = argc > 1 && JS_ToBool(ctx, argv[1]);
    return wrap(ctx, dom_clone(d, n, deep));
}

typedef struct { JSContext *ctx; JSValue arr; uint32_t n; int one; dnode_t *first; } qacc_t;
static int q_cb(dnode_t *n, void *ud) {
    qacc_t *q = ud;
    if (q->one) { q->first = n; return 0; }
    JS_SetPropertyUint32(q->ctx, q->arr, q->n++, wrap(q->ctx, n));
    return 1;
}
static JSValue n_query(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t; NODE0();
    char *s = arg_str(ctx, argc, argv, 1);
    int all = argc > 2 && JS_ToBool(ctx, argv[2]);
    if (!s) return JS_ThrowSyntaxError(ctx, "selektor kerak");
    qacc_t q = { ctx, all ? JS_NewArray(ctx) : JS_UNDEFINED, 0, !all, NULL };
    int r = dom_query(d, n, s, q_cb, &q);
    free(s);
    if (r < 0) { JS_FreeValue(ctx, q.arr); return JS_ThrowSyntaxError(ctx, "selektor qo'llanmaydi"); }
    return all ? q.arr : wrap(ctx, q.first);
}
static JSValue n_matches(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t; NODE0();
    char *s = arg_str(ctx, argc, argv, 1);
    if (!s) return JS_FALSE;
    int r = dom_matches(d, n, s);
    free(s);
    if (r < 0) return JS_ThrowSyntaxError(ctx, "selektor qo'llanmaydi");
    return JS_NewBool(ctx, r);
}
static int is_field(const dnode_t *n) {
    return n->type == DN_ELEM && n->a >= 0 && IS_FIELD_TAG(n->tag);
}
static JSValue n_value(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t; NODE0();
    if (!is_field(n) || n->a >= d->nfields) return JS_NewString(ctx, "");
    const char *v = X(ctx)->host.field_get ? X(ctx)->host.field_get(n->a) : NULL;
    if (!v) v = d->fields[n->a].value;
    return JS_NewString(ctx, v ? v : "");
}
static JSValue n_set_value(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t; NODE0();
    if (!is_field(n) || n->a >= d->nfields) return JS_UNDEFINED;
    char *v = arg_str(ctx, argc, argv, 1);
    if (!v) v = strdup("");
    hfield_t *f = &d->fields[n->a];
    if (f->type == HF_SELECT) {
        int k = -1;
        for (int i = 0; i < f->nopt; i++)
            if (!strcmp(f->opt_value[i], v)) { k = i; break; }
        html_select_set(f, k);
        free(v);
        v = strdup(f->value);
    } else if (f->type == HF_RANGE) {
        char *nv = html_range_fmt(f, atof(v));
        if (nv) { free(v); v = nv; }
        free(f->value);
        f->value = strdup(v);
    } else {
        free(f->value);
        f->value = strdup(v);
    }
    if (X(ctx)->host.field_set) X(ctx)->host.field_set(n->a, v);
    if (d->dom) d->dom->dirty = 1; /* tugma matni o'zgargan bo'lishi mumkin */
    free(v);
    return JS_UNDEFINED;
}

/* ---------- document ---------- */
static JSValue d_create(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t;
    char *s = arg_str(ctx, argc, argv, 0);
    if (!s) return JS_ThrowTypeError(ctx, "teg nomi kerak");
    dnode_t *n = dom_create_element(X(ctx)->d, s);
    free(s);
    if (!n) return JS_ThrowRangeError(ctx, "tugunlar juda ko'p");
    return wrap(ctx, n);
}
static JSValue d_create_text(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t;
    char *s = arg_str(ctx, argc, argv, 0);
    dnode_t *n = dom_create_text(X(ctx)->d, s ? s : "");
    free(s);
    if (!n) return JS_ThrowRangeError(ctx, "tugunlar juda ko'p");
    return wrap(ctx, n);
}
static JSValue d_by_id(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t;
    char *s = arg_str(ctx, argc, argv, 0);
    dnode_t *n = s ? dom_by_id(X(ctx)->d, s) : NULL;
    free(s);
    return wrap(ctx, n);
}
static JSValue d_root(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t; (void)argc; (void)argv;
    return wrap(ctx, X(ctx)->d->dom->root);
}
static JSValue d_body(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t; (void)argc; (void)argv;
    return wrap(ctx, dom_body(X(ctx)->d));
}
static JSValue d_title(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t;
    hdoc_t *d = X(ctx)->d;
    if (argc > 0) {
        char *s = arg_str(ctx, argc, argv, 0);
        snprintf(d->title, sizeof(d->title), "%s", s ? s : "");
        free(s);
    }
    return JS_NewString(ctx, d->title);
}
static JSValue d_url(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t; (void)argc; (void)argv;
    return JS_NewString(ctx, X(ctx)->d->base);
}

/* ---------- window ---------- */
static JSValue w_log(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t;
    fputs("js:", stderr);
    for (int i = 0; i < argc; i++) {
        const char *s = JS_ToCString(ctx, argv[i]);
        fprintf(stderr, " %s", s ? s : "?");
        JS_FreeCString(ctx, s);
    }
    fputc('\n', stderr);
    return JS_UNDEFINED;
}
static JSValue w_alert(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t;
    char *s = arg_str(ctx, argc, argv, 0);
    if (X(ctx)->host.alert) X(ctx)->host.alert(s ? s : "");
    free(s);
    return JS_UNDEFINED;
}
static JSValue w_nav(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t;
    char *s = arg_str(ctx, argc, argv, 0);
    if (s && X(ctx)->host.navigate) {
        char abs_[2048];
        url_resolve(X(ctx)->d->base, s, abs_, sizeof(abs_));
        X(ctx)->host.navigate(abs_);
    }
    free(s);
    return JS_UNDEFINED;
}
static JSValue w_width(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t; (void)argc; (void)argv;
    return JS_NewInt32(ctx, X(ctx)->host.view_width ? X(ctx)->host.view_width() : 400);
}
static JSValue w_now(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t; (void)argc; (void)argv;
    static double t0;
    if (!t0) t0 = mono();
    return JS_NewFloat64(ctx, (mono() - t0) * 1000.0);
}
/* setTimer(fn, ms, repeat) → id */
static JSValue w_set_timer(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t;
    jsx_t *x = X(ctx);
    if (argc < 1) return JS_NewInt32(ctx, 0);
    if (x->ntimers >= MAX_TIMERS) return JS_ThrowRangeError(ctx, "taymerlar juda ko'p");
    double ms = 0;
    if (argc > 1) JS_ToFloat64(ctx, &ms, argv[1]);
    if (!(ms >= 0)) ms = 0;
    if (ms > 2147483647.0) ms = 2147483647.0;
    int rep = argc > 2 && JS_ToBool(ctx, argv[2]);
    if (rep && ms < 10) ms = 10;
    if (x->ntimers >= x->ctimers) {
        int nc = x->ctimers ? x->ctimers * 2 : 16;
        jtimer_t *p = realloc(x->timers, sizeof(*p) * (size_t)nc);
        if (!p) return JS_ThrowOutOfMemory(ctx);
        x->timers = p;
        x->ctimers = nc;
    }
    jtimer_t *tm = &x->timers[x->ntimers++];
    tm->id = ++x->next_id;
    tm->when = mono() + ms / 1000.0;
    tm->interval = rep ? (int)ms : 0;
    tm->fn = JS_DupValue(ctx, argv[0]);
    return JS_NewInt32(ctx, tm->id);
}
static void timer_drop(jsx_t *x, int i) {
    JS_FreeValue(x->ctx, x->timers[i].fn);
    x->timers[i] = x->timers[--x->ntimers];
}
static JSValue w_clear_timer(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t;
    jsx_t *x = X(ctx);
    int id = 0;
    if (argc > 0) JS_ToInt32(ctx, &id, argv[0]);
    for (int i = 0; i < x->ntimers; i++)
        if (x->timers[i].id == id) { timer_drop(x, i); break; }
    return JS_UNDEFINED;
}

/* ---------- Tarmoq: fetch / XMLHttpRequest ---------- */
static void begin(jsx_t *x, double budget);
static void report_exc(jsx_t *x);
static void run_jobs(jsx_t *x);

static void req_unref(jreq_t *r) {
    pthread_mutex_lock(&rq_mu);
    int last = --r->refs == 0;
    pthread_mutex_unlock(&rq_mu);
    if (!last) return;
    free(r->url);
    free(r->body);
    free(r->resp);
    free(r);
}

/* "https://host:port" */
static void origin_of(const char *url, char *out, int n) {
    const char *p = strstr(url, "://");
    if (!p) { snprintf(out, (size_t)n, "null"); return; }
    p += 3;
    int l = (int)strcspn(p, "/?#");
    snprintf(out, (size_t)n, "%.*s%.*s", (int)(p - url), url, l, p);
    for (char *c = out; *c; c++)
        if (*c >= 'A' && *c <= 'Z') *c = (char)(*c + 32);
}

static void *req_worker(void *arg) {
    jreq_t *r = arg;
    http_req_t rq = { .method = r->method, .body = r->body, .body_len = r->blen,
                      .content_type = r->ctype[0] ? r->ctype : NULL, .cookies = r->cookies,
                      .origin = r->cross ? r->origin : NULL };
    unsigned char *data = NULL;
    size_t len = 0;
    char err[128] = "";
    http_info_t info;
    int st = http_request(r->url, &rq, &data, &len, REQ_MAX_BODY, 20000, err, sizeof(err), &info);
    if (st > 0) {
        /* boshqa manba: server Access-Control-Allow-Origin bilan ruxsat berishi kerak (CORS) */
        char fo[256];
        origin_of(info.final_url[0] ? info.final_url : r->url, fo, sizeof(fo));
        int cross = r->cross || strcmp(fo, r->origin);
        if (cross) {
            int ok = (!strcmp(info.acao, "*") && !r->cred) || !strcmp(info.acao, r->origin);
            if (ok && r->cred && !info.acac) ok = 0;
            if (!ok) { st = -100; snprintf(err, sizeof(err), "CORS: server ruxsat bermadi"); free(data); data = NULL; len = 0; }
        }
    }
    pthread_mutex_lock(&rq_mu);
    r->status = st;
    r->resp = data;
    r->rlen = len;
    r->info = info;
    snprintf(r->err, sizeof(r->err), "%s", err);
    r->done = 1;
    pthread_mutex_unlock(&rq_mu);
    req_unref(r);
    return NULL;
}

/* http(method, url, body|null, contentType|null, credentials 0/1/2, cb) */
static JSValue w_http(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t;
    jsx_t *x = X(ctx);
    if (argc < 6 || !JS_IsFunction(ctx, argv[5])) return JS_ThrowTypeError(ctx, "http: noto'g'ri argumentlar");
    int slot = -1;
    for (int i = 0; i < MAX_REQS; i++)
        if (!x->reqs[i]) { slot = i; break; }
    if (slot < 0) return JS_ThrowRangeError(ctx, "tarmoq so'rovlari juda ko'p");
    char *m = arg_str(ctx, argc, argv, 0), *u = arg_str(ctx, argc, argv, 1), *ct = arg_str(ctx, argc, argv, 3);
    size_t blen = 0;
    const char *bs = NULL;
    const uint8_t *bbin = NULL; /* ArrayBuffer tana (FormData, Blob, binar) */
    if (JS_IsString(argv[2])) bs = JS_ToCStringLen(ctx, &blen, argv[2]);
    else if (!JS_IsNull(argv[2]) && !JS_IsUndefined(argv[2])) {
        bbin = JS_GetArrayBuffer(ctx, &blen, argv[2]);
        if (!bbin) { free(m); free(u); free(ct); return JS_EXCEPTION; }
    }
    int cred = 1;
    JS_ToInt32(ctx, &cred, argv[4]);
    jreq_t *r = calloc(1, sizeof(*r));
    JSValue ret = JS_UNDEFINED;
    const char *page = x->host.page_url ? x->host.page_url() : x->d->base;
    char abs_[2048];
    if (u) url_resolve(page, u, abs_, sizeof(abs_));
    if (!r || !m || !u) { ret = JS_ThrowOutOfMemory(ctx); goto out; }
    if (strncmp(abs_, "http://", 7) && strncmp(abs_, "https://", 8)) { ret = JS_ThrowTypeError(ctx, "faqat http(s) manzillar"); goto out; }
    size_t ml = strlen(m);
    if (!ml || ml >= sizeof(r->method)) { ret = JS_ThrowTypeError(ctx, "noto'g'ri metod"); goto out; }
    for (size_t i = 0; i < ml; i++) {
        char c = m[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        if (c < 'A' || c > 'Z') { ret = JS_ThrowTypeError(ctx, "noto'g'ri metod"); goto out; }
        r->method[i] = c;
    }
    if (blen > REQ_MAX_BODY) { ret = JS_ThrowRangeError(ctx, "so'rov tanasi juda katta"); goto out; }
    origin_of(page, r->origin, sizeof(r->origin));
    char to[256];
    origin_of(abs_, to, sizeof(to));
    r->cross = strcmp(to, r->origin) != 0;
    if (r->cross && strcmp(r->method, "GET") && strcmp(r->method, "POST") && strcmp(r->method, "HEAD")) {
        ret = JS_ThrowTypeError(ctx, "CORS: bu metod boshqa saytga yuborilmaydi");
        goto out;
    }
    r->cred = r->cross && cred == 2;
    r->cookies = cred == 2 || (cred == 1 && !r->cross);
    if (!strncmp(page, "https://", 8) && !strncmp(abs_, "http://", 7)) { /* aralash tarkib */
        ret = JS_ThrowTypeError(ctx, "HTTPS sahifadan HTTP so'rov taqiqlangan");
        goto out;
    }
    r->url = strdup(abs_);
    if (bs || bbin) {
        r->body = malloc(blen + 1);
        if (r->body) { memcpy(r->body, bs ? (const void *)bs : (const void *)bbin, blen); r->body[blen] = 0; }
        r->blen = blen;
    }
    if (ct && !strpbrk(ct, "\r\n")) snprintf(r->ctype, sizeof(r->ctype), "%s", ct);
    if (!r->url || ((bs || bbin) && !r->body)) { ret = JS_ThrowOutOfMemory(ctx); goto out; }
    r->refs = 2;
    pthread_t th;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&th, &at, req_worker, r) != 0) {
        pthread_attr_destroy(&at);
        r->refs = 1;
        ret = JS_ThrowInternalError(ctx, "oqim yaratib bo'lmadi");
        goto out;
    }
    pthread_attr_destroy(&at);
    x->reqs[slot] = r;
    x->req_cb[slot] = JS_DupValue(ctx, argv[5]);
    r = NULL;
out:
    if (r) { free(r->url); free(r->body); free(r); }
    free(m);
    free(u);
    free(ct);
    if (bs) JS_FreeCString(ctx, bs);
    return ret;
}

/* Tugagan so'rovlar uchun cb(status, matn, manzil, content-type, xato). 1 — biror narsa bajarildi. */
static int req_poll(jsx_t *x) {
    int any = 0;
    for (int i = 0; i < MAX_REQS; i++) {
        jreq_t *r = x->reqs[i];
        if (!r) continue;
        pthread_mutex_lock(&rq_mu);
        int done = r->done;
        pthread_mutex_unlock(&rq_mu);
        if (!done) continue;
        JSValue cb = x->req_cb[i];
        x->reqs[i] = NULL;
        x->req_cb[i] = JS_UNDEFINED;
        JSValue a[5];
        a[0] = JS_NewInt32(x->ctx, r->status);
        a[1] = JS_NewArrayBufferCopy(x->ctx, r->resp ? r->resp : (const uint8_t *)"", r->resp ? r->rlen : 0); /* xom baytlar */
        a[2] = JS_NewString(x->ctx, r->info.final_url[0] ? r->info.final_url : r->url);
        a[3] = JS_NewString(x->ctx, r->info.content_type);
        a[4] = JS_NewString(x->ctx, r->err);
        req_unref(r);
        begin(x, EVENT_BUDGET);
        JSValue res = JS_Call(x->ctx, cb, JS_UNDEFINED, 5, (JSValueConst *)a);
        if (JS_IsException(res)) report_exc(x);
        JS_FreeValue(x->ctx, res);
        for (int k = 0; k < 5; k++) JS_FreeValue(x->ctx, a[k]);
        JS_FreeValue(x->ctx, cb);
        run_jobs(x);
        any = 1;
    }
    return any;
}

/* ---------- WebSocket ---------- */
static void wsq_free(wsq_t *q) {
    while (q) {
        wsq_t *n = q->next;
        free(q->data);
        free(q);
        q = n;
    }
}

static void jws_unref(jws_t *w) {
    pthread_mutex_lock(&ws_mu);
    int last = --w->refs == 0;
    pthread_mutex_unlock(&ws_mu);
    if (!last) return;
    wsq_free(w->in_h);
    wsq_free(w->out_h);
    free(w->url);
    close(w->wake[0]);
    close(w->wake[1]);
    free(w);
}

static void jws_wake(jws_t *w) {
    char c = 1;
    ssize_t r = write(w->wake[1], &c, 1);
    (void)r;
}

/* Kiruvchi hodisa (data nusxalanmaydi — egasi o'tadi). */
static void jws_push(jws_t *w, int type, unsigned char *data, size_t len, int code, int clean) {
    wsq_t *q = calloc(1, sizeof(*q));
    if (!q) { free(data); return; }
    q->type = type;
    q->data = data;
    q->len = len;
    q->code = code;
    q->clean = clean;
    pthread_mutex_lock(&ws_mu);
    if (w->in_t) w->in_t->next = q;
    else w->in_h = q;
    w->in_t = q;
    pthread_mutex_unlock(&ws_mu);
}

static unsigned char *dupmem(const char *s, size_t *len) {
    size_t l = strlen(s);
    unsigned char *p = malloc(l + 1);
    if (p) memcpy(p, s, l + 1);
    *len = p ? l : 0;
    return p;
}

static void jws_closed(jws_t *w, int code, const char *reason, int clean) {
    size_t l;
    unsigned char *r = dupmem(reason ? reason : "", &l);
    jws_push(w, 5, r, l, code, clean);
}

static void *jws_worker(void *arg) {
    jws_t *w = arg;
    char err[128] = "", proto[256] = "";
    ws_conn_t *c = ws_open(w->url, w->origin, w->protocols[0] ? w->protocols : NULL, 15000,
                           proto, sizeof(proto), err, sizeof(err));
    if (!c) {
        fprintf(stderr, "websocket: %s: %s\n", w->url, err);
        jws_push(w, 4, NULL, 0, 0, 0);
        jws_closed(w, 1006, "", 0);
        jws_unref(w);
        return NULL;
    }
    pthread_mutex_lock(&ws_mu);
    int early = w->close_req || w->abandoned;
    pthread_mutex_unlock(&ws_mu);
    if (early) { /* ulanish paytida close(): ulanish muvaffaqiyatsiz deb hisoblanadi */
        unsigned char b[2] = { 1001 >> 8, 1001 & 255 };
        ws_send(c, 8, b, 2, 1000);
        ws_close(c);
        jws_push(w, 4, NULL, 0, 0, 0);
        jws_closed(w, 1006, "", 0);
        jws_unref(w);
        return NULL;
    }
    size_t pl;
    unsigned char *pd = dupmem(proto, &pl);
    jws_push(w, 1, pd, pl, 0, 0);
    int sent_close = 0;
    double close_until = 0;
    for (;;) {
        pthread_mutex_lock(&ws_mu);
        int gone = w->abandoned, creq = w->close_req, ccode = w->close_code;
        char creason[124];
        snprintf(creason, sizeof(creason), "%s", w->close_reason);
        wsq_t *out = w->out_h;
        w->out_h = w->out_t = NULL;
        pthread_mutex_unlock(&ws_mu);
        int fail = 0;
        for (wsq_t *q = out; q && !fail && !sent_close && !gone; q = q->next) {
            if (ws_send(c, q->type, q->data, q->len, 15000)) fail = 1;
            pthread_mutex_lock(&ws_mu);
            w->out_bytes -= q->len;
            pthread_mutex_unlock(&ws_mu);
        }
        wsq_free(out);
        if (fail) { jws_push(w, 4, NULL, 0, 0, 0); jws_closed(w, 1006, "", 0); break; }
        if (gone) { /* sahifadan chiqildi: 1001 */
            unsigned char b[2] = { 1001 >> 8, 1001 & 255 };
            if (!sent_close) ws_send(c, 8, b, 2, 1000);
            break;
        }
        if (creq && !sent_close) {
            unsigned char b[2 + 123];
            size_t bl = 0;
            if (ccode) {
                b[0] = (unsigned char)(ccode >> 8);
                b[1] = (unsigned char)ccode;
                size_t rl = strlen(creason);
                memcpy(b + 2, creason, rl);
                bl = 2 + rl;
            }
            sent_close = 1;
            close_until = mono() + 5;
            if (ws_send(c, 8, b, bl, 5000)) { jws_closed(w, 1006, "", 0); break; }
        }
        if (sent_close && mono() > close_until) { jws_closed(w, 1006, "", 0); break; }
        if (!ws_pending(c)) {
            struct pollfd pf[2] = { { .fd = ws_fd(c), .events = POLLIN }, { .fd = w->wake[0], .events = POLLIN } };
            poll(pf, 2, 1000);
            if (pf[1].revents & POLLIN) {
                char buf[64];
                while (read(w->wake[0], buf, sizeof(buf)) > 0) {}
            }
            if (!(pf[0].revents & (POLLIN | POLLHUP | POLLERR))) continue;
        }
        unsigned char *m = NULL;
        size_t ml = 0;
        int r = ws_recv(c, 0, &m, &ml, WS_MAX_MSG);
        if (r == 0) continue;
        if (r == 1 || r == 2) {
            if (sent_close) { free(m); continue; }
            jws_push(w, r == 1 ? 2 : 3, m, ml, 0, 0);
            continue;
        }
        if (r == 8) {
            int code = 1005;
            const char *reason = "";
            if (ml >= 2) {
                code = m[0] << 8 | m[1];
                reason = (const char *)m + 2;
            }
            if (!sent_close) { /* javob sifatida yopish kadri */
                ws_send(c, 8, m, ml >= 2 ? 2 : 0, 1000);
            }
            jws_closed(w, code, reason, 1);
            free(m);
            break;
        }
        /* -1 uzildi, -2 protokol xatosi, -3 juda katta */
        if (r != -1) {
            unsigned char b[2] = { (unsigned char)((r == -3 ? 1009 : 1002) >> 8), (unsigned char)((r == -3 ? 1009 : 1002) & 255) };
            ws_send(c, 8, b, 2, 1000);
        }
        if (!sent_close || r != -1) jws_push(w, 4, NULL, 0, 0, 0);
        jws_closed(w, 1006, "", 0);
        break;
    }
    ws_close(c);
    jws_unref(w);
    return NULL;
}

/* wsOpen(url, protokollar, cb) -> id. cb(tur, ma'lumot, kod, clean). */
static JSValue w_ws_open(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t;
    jsx_t *x = X(ctx);
    if (argc < 3 || !JS_IsFunction(ctx, argv[2])) return JS_ThrowTypeError(ctx, "wsOpen: noto'g'ri argumentlar");
    int slot = -1;
    for (int i = 0; i < MAX_WS; i++)
        if (!x->ws[i]) { slot = i; break; }
    if (slot < 0) return JS_ThrowRangeError(ctx, "WebSocket ulanishlari juda ko'p");
    char *u = arg_str(ctx, argc, argv, 0), *pr = arg_str(ctx, argc, argv, 1);
    JSValue ret = JS_UNDEFINED;
    const char *page = x->host.page_url ? x->host.page_url() : x->d->base;
    char abs_[2048];
    jws_t *w = NULL;
    if (!u || !pr) { ret = JS_ThrowOutOfMemory(ctx); goto out; }
    if (!strncasecmp(u, "ws://", 5) || !strncasecmp(u, "wss://", 6)) snprintf(abs_, sizeof(abs_), "%s", u);
    else {
        url_resolve(page, u, abs_, sizeof(abs_));
        if (!strncmp(abs_, "http://", 7)) memmove(abs_, abs_ + 2, strlen(abs_ + 2) + 1), memcpy(abs_, "ws", 2);
        else if (!strncmp(abs_, "https://", 8)) memmove(abs_, abs_ + 2, strlen(abs_ + 2) + 1), memcpy(abs_, "wss", 3);
    }
    if (strncasecmp(abs_, "ws://", 5) && strncasecmp(abs_, "wss://", 6)) { ret = JS_ThrowSyntaxError(ctx, "WebSocket: faqat ws:// va wss:// manzillar"); goto out; }
    if (strchr(abs_, '#')) { ret = JS_ThrowSyntaxError(ctx, "WebSocket: manzilda # bo'lmasligi kerak"); goto out; }
    if (!strncmp(page ? page : "", "https://", 8) && !strncasecmp(abs_, "ws://", 5)) {
        ret = JS_ThrowTypeError(ctx, "HTTPS sahifadan shifrlanmagan ws:// ulanish taqiqlangan");
        goto out;
    }
    if (strlen(pr) >= sizeof(w->protocols)) { ret = JS_ThrowSyntaxError(ctx, "protokollar ro'yxati juda uzun"); goto out; }
    w = calloc(1, sizeof(*w));
    if (!w || !(w->url = strdup(abs_))) { ret = JS_ThrowOutOfMemory(ctx); goto out; }
    if (pipe(w->wake)) { w->wake[0] = w->wake[1] = -1; ret = JS_ThrowInternalError(ctx, "pipe"); goto out; }
    for (int k = 0; k < 2; k++) {
        fcntl(w->wake[k], F_SETFL, O_NONBLOCK);
        fcntl(w->wake[k], F_SETFD, FD_CLOEXEC);
    }
    snprintf(w->protocols, sizeof(w->protocols), "%s", pr);
    origin_of(page ? page : "", w->origin, sizeof(w->origin));
    w->refs = 2;
    pthread_t th;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&th, &at, jws_worker, w) != 0) {
        pthread_attr_destroy(&at);
        ret = JS_ThrowInternalError(ctx, "oqim yaratib bo'lmadi");
        goto out;
    }
    pthread_attr_destroy(&at);
    x->ws[slot] = w;
    x->ws_cb[slot] = JS_DupValue(ctx, argv[2]);
    ret = JS_NewInt32(ctx, slot);
    w = NULL;
out:
    if (w) {
        if (w->wake[0] > 0 && w->wake[1] > 0) { close(w->wake[0]); close(w->wake[1]); }
        free(w->url);
        free(w);
    }
    free(u);
    free(pr);
    return ret;
}

static jws_t *ws_arg(JSContext *ctx, int argc, JSValueConst *argv) {
    int id = -1;
    if (argc < 1 || JS_ToInt32(ctx, &id, argv[0]) || id < 0 || id >= MAX_WS) return NULL;
    return X(ctx)->ws[id];
}

/* wsSend(id, string|ArrayBuffer) -> navbatdagi baytlar; -1 — navbat to'ldi */
static JSValue w_ws_send(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t;
    jws_t *w = ws_arg(ctx, argc, argv);
    if (!w || argc < 2) return JS_NewInt32(ctx, 0);
    wsq_t *q = calloc(1, sizeof(*q));
    if (!q) return JS_ThrowOutOfMemory(ctx);
    if (JS_IsString(argv[1])) {
        size_t l = 0;
        const char *str = JS_ToCStringLen(ctx, &l, argv[1]);
        if (!str) { free(q); return JS_EXCEPTION; }
        q->type = 1;
        q->data = malloc(l + 1);
        if (q->data) memcpy(q->data, str, l);
        q->len = l;
        JS_FreeCString(ctx, str);
    } else {
        size_t l = 0;
        uint8_t *b = JS_GetArrayBuffer(ctx, &l, argv[1]);
        if (!b) { free(q); return JS_EXCEPTION; }
        q->type = 2;
        q->data = malloc(l + 1);
        if (q->data) memcpy(q->data, b, l);
        q->len = l;
    }
    if (!q->data) { free(q); return JS_ThrowOutOfMemory(ctx); }
    pthread_mutex_lock(&ws_mu);
    int full = w->close_req || w->out_bytes + q->len > WS_MAX_OUT;
    if (!full) {
        if (w->out_t) w->out_t->next = q;
        else w->out_h = q;
        w->out_t = q;
        w->out_bytes += q->len;
    }
    size_t ob = w->out_bytes;
    pthread_mutex_unlock(&ws_mu);
    if (full) { wsq_free(q); return JS_NewInt32(ctx, -1); }
    jws_wake(w);
    return JS_NewFloat64(ctx, (double)ob);
}

/* wsClose(id, code, reason) */
static JSValue w_ws_close(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t;
    jws_t *w = ws_arg(ctx, argc, argv);
    if (!w) return JS_UNDEFINED;
    int code = 0;
    if (argc > 1) JS_ToInt32(ctx, &code, argv[1]);
    char *r = arg_str(ctx, argc, argv, 2);
    pthread_mutex_lock(&ws_mu);
    if (!w->close_req) {
        w->close_req = 1;
        w->close_code = code;
        snprintf(w->close_reason, sizeof(w->close_reason), "%s", r ? r : "");
    }
    pthread_mutex_unlock(&ws_mu);
    free(r);
    jws_wake(w);
    return JS_UNDEFINED;
}

/* wsBuffered(id) */
static JSValue w_ws_buffered(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t;
    jws_t *w = ws_arg(ctx, argc, argv);
    if (!w) return JS_NewInt32(ctx, 0);
    pthread_mutex_lock(&ws_mu);
    size_t ob = w->out_bytes;
    pthread_mutex_unlock(&ws_mu);
    return JS_NewFloat64(ctx, (double)ob);
}

/* Kelgan WebSocket hodisalari: cb(tur, ma'lumot, kod, clean). 1 — biror narsa bajarildi. */
static int ws_poll(jsx_t *x) {
    int any = 0;
    for (int i = 0; i < MAX_WS; i++) {
        jws_t *w = x->ws[i];
        int n = 0;
        while (w && x->ws[i] == w && n++ < 64) {
            pthread_mutex_lock(&ws_mu);
            wsq_t *q = w->in_h;
            if (q) {
                w->in_h = q->next;
                if (!w->in_h) w->in_t = NULL;
            }
            pthread_mutex_unlock(&ws_mu);
            if (!q) break;
            JSValue cb = JS_DupValue(x->ctx, x->ws_cb[i]);
            if (q->type == 5) { /* oxirgi hodisa: o'rin bo'shaydi */
                x->ws[i] = NULL;
                JS_FreeValue(x->ctx, x->ws_cb[i]);
                x->ws_cb[i] = JS_UNDEFINED;
                jws_unref(w);
            }
            JSValue a[4];
            a[0] = JS_NewInt32(x->ctx, q->type);
            if (q->type == 3) a[1] = JS_NewArrayBufferCopy(x->ctx, q->data, q->len);
            else a[1] = JS_NewStringLen(x->ctx, q->data ? (const char *)q->data : "", q->data ? q->len : 0);
            a[2] = JS_NewInt32(x->ctx, q->code);
            a[3] = JS_NewBool(x->ctx, q->clean);
            free(q->data);
            free(q);
            begin(x, EVENT_BUDGET);
            JSValue res = JS_Call(x->ctx, cb, JS_UNDEFINED, 4, (JSValueConst *)a);
            if (JS_IsException(res)) report_exc(x);
            JS_FreeValue(x->ctx, res);
            for (int k = 0; k < 4; k++) JS_FreeValue(x->ctx, a[k]);
            JS_FreeValue(x->ctx, cb);
            run_jobs(x);
            any = 1;
        }
    }
    return any;
}

/* utf8enc(str) -> ArrayBuffer (TextEncoder) */
static JSValue w_utf8enc(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t;
    size_t l = 0;
    const char *str = argc > 0 ? JS_ToCStringLen(ctx, &l, argv[0]) : NULL;
    if (!str) return argc > 0 ? JS_EXCEPTION : JS_NewArrayBufferCopy(ctx, (const uint8_t *)"", 0);
    JSValue r = JS_NewArrayBufferCopy(ctx, (const uint8_t *)str, l);
    JS_FreeCString(ctx, str);
    return r;
}

/* UTF-8 to'g'riligini tekshirish (fatal rejim uchun). */
static int utf8_valid(const uint8_t *p, size_t n) {
    for (size_t i = 0; i < n;) {
        uint8_t c = p[i];
        int k = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
        if (k < 0 || (k == 1 && c < 0xC2) || (size_t)k >= n - i) return 0; /* baytlar yetmaydi */
        uint32_t cp = k == 0 ? c : k == 1 ? (c & 31u) : k == 2 ? (c & 15u) : (c & 7u);
        for (int j = 1; j <= k; j++) {
            if ((p[i + j] & 0xC0) != 0x80) return 0;
            cp = cp << 6 | (p[i + j] & 63u);
        }
        if ((k == 2 && (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF))) || (k == 3 && (cp < 0x10000 || cp > 0x10FFFF))) return 0;
        i += (size_t)k + 1;
    }
    return 1;
}

/* utf8dec(ArrayBuffer, offset, length, fatal) -> string (TextDecoder). Noto'g'ri baytlar — U+FFFD. */
static JSValue w_utf8dec(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t;
    if (argc < 1) return JS_NewString(ctx, "");
    size_t n = 0;
    uint8_t *b = JS_GetArrayBuffer(ctx, &n, argv[0]);
    if (!b) return JS_EXCEPTION;
    double off = 0, len = (double)n;
    if (argc > 1) JS_ToFloat64(ctx, &off, argv[1]);
    if (argc > 2 && !JS_IsUndefined(argv[2])) JS_ToFloat64(ctx, &len, argv[2]);
    if (!(off >= 0) || off > (double)n) off = (double)n;
    if (!(len >= 0) || off + len > (double)n) len = (double)n - off;
    const uint8_t *p = b + (size_t)off;
    size_t l = (size_t)len;
    if (l >= 3 && p[0] == 0xEF && p[1] == 0xBB && p[2] == 0xBF) { p += 3; l -= 3; } /* BOM */
    if (argc > 3 && JS_ToBool(ctx, argv[3]) && !utf8_valid(p, l))
        return JS_ThrowTypeError(ctx, "TextDecoder: noto'g'ri UTF-8 ma'lumot");
    /* noto'g'ri ketma-ketliklarni U+FFFD bilan almashtirish */
    if (utf8_valid(p, l)) return JS_NewStringLen(ctx, (const char *)p, l);
    char *o = malloc(l * 3 + 1);
    if (!o) return JS_ThrowOutOfMemory(ctx);
    size_t ol = 0;
    for (size_t i = 0; i < l;) {
        uint8_t c = p[i];
        int k = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
        if (k >= 0 && i + (size_t)k < l && utf8_valid(p + i, (size_t)k + 1)) {
            memcpy(o + ol, p + i, (size_t)k + 1);
            ol += (size_t)k + 1;
            i += (size_t)k + 1;
        } else {
            memcpy(o + ol, "\xEF\xBF\xBD", 3);
            ol += 3;
            i++;
        }
    }
    JSValue r = JS_NewStringLen(ctx, o, ol);
    free(o);
    return r;
}

static JSValue w_cookie(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t;
    jsx_t *x = X(ctx);
    const char *page = x->host.page_url ? x->host.page_url() : x->d->base;
    if (argc > 0) {
        char *s = arg_str(ctx, argc, argv, 0);
        if (s) cookie_set(page, s, 1);
        free(s);
        return JS_UNDEFINED;
    }
    char buf[4096];
    cookie_get(page, buf, sizeof(buf), 1);
    return JS_NewString(ctx, buf);
}

/* Web Storage: store(op, kind, a, b). op: 0 length, 1 key(i), 2 get(k), 3 set(k,v) -> bool, 4 remove(k), 5 clear.
 * kind: 0 localStorage, 1 sessionStorage (varaq sid'i bilan). */
static JSValue w_store(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t;
    jsx_t *x = X(ctx);
    int op = 0, kind = 0;
    if (argc < 2 || JS_ToInt32(ctx, &op, argv[0]) || JS_ToInt32(ctx, &kind, argv[1])) return JS_UNDEFINED;
    const char *page = x->host.page_url ? x->host.page_url() : x->d->base;
    char origin[160];
    origin_of(page ? page : "", origin, sizeof(origin));
    if (strncmp(origin, "http://", 7) && strncmp(origin, "https://", 8)) snprintf(origin, sizeof(origin), "null");
    int sid = 0;
    if (kind) {
        sid = x->host.session_id ? x->host.session_id() : 1;
        if (sid <= 0) sid = 1;
    }
    size_t kl = 0, vl = 0;
    const char *k = NULL, *v = NULL;
    JSValue ret = JS_UNDEFINED;
    if (op == 0) return JS_NewInt32(ctx, ws_length(origin, sid));
    if (op == 5) { ws_clear(origin, sid); return JS_UNDEFINED; }
    if (op == 1) {
        int i = 0;
        if (argc < 3 || JS_ToInt32(ctx, &i, argv[2])) return JS_NULL;
        const char *key = ws_key(origin, sid, i, &kl);
        return key ? JS_NewStringLen(ctx, key, kl) : JS_NULL;
    }
    if (argc < 3) return JS_UNDEFINED;
    k = JS_ToCStringLen(ctx, &kl, argv[2]);
    if (!k) return JS_EXCEPTION;
    if (op == 2) {
        const char *val = ws_get(origin, sid, k, kl, &vl);
        ret = val ? JS_NewStringLen(ctx, val, vl) : JS_NULL;
    } else if (op == 3) {
        v = argc > 3 ? JS_ToCStringLen(ctx, &vl, argv[3]) : NULL;
        ret = JS_NewBool(ctx, v && ws_set(origin, sid, k, kl, v, vl) == 0);
        if (v) JS_FreeCString(ctx, v);
    } else if (op == 4) {
        ws_remove(origin, sid, k, kl);
    }
    JS_FreeCString(ctx, k);
    return ret;
}

/* Tugunning ops indeksi (oxirgi dom_sync bo'yicha), -1 — yo'q. */
static int op_of(hdoc_t *d, dnode_t *n) {
    if (!n || !d->dom) return -1;
    for (int i = 0; i < d->dom->nby_op; i++)
        if (d->dom->by_op[i] == n) return i;
    return -1;
}

static JSValue w_metrics(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t;
    jsx_t *x = X(ctx);
    if (x->host.flush) x->host.flush();
    int op = -1;
    if (argc > 0 && !JS_IsNull(argv[0]) && !JS_IsUndefined(argv[0])) {
        op = op_of(x->d, arg_node(ctx, argc, argv, 0));
        if (op < 0) return JS_NULL;
    }
    double m[10] = { 0 };
    if (!x->host.metrics || !x->host.metrics(op, m)) return JS_NULL;
    JSValue a = JS_NewArray(ctx);
    for (int i = 0; i < 10; i++) JS_SetPropertyUint32(ctx, a, (uint32_t)i, JS_NewFloat64(ctx, m[i]));
    return a;
}

static JSValue w_scroll_set(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t;
    jsx_t *x = X(ctx);
    if (x->host.flush) x->host.flush();
    int op = -1;
    if (argc > 0 && !JS_IsNull(argv[0]) && !JS_IsUndefined(argv[0])) {
        op = op_of(x->d, arg_node(ctx, argc, argv, 0));
        if (op < 0) return JS_UNDEFINED;
    }
    double l = NAN, tp = NAN;
    if (argc > 1) JS_ToFloat64(ctx, &l, argv[1]);
    if (argc > 2) JS_ToFloat64(ctx, &tp, argv[2]);
    if (x->host.scroll_to) x->host.scroll_to(op, l, tp);
    return JS_UNDEFINED;
}

static JSValue w_resolve(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t;
    char *ref = arg_str(ctx, argc, argv, 0), *base = arg_str(ctx, argc, argv, 1);
    jsx_t *x = X(ctx);
    char out[2048];
    url_resolve(base ? base : (x->host.page_url ? x->host.page_url() : x->d->base), ref ? ref : "", out, sizeof(out));
    free(ref);
    free(base);
    return JS_NewString(ctx, out);
}

/* ---------- <canvas> 2D: D.cv(canvas, op, ...) ---------- */
static double num(JSContext *ctx, int argc, JSValueConst *argv, int i) {
    double v = NAN;
    if (i < argc) JS_ToFloat64(ctx, &v, argv[i]);
    return v;
}

static himg_t *canvas_img(hdoc_t *d, dnode_t *n) {
    if (!n || n->type != DN_ELEM || n->tag != T_CANVAS || n->a < 0 || n->a >= d->nimgs || !d->imgs[n->a].canvas) return NULL;
    return &d->imgs[n->a];
}

/* rang matni → ARGB. 0 — xato */
static int js_color(JSContext *ctx, JSValueConst v, uint32_t *out) {
    size_t l;
    const char *s = JS_ToCStringLen(ctx, &l, v);
    if (!s) return 0;
    int ok = css_color(s, (int)l, out);
    JS_FreeCString(ctx, s);
    return ok;
}

static JSValue n_cv(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t; NODE0();
    himg_t *im = canvas_img(d, n);
    if (!im) return JS_ThrowTypeError(ctx, "canvas kutilgan");
    int op = -1;
    if (argc > 1) JS_ToInt32(ctx, &op, argv[1]);
    if (op == 33) { /* o'lcham */
        JSValue a = JS_NewArray(ctx);
        JS_SetPropertyUint32(ctx, a, 0, JS_NewInt32(ctx, im->attr_w));
        JS_SetPropertyUint32(ctx, a, 1, JS_NewInt32(ctx, im->attr_h));
        return a;
    }
    if (!im->cv) {
        im->cv = canvas_new(im->attr_w, im->attr_h, html_css_scale());
        if (!im->cv) return JS_ThrowRangeError(ctx, "canvas uchun xotira yetmadi");
    }
    canvas_t *c = im->cv;
    if (canvas_css_w(c) != (im->attr_w < 1 ? 1 : im->attr_w) || canvas_css_h(c) != (im->attr_h < 1 ? 1 : im->attr_h))
        canvas_resize(c, im->attr_w, im->attr_h);
#define A(i) num(ctx, argc, argv, (i) + 2)
    switch (op) {
    case 0: return JS_TRUE;
    case 1: cv_save(c); break;
    case 2: cv_restore(c); break;
    case 3: {
        double m[6];
        for (int i = 0; i < 6; i++) m[i] = A(i);
        int reset = argc > 8 && JS_ToBool(ctx, argv[8]);
        cv_transform(c, m, reset);
        break;
    }
    case 35: {
        double m[6];
        cv_get_transform(c, m);
        JSValue a = JS_NewArray(ctx);
        for (int i = 0; i < 6; i++) JS_SetPropertyUint32(ctx, a, (uint32_t)i, JS_NewFloat64(ctx, m[i]));
        return a;
    }
    case 4: { /* bo'yoq: stroke, kind, rang | x0 y0 r0 x1 y1 r1 [off, rang, ...] */
        int stroke = argc > 2 && JS_ToBool(ctx, argv[2]);
        int kind = 0;
        if (argc > 3) JS_ToInt32(ctx, &kind, argv[3]);
        cv_paint_t p;
        memset(&p, 0, sizeof(p));
        if (kind == 0) {
            if (argc < 5 || !js_color(ctx, argv[4], &p.color)) return JS_FALSE;
            p.kind = CV_PAINT_COLOR;
        } else {
            p.kind = kind == 1 ? CV_PAINT_LINEAR : CV_PAINT_RADIAL;
            double g[6];
            for (int i = 0; i < 6; i++) { g[i] = num(ctx, argc, argv, 4 + i); if (!isfinite(g[i])) return JS_FALSE; }
            p.x0 = (float)g[0]; p.y0 = (float)g[1]; p.r0 = (float)g[2];
            p.x1 = (float)g[3]; p.y1 = (float)g[4]; p.r1 = (float)g[5];
            if (argc > 10) {
                JSValue len = JS_GetPropertyStr(ctx, argv[10], "length");
                int32_t ln = 0;
                JS_ToInt32(ctx, &ln, len);
                JS_FreeValue(ctx, len);
                for (int i = 0; i + 1 < ln && p.nstop < CV_MAX_STOPS; i += 2) {
                    JSValue o = JS_GetPropertyUint32(ctx, argv[10], (uint32_t)i), col = JS_GetPropertyUint32(ctx, argv[10], (uint32_t)i + 1);
                    double off = 0;
                    uint32_t cc;
                    JS_ToFloat64(ctx, &off, o);
                    if (js_color(ctx, col, &cc)) { p.off[p.nstop] = (float)off; p.col[p.nstop++] = cc; }
                    JS_FreeValue(ctx, o);
                    JS_FreeValue(ctx, col);
                }
            }
        }
        cv_set_paint(c, stroke, &p);
        return JS_TRUE;
    }
    case 5: cv_set_line(c, A(0), argc > 3 ? (int)A(1) : -1, argc > 4 ? (int)A(2) : -1, A(3)); break;
    case 6: cv_set_alpha(c, A(0)); break;
    case 7: cv_set_op(c, (int)A(0)); break;
    case 8: cv_set_font(c, A(0), (int)A(1), (int)A(2), (int)A(3)); break;
    case 10: cv_begin(c); break;
    case 11: cv_move(c, A(0), A(1)); break;
    case 12: cv_line(c, A(0), A(1)); break;
    case 13: cv_close(c); break;
    case 14: cv_quad(c, A(0), A(1), A(2), A(3)); break;
    case 15: cv_bezier(c, A(0), A(1), A(2), A(3), A(4), A(5)); break;
    case 16: cv_arc(c, A(0), A(1), A(2), A(3), A(4), argc > 7 && JS_ToBool(ctx, argv[7])); break;
    case 17: cv_arc_to(c, A(0), A(1), A(2), A(3), A(4)); break;
    case 18: cv_ellipse(c, A(0), A(1), A(2), A(3), A(4), A(5), A(6), argc > 9 && JS_ToBool(ctx, argv[9])); break;
    case 19: cv_rect(c, A(0), A(1), A(2), A(3)); break;
    case 20: cv_round_rect(c, A(0), A(1), A(2), A(3), A(4)); break;
    case 21: cv_fill(c, argc > 2 && JS_ToBool(ctx, argv[2])); break;
    case 22: cv_stroke(c); break;
    case 23: cv_clip(c, argc > 2 && JS_ToBool(ctx, argv[2])); break;
    case 24: return JS_NewBool(ctx, cv_in_path(c, A(0), A(1), argc > 4 && JS_ToBool(ctx, argv[4])));
    case 25: cv_fill_rect(c, A(0), A(1), A(2), A(3)); break;
    case 26: cv_stroke_rect(c, A(0), A(1), A(2), A(3)); break;
    case 27: cv_clear_rect(c, A(0), A(1), A(2), A(3)); break;
    case 28: case 29: {
        char *s = arg_str(ctx, argc, argv, 2);
        if (!s) s = strdup("");
        JSValue r = JS_UNDEFINED;
        if (op == 28) cv_text(c, s, A(1), A(2), A(3), argc > 6 && JS_ToBool(ctx, argv[6]));
        else r = JS_NewFloat64(ctx, cv_measure(c, s));
        free(s);
        return r;
    }
    case 30: { /* drawImage(src, ...) — 2, 4 yoki 8 son */
        dnode_t *sn = arg_node(ctx, argc, argv, 2);
        if (!sn || sn->type != DN_ELEM) return JS_ThrowTypeError(ctx, "rasm kutilgan");
        const uint32_t *px = NULL;
        int pw = 0, ph = 0, nw = 0, nh = 0;
        double kx = 1, ky = 1; /* asl piksellardan bufer piksellariga */
        himg_t *si = canvas_img(d, sn);
        if (si) {
            if (!si->cv) return JS_UNDEFINED;
            px = canvas_pixels(si->cv, &pw, &ph);
            nw = canvas_css_w(si->cv);
            nh = canvas_css_h(si->cv);
        } else if (sn->tag == T_IMG && sn->a >= 0 && X(ctx)->host.img_pixels) {
            px = X(ctx)->host.img_pixels(sn->a, &pw, &ph, &nw, &nh);
        }
        if (!px || pw <= 0 || ph <= 0 || nw <= 0 || nh <= 0) return JS_UNDEFINED;
        kx = (double)pw / nw;
        ky = (double)ph / nh;
        int na = argc - 3;
        double sx = 0, sy = 0, sw = nw, sh = nh, dx, dy, dw = nw, dh = nh;
        if (na >= 8) { sx = A(1); sy = A(2); sw = A(3); sh = A(4); dx = A(5); dy = A(6); dw = A(7); dh = A(8); }
        else if (na >= 4) { dx = A(1); dy = A(2); dw = A(3); dh = A(4); }
        else { dx = A(1); dy = A(2); }
        cv_draw_image(c, px, pw, ph, sx * kx, sy * ky, sw * kx, sh * ky, dx, dy, dw, dh);
        break;
    }
    case 31: { /* getImageData(x, y, w, h) → ArrayBuffer */
        double x = A(0), y = A(1), w = A(2), h = A(3);
        if (!isfinite(x) || !isfinite(y) || !(w >= 1) || !(h >= 1) || w * h > 16e6) return JS_ThrowRangeError(ctx, "noto'g'ri o'lcham");
        size_t sz = (size_t)w * (size_t)h * 4;
        uint8_t *b = malloc(sz);
        if (!b) return JS_ThrowRangeError(ctx, "xotira yetmadi");
        cv_get_image(c, (int)floor(x), (int)floor(y), (int)w, (int)h, b);
        JSValue r = JS_NewArrayBufferCopy(ctx, b, sz);
        free(b);
        return r;
    }
    case 32: { /* putImageData(ArrayBuffer, w, h, dx, dy) */
        size_t l;
        uint8_t *b = argc > 2 ? JS_GetArrayBuffer(ctx, &l, argv[2]) : NULL;
        double w = A(1), h = A(2), dx = A(3), dy = A(4);
        if (!b || !(w >= 1) || !(h >= 1) || !isfinite(dx) || !isfinite(dy) || w * h * 4 > (double)l) return JS_UNDEFINED;
        cv_put_image(c, b, (int)w, (int)h, (int)floor(dx), (int)floor(dy));
        break;
    }
    default: break;
    }
#undef A
    return JS_UNDEFINED;
}

/* ---------- <audio>: D.au(el, op, qiymat) ---------- */
static JSValue n_au(JSContext *ctx, JSValueConst t, int argc, JSValueConst *argv) {
    (void)t; NODE0();
    if (n->type != DN_ELEM || n->tag != T_AUDIO || n->a < 0 || n->a >= d->nimgs || !d->imgs[n->a].audio) return JS_UNDEFINED;
    himg_t *im = &d->imgs[n->a];
    int op = -1;
    if (argc > 1) JS_ToInt32(ctx, &op, argv[1]);
    if (op == 8) im->src_gen++; /* load(): qaytadan yuklash */
    int id = baud_for(d, im);
    if (!id) return op == 4 ? JS_NewFloat64(ctx, NAN) : JS_UNDEFINED;
    double v = num(ctx, argc, argv, 2);
    switch (op) {
    case 0: baud_play(id); break;
    case 1: baud_pause(id); break;
    case 2: return JS_NewFloat64(ctx, baud_time(id));
    case 3: if (v == v) baud_seek(id, v); break;
    case 4: return JS_NewFloat64(ctx, baud_duration(id));
    case 5: return JS_NewInt32(ctx, baud_state(id));
    case 6: return JS_NewFloat64(ctx, baud_volume(id));
    case 7: baud_set_volume(id, v); break;
    case 9: return JS_NewInt32(ctx, baud_capture(id)); /* createMediaElementSource */
    }
    return JS_UNDEFINED;
}

static const JSCFunctionListEntry dom_funcs[] = {
    JS_CFUNC_DEF("au", 3, n_au),
    JS_CFUNC_DEF("type", 1, n_type),
    JS_CFUNC_DEF("tag", 1, n_tag),
    JS_CFUNC_DEF("rel", 2, n_rel),
    JS_CFUNC_DEF("kids", 2, n_kids),
    JS_CFUNC_DEF("text", 1, n_text),
    JS_CFUNC_DEF("setText", 2, n_set_text),
    JS_CFUNC_DEF("html", 2, n_html),
    JS_CFUNC_DEF("setHtml", 2, n_set_html),
    JS_CFUNC_DEF("getAttr", 2, n_get_attr),
    JS_CFUNC_DEF("setAttr", 3, n_set_attr),
    JS_CFUNC_DEF("rmAttr", 2, n_rm_attr),
    JS_CFUNC_DEF("attrNames", 1, n_attr_names),
    JS_CFUNC_DEF("hidden", 2, n_hidden),
    JS_CFUNC_DEF("styleGet", 2, n_style_get),
    JS_CFUNC_DEF("styleSet", 3, n_style_set),
    JS_CFUNC_DEF("styleText", 1, n_style_text),
    JS_CFUNC_DEF("insert", 3, n_insert),
    JS_CFUNC_DEF("remove", 1, n_remove),
    JS_CFUNC_DEF("clone", 2, n_clone),
    JS_CFUNC_DEF("query", 3, n_query),
    JS_CFUNC_DEF("matches", 2, n_matches),
    JS_CFUNC_DEF("value", 1, n_value),
    JS_CFUNC_DEF("setValue", 2, n_set_value),
    JS_CFUNC_DEF("create", 1, d_create),
    JS_CFUNC_DEF("createText", 1, d_create_text),
    JS_CFUNC_DEF("byId", 1, d_by_id),
    JS_CFUNC_DEF("root", 0, d_root),
    JS_CFUNC_DEF("body", 0, d_body),
    JS_CFUNC_DEF("title", 1, d_title),
    JS_CFUNC_DEF("url", 0, d_url),
    JS_CFUNC_DEF("log", 1, w_log),
    JS_CFUNC_DEF("alert", 1, w_alert),
    JS_CFUNC_DEF("navigate", 1, w_nav),
    JS_CFUNC_DEF("width", 0, w_width),
    JS_CFUNC_DEF("now", 0, w_now),
    JS_CFUNC_DEF("setTimer", 3, w_set_timer),
    JS_CFUNC_DEF("clearTimer", 1, w_clear_timer),
    JS_CFUNC_DEF("http", 6, w_http),
    JS_CFUNC_DEF("cookie", 1, w_cookie),
    JS_CFUNC_DEF("resolve", 2, w_resolve),
    JS_CFUNC_DEF("store", 4, w_store),
    JS_CFUNC_DEF("metrics", 1, w_metrics),
    JS_CFUNC_DEF("scrollSet", 3, w_scroll_set),
    JS_CFUNC_DEF("wsOpen", 3, w_ws_open),
    JS_CFUNC_DEF("wsSend", 2, w_ws_send),
    JS_CFUNC_DEF("wsClose", 3, w_ws_close),
    JS_CFUNC_DEF("wsBuffered", 1, w_ws_buffered),
    JS_CFUNC_DEF("utf8enc", 1, w_utf8enc),
    JS_CFUNC_DEF("utf8dec", 4, w_utf8dec),
    JS_CFUNC_DEF("cv", 2, n_cv),
};

/* ---------- Prelyudiya: brauzer API'si JavaScript'da (C funksiyalar ustida) ---------- */
static const char prelude[] =
"(function(D){'use strict';\n"
"const g=globalThis, P=D.proto, L=new WeakMap();\n"
"const def=(o,k,get,set)=>Object.defineProperty(o,k,{get,set,configurable:true});\n"
"const kebab=s=>s.replace(/[A-Z]/g,c=>'-'+c.toLowerCase());\n"
"const toNode=x=>(x instanceof D.Node)?x:document.createTextNode(String(x));\n"
"const frags=new WeakSet();\n"
"function ins(p,c,ref){ if(frags.has(c)){ for(const k of D.kids(c,false)) D.insert(p,k,ref); return c; }"
" return D.insert(p,c,ref===undefined?null:ref); }\n"
"def(P,'nodeType',function(){return D.type(this)});\n"
"def(P,'nodeName',function(){return D.tag(this)});\n"
"def(P,'tagName',function(){return D.type(this)===1?D.tag(this):undefined});\n"
"def(P,'localName',function(){return D.type(this)===1?D.tag(this).toLowerCase():undefined});\n"
"def(P,'parentNode',function(){return D.rel(this,0)});\n"
"def(P,'parentElement',function(){const p=D.rel(this,0);return p&&D.type(p)===1?p:null});\n"
"def(P,'firstChild',function(){return D.rel(this,1)});\n"
"def(P,'lastChild',function(){return D.rel(this,2)});\n"
"def(P,'nextSibling',function(){return D.rel(this,3)});\n"
"def(P,'previousSibling',function(){return D.rel(this,4)});\n"
"def(P,'childNodes',function(){return D.kids(this,false)});\n"
"def(P,'children',function(){return D.kids(this,true)});\n"
"def(P,'childElementCount',function(){return D.kids(this,true).length});\n"
"def(P,'firstElementChild',function(){return D.kids(this,true)[0]||null});\n"
"def(P,'lastElementChild',function(){const k=D.kids(this,true);return k[k.length-1]||null});\n"
"def(P,'nextElementSibling',function(){let n=D.rel(this,3);while(n&&D.type(n)!==1)n=D.rel(n,3);return n});\n"
"def(P,'previousElementSibling',function(){let n=D.rel(this,4);while(n&&D.type(n)!==1)n=D.rel(n,4);return n});\n"
"def(P,'isConnected',function(){let n=this;while(D.rel(n,0))n=D.rel(n,0);return n===document});\n"
"def(P,'ownerDocument',function(){return document});\n"
"def(P,'textContent',function(){return D.text(this)},function(v){D.setText(this,v==null?'':String(v))});\n"
"def(P,'innerText',function(){return D.text(this)},function(v){D.setText(this,v==null?'':String(v))});\n"
"def(P,'nodeValue',function(){return D.type(this)===3?D.text(this):null},function(v){if(D.type(this)===3)D.setText(this,String(v))});\n"
"def(P,'data',function(){return D.type(this)===3?D.text(this):undefined},function(v){if(D.type(this)===3)D.setText(this,String(v))});\n"
"def(P,'innerHTML',function(){return D.html(this,false)},function(v){D.setHtml(this,v==null?'':String(v))});\n"
"def(P,'outerHTML',function(){return D.html(this,true)});\n"
"for(const a of ['id','title','name','type','placeholder','href','src','alt','lang','dir','rel','target','action','method'])\n"
"  def(P,a,function(){const v=D.getAttr(this,(a==='href'||a==='src')?'\\x01'+a:a);return v==null?'':v},function(v){D.setAttr(this,a,String(v))});\n"
"def(P,'className',function(){return D.getAttr(this,'class')||''},function(v){D.setAttr(this,'class',String(v))});\n"
"def(P,'hidden',function(){return D.hidden(this)},function(v){D.hidden(this,!!v)});\n"
"def(P,'disabled',function(){return D.getAttr(this,'disabled')!=null},function(v){v?D.setAttr(this,'disabled',''):D.rmAttr(this,'disabled')});\n"
"def(P,'checked',function(){return D.getAttr(this,'checked')!=null},function(v){v?D.setAttr(this,'checked',''):D.rmAttr(this,'checked')});\n"
"def(P,'value',function(){return D.value(this)},function(v){D.setValue(this,v==null?'':String(v))});\n"
"def(P,'selectedIndex',function(){const v=D.getAttr(this,'\\x01si');return v==null?-1:+v},function(v){D.setAttr(this,'\\x01si',String(v|0))});\n"
"def(P,'options',function(){const j=D.getAttr(this,'\\x01opts');if(j==null)return undefined;const si=this.selectedIndex;\n"
"  const a=JSON.parse(j).map((o,i)=>({text:o[0],label:o[0],value:o[1],index:i,selected:i===si}));a.item=i=>a[i]??null;return a});\n"
"def(P,'valueAsNumber',function(){const v=parseFloat(D.value(this));return isNaN(v)?NaN:v},function(v){D.setValue(this,String(v))});\n"
"def(P,'defaultValue',function(){return D.getAttr(this,'value')||''},function(v){D.setAttr(this,'value',String(v))});\n"
"class TokenList{constructor(n){this._n=n}\n"
" _get(){return (D.getAttr(this._n,'class')||'').split(/\\s+/).filter(Boolean)}\n"
" _set(a){D.setAttr(this._n,'class',a.join(' '))}\n"
" get length(){return this._get().length} item(i){return this._get()[i]??null}\n"
" contains(c){return this._get().includes(c)}\n"
" add(...c){const a=this._get();for(const x of c)if(!a.includes(x))a.push(x);this._set(a)}\n"
" remove(...c){this._set(this._get().filter(x=>!c.includes(x)))}\n"
" toggle(c,f){const h=this.contains(c);const on=f===undefined?!h:!!f;if(on&&!h)this.add(c);if(!on&&h)this.remove(c);return on}\n"
" replace(a,b){const l=this._get();const i=l.indexOf(a);if(i<0)return false;l[i]=b;this._set(l);return true}\n"
" get value(){return D.getAttr(this._n,'class')||''} toString(){return this.value}\n"
" forEach(f,t){this._get().forEach(f,t)} [Symbol.iterator](){return this._get()[Symbol.iterator]()}}\n"
"def(P,'classList',function(){return new TokenList(this)});\n"
"def(P,'style',function(){const n=this;return new Proxy({},{\n"
" get(_,k){if(k==='cssText')return D.styleText(n);if(k==='setProperty')return (p,v)=>D.styleSet(n,p,v==null?'':String(v));\n"
"  if(k==='getPropertyValue')return p=>D.styleGet(n,p);if(k==='removeProperty')return p=>{const o=D.styleGet(n,p);D.styleSet(n,p,'');return o};\n"
"  if(typeof k!=='string')return undefined;return D.styleGet(n,kebab(k))},\n"
" set(_,k,v){if(k==='cssText'){D.setAttr(n,'style',String(v));return true}if(typeof k==='string')D.styleSet(n,kebab(k),v==null?'':String(v));return true}})},\n"
" function(v){D.setAttr(this,'style',String(v))});\n"
"def(P,'dataset',function(){const n=this;const an=k=>'data-'+kebab(k);return new Proxy({},{\n"
" get(_,k){if(typeof k!=='string')return undefined;const v=D.getAttr(n,an(k));return v==null?undefined:v},\n"
" set(_,k,v){D.setAttr(n,an(k),String(v));return true},deleteProperty(_,k){D.rmAttr(n,an(k));return true},\n"
" has(_,k){return D.getAttr(n,an(k))!=null},\n"
" ownKeys(){return D.attrNames(n).filter(a=>a.startsWith('data-')).map(a=>a.slice(5).replace(/-([a-z])/g,(m,c)=>c.toUpperCase()))},\n"
" getOwnPropertyDescriptor(_,k){const v=D.getAttr(n,an(k));return v==null?undefined:{value:v,enumerable:true,configurable:true}}})});\n"
"Object.assign(P,{\n"
" getAttribute(k){return D.getAttr(this,String(k))}, setAttribute(k,v){D.setAttr(this,String(k),String(v))},\n"
" removeAttribute(k){D.rmAttr(this,String(k))}, hasAttribute(k){return D.getAttr(this,String(k))!=null},\n"
" toggleAttribute(k,f){const h=this.hasAttribute(k);const on=f===undefined?!h:!!f;on?this.setAttribute(k,''):this.removeAttribute(k);return on},\n"
" appendChild(c){return ins(this,c,null)}, insertBefore(c,r){return ins(this,c,r)},\n"
" removeChild(c){if(D.rel(c,0)!==this)throw new Error('NotFoundError');D.remove(c);return c},\n"
" replaceChild(nw,old){ins(this,nw,old);D.remove(old);return old},\n"
" remove(){D.remove(this)},\n"
" append(...a){for(const x of a)ins(this,toNode(x),null)},\n"
" prepend(...a){const f=D.rel(this,1);for(const x of a)ins(this,toNode(x),f)},\n"
" before(...a){const p=D.rel(this,0);if(p)for(const x of a)ins(p,toNode(x),this)},\n"
" after(...a){const p=D.rel(this,0);if(!p)return;const r=D.rel(this,3);for(const x of a)ins(p,toNode(x),r)},\n"
" replaceWith(...a){this.before(...a);D.remove(this)},\n"
" replaceChildren(...a){D.setText(this,'');this.append(...a)},\n"
" cloneNode(deep){return D.clone(this,!!deep)},\n"
" contains(o){for(let n=o;n;n=D.rel(n,0))if(n===this)return true;return false},\n"
" hasChildNodes(){return !!D.rel(this,1)},\n"
" querySelector(s){return D.query(this,String(s),false)}, querySelectorAll(s){return D.query(this,String(s),true)},\n"
" getElementsByTagName(t){return D.query(this,t==='*'?'*':String(t),true)},\n"
" getElementsByClassName(c){return D.query(this,String(c).trim().split(/\\s+/).map(x=>'.'+x).join(''),true)},\n"
" matches(s){return D.matches(this,String(s))},\n"
" closest(s){for(let n=this;n&&D.type(n)===1;n=D.rel(n,0))if(D.matches(n,s))return n;return null},\n"
" insertAdjacentHTML(pos,h){const t=document.createElement('div');D.setHtml(t,String(h));const k=D.kids(t,false);\n"
"  pos=String(pos).toLowerCase();for(const x of k){if(pos==='beforebegin')this.before(x);else if(pos==='afterbegin')ins(this,x,D.rel(this,1));\n"
"  else if(pos==='beforeend')ins(this,x,null);else if(pos==='afterend')this.after(x)}},\n"
" insertAdjacentElement(pos,e){this.insertAdjacentHTML(pos,'');pos=String(pos).toLowerCase();if(pos==='beforebegin')this.before(e);\n"
"  else if(pos==='afterbegin')ins(this,e,D.rel(this,1));else if(pos==='beforeend')ins(this,e,null);else this.after(e);return e},\n"
" addEventListener(t,f,o){if(!f)return;let m=L.get(this);if(!m)L.set(this,m={});const a=m[t]||(m[t]=[]);\n"
"  if(!a.some(e=>e.f===f))a.push({f,once:!!(o&&o.once)})},\n"
" removeEventListener(t,f){const m=L.get(this);if(m&&m[t])m[t]=m[t].filter(e=>e.f!==f)},\n"
" dispatchEvent(e){return !fire(this,e)},\n"
" click(){fire(this,new Event('click',{bubbles:true}))}, focus(){}, blur(){},\n"
" scrollIntoView(){const m=D.metrics(this),p=D.metrics(null);if(m&&p)D.scrollSet(null,NaN,p[5]+m[1])},\n"
" scrollTo(a,b){if(a&&typeof a==='object'){b=a.top;a=a.left}D.scrollSet(this,a===undefined?NaN:+a,b===undefined?NaN:+b)},\n"
" scrollBy(a,b){if(a&&typeof a==='object'){b=a.top;a=a.left}const m=D.metrics(this);if(m)D.scrollSet(this,m[4]+(+a||0),m[5]+(+b||0))},\n"
" getBoundingClientRect(){const m=D.metrics(this)||[0,0,0,0];return {x:m[0],y:m[1],left:m[0],top:m[1],right:m[0]+m[2],bottom:m[1]+m[3],width:m[2],height:m[3]}},\n"
" toString(){return '[object '+(D.type(this)===3?'Text':'HTMLElement')+']'}});\n"
"class Event{constructor(type,o){this.type=String(type);this.bubbles=!!(o&&o.bubbles);this.cancelable=true;\n"
" this.defaultPrevented=false;this._stop=false;this.target=null;this.currentTarget=null;this.timeStamp=D.now()}\n"
" preventDefault(){this.defaultPrevented=true} stopPropagation(){this._stop=true} stopImmediatePropagation(){this._stop=this._imm=true}}\n"
"class CustomEvent extends Event{constructor(t,o){super(t,o);this.detail=o&&o.detail!==undefined?o.detail:null}}\n"
"const attrFns=new WeakMap();\n"
"function attrHandler(n,t){if(!(n instanceof N)||D.type(n)!==1)return null;const code=D.getAttr(n,'on'+t);if(!code)return null;\n"
" let c=attrFns.get(n);if(!c)attrFns.set(n,c={});if(!c[t]||c[t].code!==code){let f=null;try{f=new Function('event',code)}catch(e){report(e)}c[t]={code,f}}return c[t].f}\n"
"function report(e){D.log('Xato:',e&&e.stack?String(e)+'\\n'+e.stack:String(e))}\n"
"function invoke(n,f,e){try{const r=f.call(n,e);if(r===false)e.preventDefault()}catch(x){report(x)}}\n"
"function callAt(n,e){e.currentTarget=n;const m=L.get(n);const a=m&&m[e.type];\n"
" if(a)for(const l of a.slice()){if(l.once)n.removeEventListener(e.type,l.f);invoke(n,l.f,e);if(e._imm)return}\n"
" const h=n['on'+e.type];if(typeof h==='function')invoke(n,h,e);else{const f=attrHandler(n,e.type);if(f)invoke(n,f,e)}}\n"
"function fire(t,e){e.target=t;const path=[];if(t instanceof N)for(let n=t;n;n=D.rel(n,0))path.push(n);else path.push(t);if(path[path.length-1]===document)path.push(g);\n"
" for(const n of path){callAt(n,e);if(e._stop||!e.bubbles)break}return e.defaultPrevented}\n"
"function N(){} N.prototype=P; P.constructor=N; D.Node=N;\n"
"const document=D.root();\n"
"Object.assign(document,{\n"
" getElementById(i){return D.byId(String(i))}, createElement(t){return D.create(String(t))},\n"
" createElementNS(ns,t){return D.create(String(t))},\n"
" createTextNode(s){return D.createText(String(s))}, createComment(){return D.createText('')},\n"
" createDocumentFragment(){const f=D.create('span');frags.add(f);return f},\n"
" createEvent(){return new Event('')}, hasFocus(){return true}});\n"
"def(document,'body',function(){return D.body()});\n"
"def(document,'documentElement',function(){return D.query(document,'html',false)||D.body()});\n"
"const head=D.create('span');def(document,'head',()=>head);\n"
"def(document,'title',function(){return D.title()},function(v){D.title(String(v))});\n"
"def(document,'URL',function(){return D.url()}); def(document,'readyState',()=>g.__ready?'complete':'loading');\n"
"def(document,'cookie',()=>D.cookie(),v=>D.cookie(String(v)));\n"
"def(document,'nodeName',()=>'#document');\n"
"function parseURL(u){const m=/^([a-z][a-z0-9+.-]*:)\\/\\/([^\\/?#:]*)(:\\d+)?([^?#]*)(\\?[^#]*)?(#.*)?$/i.exec(u)||[];\n"
" return {href:u,protocol:m[1]||'',hostname:m[2]||'',host:(m[2]||'')+(m[3]||''),port:(m[3]||'').slice(1),pathname:m[4]||'/',search:m[5]||'',hash:m[6]||'',\n"
"  origin:(m[1]||'')+'//'+(m[2]||'')+(m[3]||'')}}\n"
"const loc={assign(u){D.navigate(String(u))},replace(u){D.navigate(String(u))},reload(){D.navigate(D.url())},toString(){return D.url()}};\n"
"for(const k of ['href','protocol','hostname','host','port','pathname','search','hash','origin'])\n"
" def(loc,k,()=>parseURL(D.url())[k],k==='href'?(v=>D.navigate(String(v))):(k==='hash'?(()=>{}):undefined));\n"
"function Storage(){throw new TypeError('Illegal constructor')}\n"
"const store=kind=>{const pr=Object.create(Storage.prototype,{\n"
" getItem:{value(k){return D.store(2,kind,String(k))}},\n"
" setItem:{value(k,v){if(!D.store(3,kind,String(k),String(v))){const e=new Error('Xotira chegarasi tugadi (localStorage)');e.name='QuotaExceededError';e.code=22;throw e}}},\n"
" removeItem:{value(k){D.store(4,kind,String(k))}},clear:{value(){D.store(5,kind)}},\n"
" key:{value(i){return D.store(1,kind,i|0)}},length:{get(){return D.store(0,kind)}}});\n"
" const t=Object.create(pr),own=p=>typeof p==='string'&&!(p in pr);\n"
" return new Proxy(t,{get(o,p){if(!own(p))return Reflect.get(pr,p,o);const v=D.store(2,kind,p);return v===null?undefined:v},\n"
"  set(o,p,v){if(!own(p))return Reflect.set(o,p,v);pr.setItem(p,v);return true},\n"
"  deleteProperty(o,p){if(own(p))D.store(4,kind,p);return true},has(o,p){return own(p)?D.store(2,kind,p)!==null:p in pr},\n"
"  ownKeys(){const n=D.store(0,kind),r=[];for(let i=0;i<n;i++){const k=D.store(1,kind,i);if(own(k))r.push(k)}return r},\n"
"  getOwnPropertyDescriptor(o,p){if(!own(p))return undefined;const v=D.store(2,kind,p);return v===null?undefined:{value:v,writable:true,enumerable:true,configurable:true}},\n"
"  defineProperty(o,p,d){if(own(p)&&'value' in d){pr.setItem(p,d.value);return true}return false}})};\n"
"const cons={};for(const k of ['log','info','warn','error','debug'])cons[k]=(...a)=>D.log(...a.map(x=>{try{return typeof x==='object'&&x!==null&&!(x instanceof N)?JSON.stringify(x):String(x)}catch(e){return String(x)}}));\n"
"const timer=(f,ms,rep,args)=>D.setTimer(typeof f==='function'?(args.length?()=>f(...args):f):String(f),+ms||0,rep);\n"
"Object.assign(g,{window:g,self:g,document,Event,CustomEvent,Node:N,HTMLElement:N,Element:N,location:loc,\n"
" localStorage:store(0),sessionStorage:store(1),Storage,console:cons,\n"
" navigator:{userAgent:'Mozilla/5.0 (Linux) NurOS Brauzer',language:'uz',languages:['uz','ru','en'],onLine:true,platform:'Linux'},\n"
" alert:m=>D.alert(m===undefined?'':String(m)),confirm:m=>{D.alert(String(m));return true},prompt:()=>null,\n"
" setTimeout:(f,ms,...a)=>timer(f,ms,false,a),setInterval:(f,ms,...a)=>timer(f,ms,true,a),\n"
" clearTimeout:D.clearTimer,clearInterval:D.clearTimer,queueMicrotask:f=>Promise.resolve().then(f),\n"
" requestAnimationFrame:f=>D.setTimer(()=>f(D.now()),16,false),cancelAnimationFrame:D.clearTimer,\n"
" performance:{now:D.now},devicePixelRatio:1,\n"
" scrollTo(a,b){if(a&&typeof a==='object')b=a.top;D.scrollSet(null,0,b===undefined?NaN:+b)},\n"
" scroll(a,b){if(a&&typeof a==='object')b=a.top;D.scrollSet(null,0,b===undefined?NaN:+b)},\n"
" scrollBy(a,b){if(a&&typeof a==='object')b=a.top;const m=D.metrics(null);if(m)D.scrollSet(null,0,m[5]+(+b||0))},\n"
" getComputedStyle:e=>e.style,matchMedia:q=>({matches:false,media:q,addListener(){},removeListener(){},addEventListener(){},removeEventListener(){}}),\n"
" history:{length:1,back(){},forward(){},go(){},pushState(){},replaceState(){},state:null},\n"
" addEventListener(t,f,o){P.addEventListener.call(globalThis,t,f,o)},removeEventListener(t,f){P.removeEventListener.call(globalThis,t,f)},\n"
" dispatchEvent(e){return P.dispatchEvent.call(globalThis,e)}});\n"
"{const mi=(o,i)=>{const m=D.metrics(o);return m?m[i]:0};\n"
" def(P,'scrollLeft',function(){return mi(this,4)},function(v){D.scrollSet(this,+v||0,NaN)});\n"
" def(P,'scrollTop',function(){return mi(this,5)},function(v){D.scrollSet(this,NaN,+v||0)});\n"
" def(P,'scrollWidth',function(){return mi(this,6)}); def(P,'scrollHeight',function(){return mi(this,7)});\n"
" def(P,'clientWidth',function(){return mi(this,8)}); def(P,'clientHeight',function(){return mi(this,9)});\n"
" def(P,'offsetWidth',function(){return mi(this,2)}); def(P,'offsetHeight',function(){return mi(this,3)});\n"
" def(P,'offsetTop',function(){return mi(this,1)+mi(null,5)}); def(P,'offsetLeft',function(){return mi(this,0)});\n"
" for(const k of ['scrollY','pageYOffset'])def(g,k,()=>mi(null,5)); for(const k of ['scrollX','pageXOffset'])def(g,k,()=>0);}\n"
"def(g,'innerWidth',()=>D.width()); def(g,'innerHeight',()=>{const m=D.metrics(null);return m?Math.round(m[9]):Math.round(D.width()*1.8)});\n"
"const enc=s=>encodeURIComponent(s).replace(/%20/g,'+'), dec=s=>{try{return decodeURIComponent(s.replace(/\\+/g,' '))}catch(e){return s}};\n"
"class URLSearchParams{constructor(i){this._l=[];if(i==null)return;if(typeof i==='object'){for(const [k,v] of (i._l||(Symbol.iterator in i?i:Object.entries(i))))this._l.push([String(k),String(v)]);return}\n"
" i=String(i);if(i[0]==='?')i=i.slice(1);for(const p of i.split('&')){if(!p)continue;const e=p.indexOf('=');this._l.push(e<0?[dec(p),'']:[dec(p.slice(0,e)),dec(p.slice(e+1))])}}\n"
" append(k,v){this._l.push([String(k),String(v)]);this._u&&this._u()} delete(k){this._l=this._l.filter(e=>e[0]!==k);this._u&&this._u()}\n"
" get(k){const e=this._l.find(e=>e[0]===k);return e?e[1]:null} getAll(k){return this._l.filter(e=>e[0]===k).map(e=>e[1])} has(k){return this._l.some(e=>e[0]===k)}\n"
" set(k,v){const i=this._l.findIndex(e=>e[0]===k);if(i<0)this._l.push([k,String(v)]);else{this._l[i][1]=String(v);this._l=this._l.filter((e,j)=>j<=i||e[0]!==k)}this._u&&this._u()}\n"
" sort(){this._l.sort((a,b)=>a[0]<b[0]?-1:a[0]>b[0]?1:0)} forEach(f,t){for(const [k,v] of this._l)f.call(t,v,k,this)}\n"
" keys(){return this._l.map(e=>e[0])[Symbol.iterator]()} values(){return this._l.map(e=>e[1])[Symbol.iterator]()} entries(){return this._l.map(e=>[e[0],e[1]])[Symbol.iterator]()}\n"
" [Symbol.iterator](){return this.entries()} get size(){return this._l.length} toString(){return this._l.map(e=>enc(e[0])+'='+enc(e[1])).join('&')}}\n"
"class URL{constructor(u,b){const h=D.resolve(String(u),b===undefined?(/^[a-z][a-z0-9+.-]*:/i.test(String(u))?String(u):D.url()):String(b));\n"
"  if(!/^[a-z][a-z0-9+.-]*:/i.test(h))throw new TypeError('Invalid URL: '+u);this._set(h)}\n"
" _set(h){const p=parseURL(h);Object.assign(this,{protocol:p.protocol,hostname:p.hostname,port:p.port,pathname:p.pathname,hash:p.hash});this._s=p.search;\n"
"  this.searchParams=new URLSearchParams(p.search);this.searchParams._u=()=>{const q=this.searchParams.toString();this._s=q?'?'+q:''}}\n"
" get search(){return this._s} set search(v){v=String(v);this._s=v&&v[0]!=='?'?'?'+v:v;this.searchParams=new URLSearchParams(this._s)}\n"
" get host(){return this.hostname+(this.port?':'+this.port:'')} get origin(){return this.protocol+'//'+this.host}\n"
" get href(){return this.origin+this.pathname+this._s+this.hash} set href(v){this._set(D.resolve(String(v)))}\n"
" toString(){return this.href} toJSON(){return this.href}}\n"
"class Headers{constructor(h){this._m=new Map();if(h){const it=h instanceof Headers?h._m:(Symbol.iterator in Object(h)?h:Object.entries(h));for(const [k,v] of it)this._m.set(String(k).toLowerCase(),String(v))}}\n"
" get(k){return this._m.get(String(k).toLowerCase())??null} has(k){return this._m.has(String(k).toLowerCase())} set(k,v){this._m.set(String(k).toLowerCase(),String(v))}\n"
" append(k,v){k=String(k).toLowerCase();this._m.set(k,this._m.has(k)?this._m.get(k)+', '+v:String(v))} delete(k){this._m.delete(String(k).toLowerCase())}\n"
" forEach(f,t){for(const [k,v] of this._m)f.call(t,v,k,this)} entries(){return this._m.entries()} keys(){return this._m.keys()} values(){return this._m.values()} [Symbol.iterator](){return this._m.entries()}}\n"
"const u8of=x=>x instanceof Blob?x._u:x instanceof ArrayBuffer?new Uint8Array(x):ArrayBuffer.isView(x)?new Uint8Array(x.buffer,x.byteOffset,x.byteLength):new Uint8Array(D.utf8enc(String(x)));\n"
"const u8dec=u=>D.utf8dec(u.buffer,u.byteOffset,u.length,false);\n"
"class Blob{constructor(parts,o){if(parts!=null&&typeof parts[Symbol.iterator]!=='function')throw new TypeError('Blob: qismlar ro‘yxat bo‘lishi kerak');\n"
"  const us=[];let n=0;for(const p of parts||[]){const u=u8of(p);us.push(u);n+=u.length}const u=new Uint8Array(n);let k=0;for(const x of us){u.set(x,k);k+=x.length}\n"
"  this._u=u;const t=o&&o.type!=null?String(o.type):'';this.type=/^[\\x20-\\x7e]*$/.test(t)?t.toLowerCase():''}\n"
" get size(){return this._u.length}\n"
" slice(a,b,t){const n=this._u.length,c=v=>v<0?Math.max(n+v,0):Math.min(v,n);a=a==null?0:c(Math.trunc(a)||0);b=b==null?n:c(Math.trunc(b)||0);\n"
"  const r=new Blob([],{type:t==null?'':t});r._u=this._u.slice(a,Math.max(a,b));return r}\n"
" arrayBuffer(){return Promise.resolve(this._u.slice().buffer)} bytes(){return Promise.resolve(this._u.slice())} text(){return Promise.resolve(u8dec(this._u))}\n"
" get [Symbol.toStringTag](){return 'Blob'}}\n"
"class File extends Blob{constructor(p,name,o){if(arguments.length<2)throw new TypeError('File: nom kerak');super(p,o);this.name=String(name);\n"
"  this.lastModified=o&&o.lastModified!=null?Number(o.lastModified):Date.now()} get [Symbol.toStringTag](){return 'File'}}\n"
"class FormData{constructor(form){this._e=[];if(form==null)return;if(!form.querySelectorAll)throw new TypeError('FormData: forma kerak');\n"
"  for(const el of form.querySelectorAll('input,select,textarea')){const n=el.getAttribute('name');if(!n||el.hasAttribute('disabled'))continue;\n"
"   const t=(el.getAttribute('type')||'').toLowerCase();if(['submit','button','reset','image','file'].includes(t))continue;\n"
"   if(t==='checkbox'||t==='radio'){if(el.checked)this._e.push([n,el.getAttribute('value')?\?'on'])}else this._e.push([n,String(el.value?\?'')])}}\n"
" _v(v,f){if(v instanceof Blob){if(!(v instanceof File)||f!==undefined){const r=new File([],f!==undefined?String(f):(v instanceof File?v.name:'blob'),{type:v.type});r._u=v._u;return r}return v}return String(v)}\n"
" append(n,v,f){this._e.push([String(n),this._v(v,f)])}\n"
" set(n,v,f){n=String(n);const val=this._v(v,f),i=this._e.findIndex(e=>e[0]===n);if(i<0){this._e.push([n,val]);return}this._e[i]=[n,val];this._e=this._e.filter((e,j)=>j<=i||e[0]!==n)}\n"
" get(n){n=String(n);const e=this._e.find(e=>e[0]===n);return e?e[1]:null} getAll(n){n=String(n);return this._e.filter(e=>e[0]===n).map(e=>e[1])}\n"
" has(n){n=String(n);return this._e.some(e=>e[0]===n)} delete(n){n=String(n);this._e=this._e.filter(e=>e[0]!==n)}\n"
" *entries(){for(const e of this._e.slice())yield [e[0],e[1]]} *keys(){for(const e of this._e.slice())yield e[0]} *values(){for(const e of this._e.slice())yield e[1]}\n"
" [Symbol.iterator](){return this.entries()} forEach(f,t){for(const e of this._e.slice())f.call(t,e[1],e[0],this)} get [Symbol.toStringTag](){return 'FormData'}}\n"
"const multipart=fd=>{const B='----NurFormBoundary'+Math.random().toString(36).slice(2)+Date.now().toString(36);const esc=x=>x.replace(/\\r\\n|\\r|\\n/g,'%0D%0A').replace(/\"/g,'%22');\n"
"  const parts=[];for(const [n,v] of fd._e){if(v instanceof File){parts.push('--'+B+'\\r\\nContent-Disposition: form-data; name=\"'+esc(n)+'\"; filename=\"'+esc(v.name)+'\"\\r\\nContent-Type: '+(v.type||'application/octet-stream')+'\\r\\n\\r\\n',v,'\\r\\n')}\n"
"   else parts.push('--'+B+'\\r\\nContent-Disposition: form-data; name=\"'+esc(n)+'\"\\r\\n\\r\\n'+v.replace(/\\r(?!\\n)|(?<!\\r)\\n/g,'\\r\\n')+'\\r\\n')}\n"
"  parts.push('--'+B+'--\\r\\n');return [new Blob(parts)._u.buffer,'multipart/form-data; boundary='+B]};\n"
"const bodyOf=(b,h)=>{if(b==null)return [null,null];if(b instanceof URLSearchParams)return [String(b),'application/x-www-form-urlencoded;charset=UTF-8'];\n"
" if(typeof b==='string')return [b,'text/plain;charset=UTF-8'];if(b instanceof FormData)return multipart(b);if(b instanceof Blob)return [b._u.slice().buffer,b.type||null];\n"
" if(b instanceof ArrayBuffer)return [b.slice(0),null];if(ArrayBuffer.isView(b))return [u8of(b).slice().buffer,null];return [String(b),'text/plain;charset=UTF-8']};\n"
"class Response{constructor(b,o){o=o||{};this.status=o.status??200;this.ok=this.status>=200&&this.status<300;this.statusText=o.statusText||'';\n"
" this.headers=new Headers(o.headers);this.url=o.url||'';this.redirected=!!o.redirected;this.type='basic';this.bodyUsed=false;\n"
" if(b==null)this._u=new Uint8Array(0);else{const [x,ct]=bodyOf(b);this._u=typeof x==='string'?new Uint8Array(D.utf8enc(x)):new Uint8Array(x);if(ct&&!this.headers.has('content-type'))this.headers.set('content-type',ct)}}\n"
" _use(){if(this.bodyUsed)return Promise.reject(new TypeError('body allaqachon o‘qilgan'));this.bodyUsed=true;return Promise.resolve(this._u)}\n"
" text(){return this._use().then(u8dec)} json(){return this.text().then(JSON.parse)} arrayBuffer(){return this._use().then(u=>u.slice().buffer)}\n"
" bytes(){return this._use().then(u=>u.slice())} blob(){return this._use().then(u=>new Blob([u],{type:this.headers.get('content-type')||''}))}\n"
" formData(){return this.text().then(t=>{const f=new FormData();for(const [k,v] of new URLSearchParams(t))f.append(k,v);return f})}\n"
" clone(){if(this.bodyUsed)throw new TypeError('body allaqachon o‘qilgan');const r=new Response(null,{status:this.status,statusText:this.statusText,headers:this.headers,url:this.url});r._u=this._u;r.redirected=this.redirected;return r}}\n"
"class TextEncoder{get encoding(){return 'utf-8'} encode(s){return new Uint8Array(D.utf8enc(s===undefined?'':String(s)))}\n"
" encodeInto(s,dst){const u=this.encode(s);let n=Math.min(u.length,dst.length);if(n<u.length)while(n>0&&(u[n]&0xC0)===0x80)n--;dst.set(u.subarray(0,n));return {read:u8dec(u.subarray(0,n)).length,written:n}}}\n"
"class TextDecoder{constructor(l,o){l=l===undefined?'utf-8':String(l).trim().toLowerCase();if(!['utf-8','utf8','unicode-1-1-utf-8'].includes(l))throw new RangeError('TextDecoder: faqat utf-8');\n"
"  this.fatal=!!(o&&o.fatal);this.ignoreBOM=!!(o&&o.ignoreBOM)} get encoding(){return 'utf-8'}\n"
" decode(b){if(b===undefined)return '';const u=u8of(b instanceof Blob?new Uint8Array(0):b);return D.utf8dec(u.buffer,u.byteOffset,u.length,this.fatal)}}\n"
"const B64='ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';\n"
"function btoa(s){s=String(s);let o='';for(let i=0;i<s.length;i+=3){const a=s.charCodeAt(i),b=s.charCodeAt(i+1),c=s.charCodeAt(i+2);\n"
"  if(a>255||b>255||c>255){const e=new Error('btoa: Latin-1 dan tashqari belgi');e.name='InvalidCharacterError';throw e}\n"
"  const n=a<<16|(b||0)<<8|(c||0);o+=B64[n>>18&63]+B64[n>>12&63]+(i+1<s.length?B64[n>>6&63]:'=')+(i+2<s.length?B64[n&63]:'=')}return o}\n"
"function atob(s){s=String(s).replace(/[\\t\\n\\f\\r ]/g,'');if(s.length%4===0)s=s.replace(/==?$/,'');\n"
"  if(s.length%4===1||/[^A-Za-z0-9+\\/]/.test(s)){const e=new Error('atob: noto‘g‘ri base64');e.name='InvalidCharacterError';throw e}\n"
"  let o='',bits=0,n=0;for(const ch of s){n=n<<6|B64.indexOf(ch);bits+=6;if(bits>=8){bits-=8;o+=String.fromCharCode(n>>bits&255)}}return o}\n"
"function fetch(input,init){init=init||{};return new Promise((res,rej)=>{const url=typeof input==='string'?input:(input&&input.url)||String(input);\n"
" const h=new Headers(init.headers);const [b,ct]=bodyOf(init.body);const cred=init.credentials||'same-origin';\n"
" try{D.http(String(init.method||'GET'),url,b,b==null?null:(h.get('content-type')||ct),cred==='include'?2:cred==='omit'?0:1,(st,text,fu,ctype,err)=>{\n"
"  if(st<=0)rej(new TypeError('Failed to fetch'+(err?' ('+err+')':'')));else res(new Response(text,{status:st,url:fu,headers:{'content-type':ctype},redirected:fu!==D.resolve(url)}))})}catch(e){rej(e)}})}\n"
"class XMLHttpRequest{constructor(){Object.assign(this,{readyState:0,status:0,statusText:'',responseText:'',response:'',responseType:'',responseURL:'',withCredentials:false,timeout:0,\n"
"  onload:null,onerror:null,onreadystatechange:null,onloadend:null,onabort:null,ontimeout:null,onloadstart:null,onprogress:null});this._h=new Headers();this._l={};this._ct=''}\n"
" open(m,u){this._m=String(m);this._u=String(u);this._ab=false;this.readyState=1;this._fire('readystatechange')}\n"
" setRequestHeader(k,v){this._h.append(k,v)} overrideMimeType(){}\n"
" getResponseHeader(k){return String(k).toLowerCase()==='content-type'&&this._ct?this._ct:null}\n"
" getAllResponseHeaders(){return this._ct?'content-type: '+this._ct+'\\r\\n':''}\n"
" addEventListener(t,f){(this._l[t]||(this._l[t]=[])).push(f)} removeEventListener(t,f){if(this._l[t])this._l[t]=this._l[t].filter(x=>x!==f)}\n"
" _fire(t){const e={type:t,target:this,currentTarget:this,loaded:this.responseText.length,total:this.responseText.length};const f=this['on'+t];\n"
"  if(typeof f==='function')invoke(this,f,e);for(const g of (this._l[t]||[]).slice())invoke(this,g,e)}\n"
" abort(){if(this.readyState===0||this.readyState===4)return;this._ab=true;this.readyState=4;this._fire('readystatechange');this._fire('abort');this._fire('loadend');this.readyState=0}\n"
" send(body){if(this.readyState!==1)throw new Error('InvalidStateError');const [b,ct]=bodyOf(body);this._fire('loadstart');\n"
"  try{D.http(this._m,this._u,b,b==null?null:(this._h.get('content-type')||ct),this.withCredentials?2:1,(st,text,fu,ctype,err)=>{if(this._ab)return;\n"
"   if(st<=0){this.readyState=4;this.status=0;this._fire('readystatechange');this._fire('error');this._fire('loadend');return}\n"
"   this.status=st;this.statusText=st===200?'OK':'';this.responseURL=fu;this._ct=ctype;const rt=this.responseType;this.responseText=rt===''||rt==='text'||rt==='json'?D.utf8dec(text,0,undefined,false):'';\n"
"   if(rt==='json'){try{this.response=JSON.parse(this.responseText)}catch(e){this.response=null}}else if(rt==='arraybuffer')this.response=text;else if(rt==='blob')this.response=new Blob([text],{type:ctype});else this.response=this.responseText;\n"
"   this.readyState=2;this._fire('readystatechange');this.readyState=3;this._fire('readystatechange');this.readyState=4;this._fire('readystatechange');this._fire('load');this._fire('loadend')})}catch(e){report(e);D.setTimer(()=>{this.readyState=4;this._fire('readystatechange');this._fire('error');this._fire('loadend')},0,false)}}}\n"
"Object.assign(XMLHttpRequest,{UNSENT:0,OPENED:1,HEADERS_RECEIVED:2,LOADING:3,DONE:4});\n"
"class WebSocket{constructor(url,protocols){const ps=protocols==null?[]:Array.isArray(protocols)?protocols.map(String):[String(protocols)];\n"
"  const tok=/^[!#$%&'*+\\-.^_`|~0-9A-Za-z]+$/;if(new Set(ps).size!==ps.length||ps.some(p=>!tok.test(p))){const e=new Error('WebSocket: noto\\u2018g\\u2018ri protokol');e.name='SyntaxError';throw e}\n"
"  const u=String(url);Object.assign(this,{url:/^wss?:/i.test(u)?u:D.resolve(u).replace(/^http/i,'ws'),readyState:0,protocol:'',extensions:'',binaryType:'blob',\n"
"  onopen:null,onmessage:null,onerror:null,onclose:null});this._l={};this._id=D.wsOpen(u,ps.join(', '),(t,d,c,cl)=>this._ev(t,d,c,cl))}\n"
" get bufferedAmount(){return this._id>=0?D.wsBuffered(this._id):0}\n"
" addEventListener(t,f){if(typeof f!=='function'&&!(f&&f.handleEvent))return;const l=this._l[t]||(this._l[t]=[]);if(!l.includes(f))l.push(f)}\n"
" removeEventListener(t,f){if(this._l[t])this._l[t]=this._l[t].filter(x=>x!==f)}\n"
" dispatchEvent(e){this._fire(e.type,e);return true}\n"
" _fire(t,props){const e=props instanceof Event?props:Object.assign(new Event(t),props||{});try{Object.defineProperty(e,'target',{value:this,configurable:true});Object.defineProperty(e,'currentTarget',{value:this,configurable:true})}catch(x){}\n"
"  const f=this['on'+t];if(typeof f==='function')invoke(this,f,e);for(const g of (this._l[t]||[]).slice())invoke(this,typeof g==='function'?g:e=>g.handleEvent(e),e)}\n"
" _ev(t,d,c,cl){if(t===1){if(this.readyState!==0)return;this.readyState=1;this.protocol=d;this._fire('open')}\n"
"  else if(t===2||t===3){if(this.readyState!==1)return;if(t===3&&this.binaryType==='blob')d=new Blob([d]);this._fire('message',{data:d,origin:this.url.replace(/^(wss?:\\/\\/[^\\/?#]*).*$/i,'$1')})}\n"
"  else if(t===4){this._err=1;this._fire('error')}\n"
"  else if(t===5){this.readyState=3;this._id=-1;if(this._abort){if(!this._err)this._fire('error');c=1006;d='';cl=0}this._fire('close',{code:c,reason:d,wasClean:!!cl})}}\n"
" send(d){if(this.readyState===0){const e=new Error('WebSocket hali ulanmagan');e.name='InvalidStateError';throw e}if(this.readyState!==1)return;\n"
"  let v=d;if(v instanceof Blob)v=v._u.slice().buffer;if(typeof v!=='string'&&!(v instanceof ArrayBuffer))v=ArrayBuffer.isView(v)?v.buffer.slice(v.byteOffset,v.byteOffset+v.byteLength):String(v);\n"
"  if(D.wsSend(this._id,v)<0){this.readyState=2;D.wsClose(this._id,1009,'')}}\n"
" close(code,reason){if(code!==undefined){code=Number(code);if(!(code===1000||(code>=3000&&code<=4999))){const e=new Error('noto\\u2018g\\u2018ri yopish kodi');e.name='InvalidAccessError';throw e}}\n"
"  reason=reason===undefined?'':String(reason);if(unescape(encodeURIComponent(reason)).length>123){const e=new Error('sabab juda uzun');e.name='SyntaxError';throw e}\n"
"  if(this.readyState>=2)return;if(this.readyState===0)this._abort=1;this.readyState=2;D.wsClose(this._id,code===undefined?(reason?1000:0):code,reason)}}\n"
"for(const o of [WebSocket,WebSocket.prototype])Object.assign(o,{CONNECTING:0,OPEN:1,CLOSING:2,CLOSED:3});\n"
"Object.assign(g,{URL,URLSearchParams,Headers,Response,fetch,XMLHttpRequest,WebSocket,Blob,File,FormData,TextEncoder,TextDecoder,atob,btoa});\n"
"g.__dispatch=(n,t,p)=>{const e=new Event(t,{bubbles:t!=='load'&&t!=='focus'&&t!=='blur'});\n"
"if(p){const cx=p[0],cy=p[1],px=p[2],py=p[3],up=p[4];let ox=cx,oy=cy;if(n&&D.type(n)===1){const m=D.metrics(n);if(m){ox=cx-m[0];oy=cy-m[1]}}\n"
" const pt={clientX:cx,clientY:cy,pageX:px,pageY:py,screenX:cx,screenY:cy,identifier:0,target:n,radiusX:10,radiusY:10,force:up?0:1};\n"
" Object.assign(e,{clientX:cx,clientY:cy,pageX:px,pageY:py,screenX:cx,screenY:cy,offsetX:ox,offsetY:oy,x:cx,y:cy,button:0,buttons:up?0:1,\n"
"  pointerId:1,pointerType:'touch',isPrimary:true,width:20,height:20,pressure:up?0:0.5,detail:1});\n"
" if(t.startsWith('touch')){const L=up?[]:[pt];e.touches=L;e.targetTouches=L;e.changedTouches=[pt]}}\n"
"return fire(n||g,e)};\n"
"g.__runTimer=f=>{if(typeof f==='function')f();else (0,eval)(f)};\n"
"g.__report=report;\n"
"const CTX=new WeakMap();\n"
"const CAPS={butt:0,round:1,square:2},JOINS={miter:0,round:1,bevel:2};\n"
"const COPS={'source-over':0,'destination-out':1,'copy':2,'destination-over':3,'lighter':4};\n"
"const TALIGN={start:0,left:0,center:1,end:2,right:2},TBASE={alphabetic:0,top:1,hanging:1,middle:2,bottom:3,ideographic:3};\n"
"class CanvasGradient{constructor(k,a){this._k=k;this._a=a;this._s=[]}addColorStop(o,c){o=+o;if(!(o>=0&&o<=1))throw new RangeError('offset');this._s.push(o,String(c))}}\n"
"class CanvasPattern{}\n"
"class ImageData{constructor(a,b,c){if(a instanceof Uint8ClampedArray){this.width=b>>>0;this.height=c===undefined?(a.length/4/this.width)>>>0:c>>>0;this.data=a}else{this.width=a>>>0;this.height=b>>>0;if(!this.width||!this.height)throw new RangeError('ImageData');this.data=new Uint8ClampedArray(this.width*this.height*4)}}}\n"
"class Path2D{constructor(p){this._o=p instanceof Path2D?p._o.slice():[]}addPath(p){if(p instanceof Path2D)this._o.push(...p._o)}}\n"
"for(const m of ['moveTo','lineTo','closePath','quadraticCurveTo','bezierCurveTo','arc','arcTo','ellipse','rect','roundRect'])Path2D.prototype[m]=function(...a){this._o.push([m,a])};\n"
"function fontParse(f){const m=/(\\d*\\.?\\d+)\\s*(px|pt|em|rem)/i.exec(f);let px=10;if(m){px=+m[1];const u=m[2].toLowerCase();if(u==='pt')px*=4/3;else if(u!=='px')px*=16}let w=1;const b=/\\b(bold|bolder|[6-9]00)\\b/i.test(f),md=/\\b500\\b/.test(f),l=/\\b(lighter|[1-3]00)\\b/i.test(f);if(b)w=3;else if(md)w=2;else if(l)w=0;return [px,w]}\n"
"class CanvasRenderingContext2D{\n"
"constructor(el){this.canvas=el;this._s={fs:'#000000',ss:'#000000',lw:1,cap:'butt',join:'miter',ml:10,ga:1,op:'source-over',font:'10px sans-serif',ta:'start',tb:'alphabetic',dash:[],dashOff:0,smooth:true};this._st=[]}\n"
"_c(...a){return D.cv(this.canvas,...a)}\n"
"_paint(st,v){if(v instanceof CanvasGradient)return D.cv(this.canvas,4,st,v._k,...v._a,v._s);if(typeof v==='string')return D.cv(this.canvas,4,st,0,v);return false}\n"
"get fillStyle(){return this._s.fs}set fillStyle(v){if(this._paint(0,v))this._s.fs=v}\n"
"get strokeStyle(){return this._s.ss}set strokeStyle(v){if(this._paint(1,v))this._s.ss=v}\n"
"get lineWidth(){return this._s.lw}set lineWidth(v){v=+v;if(v>0&&isFinite(v)){this._s.lw=v;this._c(5,v)}}\n"
"get lineCap(){return this._s.cap}set lineCap(v){if(v in CAPS){this._s.cap=v;this._c(5,NaN,CAPS[v],-1,NaN)}}\n"
"get lineJoin(){return this._s.join}set lineJoin(v){if(v in JOINS){this._s.join=v;this._c(5,NaN,-1,JOINS[v],NaN)}}\n"
"get miterLimit(){return this._s.ml}set miterLimit(v){v=+v;if(v>0&&isFinite(v)){this._s.ml=v;this._c(5,NaN,-1,-1,v)}}\n"
"get globalAlpha(){return this._s.ga}set globalAlpha(v){v=+v;if(v>=0&&v<=1){this._s.ga=v;this._c(6,v)}}\n"
"get globalCompositeOperation(){return this._s.op}set globalCompositeOperation(v){if(v in COPS){this._s.op=v;this._c(7,COPS[v])}}\n"
"get font(){return this._s.font}set font(v){v=String(v);const p=fontParse(v);this._s.font=v;this._c(8,p[0],p[1],-1,-1)}\n"
"get textAlign(){return this._s.ta}set textAlign(v){if(v in TALIGN){this._s.ta=v;this._c(8,NaN,-1,TALIGN[v],-1)}}\n"
"get textBaseline(){return this._s.tb}set textBaseline(v){if(v in TBASE){this._s.tb=v;this._c(8,NaN,-1,-1,TBASE[v])}}\n"
"get lineDashOffset(){return this._s.dashOff}set lineDashOffset(v){this._s.dashOff=+v||0}\n"
"get imageSmoothingEnabled(){return this._s.smooth}set imageSmoothingEnabled(v){this._s.smooth=!!v}\n"
"setLineDash(a){if(Array.isArray(a))this._s.dash=a.map(Number)}getLineDash(){return this._s.dash.slice()}\n"
"save(){this._st.push(Object.assign({},this._s));this._c(1)}\n"
"restore(){if(this._st.length){this._s=this._st.pop();this._c(2)}}\n"
"reset(){const w=this.canvas.width;this.canvas.width=w;this._s=new CanvasRenderingContext2D(this.canvas)._s;this._st=[]}\n"
"translate(x,y){this._c(3,1,0,0,1,+x,+y)}\n"
"scale(x,y){this._c(3,+x,0,0,+y,0,0)}\n"
"rotate(a){a=+a;this._c(3,Math.cos(a),Math.sin(a),-Math.sin(a),Math.cos(a),0,0)}\n"
"transform(a,b,c,d,e,f){this._c(3,+a,+b,+c,+d,+e,+f)}\n"
"setTransform(a,b,c,d,e,f){if(a===undefined)a={a:1,b:0,c:0,d:1,e:0,f:0};if(typeof a==='object')this._c(3,a.a,a.b,a.c,a.d,a.e,a.f,true);else this._c(3,+a,+b,+c,+d,+e,+f,true)}\n"
"resetTransform(){this._c(3,1,0,0,1,0,0,true)}\n"
"getTransform(){const m=this._c(35);return {a:m[0],b:m[1],c:m[2],d:m[3],e:m[4],f:m[5],is2D:true,isIdentity:m[0]===1&&m[1]===0&&m[2]===0&&m[3]===1&&m[4]===0&&m[5]===0}}\n"
"beginPath(){this._c(10)}\n"
"moveTo(x,y){this._c(11,+x,+y)}\n"
"lineTo(x,y){this._c(12,+x,+y)}\n"
"closePath(){this._c(13)}\n"
"quadraticCurveTo(a,b,x,y){this._c(14,+a,+b,+x,+y)}\n"
"bezierCurveTo(a,b,c,d,x,y){this._c(15,+a,+b,+c,+d,+x,+y)}\n"
"arc(x,y,r,s,e,ccw){if(+r<0)throw new RangeError('radius');this._c(16,+x,+y,+r,+s,+e,!!ccw)}\n"
"arcTo(a,b,c,d,r){if(+r<0)throw new RangeError('radius');this._c(17,+a,+b,+c,+d,+r)}\n"
"ellipse(x,y,rx,ry,rot,s,e,ccw){if(+rx<0||+ry<0)throw new RangeError('radius');this._c(18,+x,+y,+rx,+ry,+rot,+s,+e,!!ccw)}\n"
"rect(x,y,w,h){this._c(19,+x,+y,+w,+h)}\n"
"roundRect(x,y,w,h,r){if(Array.isArray(r))r=r[0];if(typeof r==='object'&&r)r=r.x;this._c(20,+x,+y,+w,+h,+(r||0))}\n"
"_path(p){if(p instanceof Path2D){this._c(10);for(const [m,a] of p._o)this[m](...a);return true}return false}\n"
"fill(p,r){if(!this._path(p))r=p;this._c(21,r==='evenodd')}\n"
"stroke(p){this._path(p);this._c(22)}\n"
"clip(p,r){if(!this._path(p))r=p;this._c(23,r==='evenodd')}\n"
"isPointInPath(p,x,y,r){if(this._path(p))return this._c(24,+x,+y,r==='evenodd');return this._c(24,+p,+x,y==='evenodd')}\n"
"isPointInStroke(){return false}\n"
"fillRect(x,y,w,h){this._c(25,+x,+y,+w,+h)}\n"
"strokeRect(x,y,w,h){this._c(26,+x,+y,+w,+h)}\n"
"clearRect(x,y,w,h){this._c(27,+x,+y,+w,+h)}\n"
"fillText(t,x,y,m){this._c(28,String(t),+x,+y,m===undefined?0:+m,false)}\n"
"strokeText(t,x,y,m){this._c(28,String(t),+x,+y,m===undefined?0:+m,true)}\n"
"measureText(t){const w=this._c(29,String(t)),px=fontParse(this._s.font)[0];return {width:w,actualBoundingBoxLeft:0,actualBoundingBoxRight:w,actualBoundingBoxAscent:px*0.72,actualBoundingBoxDescent:px*0.2,fontBoundingBoxAscent:px*0.97,fontBoundingBoxDescent:px*0.24}}\n"
"createLinearGradient(x0,y0,x1,y1){return new CanvasGradient(1,[+x0,+y0,0,+x1,+y1,0])}\n"
"createRadialGradient(x0,y0,r0,x1,y1,r1){return new CanvasGradient(2,[+x0,+y0,+r0,+x1,+y1,+r1])}\n"
"createConicGradient(a,x,y){return new CanvasGradient(2,[+x,+y,0,+x,+y,1e9])}\n"
"createPattern(){return null}\n"
"drawImage(img,...a){if(img instanceof ImageData)return;if(!(img instanceof D.Node))throw new TypeError('drawImage');if(a.length!==2&&a.length!==4&&a.length!==8)throw new TypeError('drawImage');this._c(30,img,...a.map(Number))}\n"
"createImageData(w,h){if(w instanceof ImageData)return new ImageData(w.width,w.height);return new ImageData(Math.abs(w|0),Math.abs(h|0))}\n"
"getImageData(x,y,w,h){w|=0;h|=0;if(w<0){x+=w;w=-w}if(h<0){y+=h;h=-h}if(!w||!h)throw new RangeError('IndexSizeError');return new ImageData(new Uint8ClampedArray(this._c(31,+x,+y,w,h)),w,h)}\n"
"putImageData(d,x,y){const b=d.data;const buf=b.byteOffset===0&&b.byteLength===b.buffer.byteLength?b.buffer:b.slice().buffer;this._c(32,buf,d.width,d.height,+x,+y)}\n"
"}\n"
"def(P,'getContext',function(){return function(t){if(D.type(this)!==1||D.tag(this)!=='CANVAS')return null;if(String(t).toLowerCase()!=='2d')return null;let c=CTX.get(this);if(!c){D.cv(this,0);c=new CanvasRenderingContext2D(this);CTX.set(this,c)}return c}});\n"
"{const isA=e=>D.type(e)===1&&D.tag(e)==='AUDIO';\n"
"const meth=(k,f)=>def(P,k,function(){if(!isA(this))return undefined;const el=this;return(...a)=>f(el,...a)});\n"
"meth('play',e=>{D.au(e,0);return Promise.resolve()});meth('pause',e=>{D.au(e,1)});meth('load',e=>{D.au(e,8)});\n"
"meth('canPlayType',(e,t)=>/^audio\\/(mpeg|mp3|ogg|wav|wave|x-wav|vorbis)/i.test(String(t))?'maybe':'');meth('fastSeek',(e,t)=>{D.au(e,3,+t)});\n"
"def(P,'currentTime',function(){return isA(this)?D.au(this,2):undefined},function(v){if(isA(this))D.au(this,3,+v)});\n"
"def(P,'duration',function(){return isA(this)?D.au(this,4):undefined});\n"
"for(const [k,b] of [['paused',1],['ended',2]])def(P,k,function(){return isA(this)?!!(D.au(this,5)&b):undefined});\n"
"def(P,'volume',function(){return isA(this)?D.au(this,6):undefined},function(v){if(!isA(this))return;v=+v;if(!(v>=0&&v<=1))throw new RangeError('volume 0..1 oralig\\'ida bo\\'lishi kerak');D.au(this,7,v)});\n"
"def(P,'readyState',function(){return isA(this)?(D.au(this,5)&8?4:0):undefined});\n"
"def(P,'networkState',function(){if(!isA(this))return undefined;const s=D.au(this,5);return s&4?2:s&16?3:1});\n"
"def(P,'error',function(){return isA(this)?(D.au(this,5)&16?{code:4,message:'MEDIA_ERR_SRC_NOT_SUPPORTED'}:null):undefined});\n"
"def(P,'playbackRate',function(){return isA(this)?1:undefined},function(){});\n"
"def(P,'preload',function(){return isA(this)?'auto':undefined},function(){});\n"
"for(const k of ['controls','autoplay','loop','muted'])def(P,k,function(){return isA(this)?D.getAttr(this,k)!=null:undefined},function(v){if(!isA(this))return;if(v)D.setAttr(this,k,'');else D.rmAttr(this,k)});\n"
"globalThis.Audio=function(src){const e=document.createElement('audio');if(src!==undefined)e.setAttribute('src',String(src));return e};}\n"
"for(const [k,i] of [['width',0],['height',1]])def(P,k,function(){if(D.type(this)===1&&D.tag(this)==='CANVAS')return D.cv(this,33)[i];if(D.type(this)===1&&D.tag(this)==='IMG'){const v=D.getAttr(this,k);return v==null?0:(v|0)}return undefined},function(v){if(D.type(this)===1)D.setAttr(this,k,String(Math.max(0,v|0)))});\n"
"def(P,'toDataURL',function(){return function(){return 'data:,'}});\n"
"def(P,'toBlob',function(){return function(cb){setTimeout(()=>cb(null),0)}});\n"
"Object.assign(g,{CanvasRenderingContext2D,CanvasGradient,CanvasPattern,ImageData,Path2D});\n"
"})(__dom);\n";

/* ---------- Bajarish ---------- */
static void report_exc(jsx_t *x) {
    JSValue e = JS_GetException(x->ctx);
    if (x->killed) {
        fprintf(stderr, "js: skript juda uzoq ishladi — to'xtatildi\n");
    } else {
        JSValue glob = JS_GetGlobalObject(x->ctx);
        JSValue rep = JS_GetPropertyStr(x->ctx, glob, "__report");
        JS_FreeValue(x->ctx, glob);
        if (JS_IsFunction(x->ctx, rep)) {
            x->deadline = mono() + 0.05;
            JSValue r = JS_Call(x->ctx, rep, JS_UNDEFINED, 1, (JSValueConst *)&e);
            JS_FreeValue(x->ctx, r);
        } else {
            const char *s = JS_ToCString(x->ctx, e);
            fprintf(stderr, "js: %s\n", s ? s : "?");
            JS_FreeCString(x->ctx, s);
        }
        JS_FreeValue(x->ctx, rep);
    }
    JS_FreeValue(x->ctx, e);
}

static void begin(jsx_t *x, double budget) {
    JS_UpdateStackTop(x->rt);
    x->killed = 0;
    x->deadline = mono() + budget;
}

static void run_jobs(jsx_t *x) {
    JSContext *c;
    for (int i = 0; i < MAX_JOBS; i++) {
        x->deadline = mono() + EVENT_BUDGET;
        x->killed = 0;
        int r = JS_ExecutePendingJob(x->rt, &c);
        if (r <= 0) {
            if (r < 0) report_exc(x);
            break;
        }
    }
    x->deadline = 0;
}

static void js_teardown(hdoc_t *d) {
    jsx_t *x = d->js;
    if (!x) return;
    for (int i = 0; i < x->ntimers; i++) JS_FreeValue(x->ctx, x->timers[i].fn);
    free(x->timers);
    for (int i = 0; i < MAX_REQS; i++) /* tugamagan so'rovlar: oqim o'zi ozod qiladi */
        if (x->reqs[i]) {
            req_unref(x->reqs[i]);
            JS_FreeValue(x->ctx, x->req_cb[i]);
        }
    for (int i = 0; i < MAX_WS; i++) /* ochiq WebSocket'lar: oqim 1001 bilan yopadi */
        if (x->ws[i]) {
            pthread_mutex_lock(&ws_mu);
            x->ws[i]->abandoned = 1;
            pthread_mutex_unlock(&ws_mu);
            jws_wake(x->ws[i]);
            jws_unref(x->ws[i]);
            JS_FreeValue(x->ctx, x->ws_cb[i]);
        }
    JS_FreeValue(x->ctx, x->dispatch);
    JS_FreeValue(x->ctx, x->run_timer);
    JS_FreeValue(x->ctx, x->wa_tick);
    wa_drop_owner(x);
    if (d->dom)
        for (dnode_t *n = d->dom->all; n; n = n->all_next)
            if (n->js) {
                JS_FreeValue(x->ctx, *(JSValue *)n->js);
                free(n->js);
                n->js = NULL;
            }
    JS_FreeContext(x->ctx);
    JS_FreeRuntime(x->rt);
    free(x);
    d->js = NULL;
}

int bjs_active(const hdoc_t *d) { return d && d->js; }

static int dispatch_to(jsx_t *x, dnode_t *target, const char *type);
static int dispatch_pt(jsx_t *x, dnode_t *target, const char *type, const double *pt);

int bjs_start(hdoc_t *d, const bjs_host_t *host) {
    if (!d || d->js || !d->nscripts || !html_js_enabled) return 0;
    if (!dom_build(d)) return -1;
    if (!node_class) JS_NewClassID(&node_class);
    jsx_t *x = calloc(1, sizeof(*x));
    if (!x) return -1;
    x->d = d;
    x->host = *host;
    x->dispatch = x->run_timer = JS_UNDEFINED;
    for (int i = 0; i < MAX_REQS; i++) x->req_cb[i] = JS_UNDEFINED;
    for (int i = 0; i < MAX_WS; i++) x->ws_cb[i] = JS_UNDEFINED;
    x->rt = JS_NewRuntime();
    if (!x->rt) { free(x); return -1; }
    JS_SetMemoryLimit(x->rt, JS_MEM_LIMIT);
    JS_SetMaxStackSize(x->rt, JS_STACK);
    JS_SetInterruptHandler(x->rt, interrupt, x);
    JSClassDef cd = { .class_name = "HTMLElement" };
    JS_NewClass(x->rt, node_class, &cd);
    x->ctx = JS_NewContext(x->rt);
    if (!x->ctx) { JS_FreeRuntime(x->rt); free(x); return -1; }
    JS_SetContextOpaque(x->ctx, x);
    d->js = x;
    d->js_free = js_teardown;

    JSValue proto = JS_NewObject(x->ctx);
    JS_SetClassProto(x->ctx, node_class, JS_DupValue(x->ctx, proto));
    JSValue domo = JS_NewObject(x->ctx);
    JS_SetPropertyFunctionList(x->ctx, domo, dom_funcs, (int)(sizeof(dom_funcs) / sizeof(dom_funcs[0])));
    JS_SetPropertyStr(x->ctx, domo, "proto", proto);
    wa_js_register(x->ctx, domo);
    JSValue glob = JS_GetGlobalObject(x->ctx);
    JS_SetPropertyStr(x->ctx, glob, "__dom", domo);

    begin(x, 2.0);
    JSValue r = JS_Eval(x->ctx, prelude, sizeof(prelude) - 1, "<nur>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(r)) report_exc(x);
    JS_FreeValue(x->ctx, r);
    r = JS_Eval(x->ctx, webaudio_js, strlen(webaudio_js), "<webaudio>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(r)) report_exc(x);
    JS_FreeValue(x->ctx, r);
    x->wa_tick = JS_GetPropertyStr(x->ctx, glob, "__waTick");
    {
        JSAtom wt = JS_NewAtom(x->ctx, "__waTick");
        JS_DeleteProperty(x->ctx, glob, wt, 0);
        JS_FreeAtom(x->ctx, wt);
    }
    x->dispatch = JS_GetPropertyStr(x->ctx, glob, "__dispatch");
    x->run_timer = JS_GetPropertyStr(x->ctx, glob, "__runTimer");
    JSAtom at = JS_NewAtom(x->ctx, "__dom");
    JS_DeleteProperty(x->ctx, glob, at, 0);
    JS_FreeAtom(x->ctx, at);

    for (int i = 0; i < d->nscripts; i++) {
        hscript_t *s = &d->scripts[i];
        if (!s->code) continue;
        char name[64];
        snprintf(name, sizeof(name), "script%d.js", i + 1);
        begin(x, SCRIPT_BUDGET);
        r = JS_Eval(x->ctx, s->code, strlen(s->code), name, JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(r)) report_exc(x);
        JS_FreeValue(x->ctx, r);
        run_jobs(x);
    }
    JS_SetPropertyStr(x->ctx, glob, "__ready", JS_TRUE);
    JS_FreeValue(x->ctx, glob);
    bjs_dispatch(d, d->dom->root, "DOMContentLoaded");
    dispatch_to(x, NULL, "load"); /* window */
    return 0;
}

int bjs_dispatch(hdoc_t *d, dnode_t *target, const char *type) {
    jsx_t *x = d ? d->js : NULL;
    if (!x || !target) return 0;
    return dispatch_to(x, target, type);
}

/* target = NULL — window */
static int dispatch_pt(jsx_t *x, dnode_t *target, const char *type, const double *pt) {
    if (!JS_IsFunction(x->ctx, x->dispatch)) return 0;
    begin(x, EVENT_BUDGET);
    JSValue args[3] = { target ? wrap(x->ctx, target) : JS_NULL, JS_NewString(x->ctx, type), JS_UNDEFINED };
    if (pt) {
        args[2] = JS_NewArray(x->ctx);
        for (int i = 0; i < 5; i++) JS_SetPropertyUint32(x->ctx, args[2], (uint32_t)i, JS_NewFloat64(x->ctx, pt[i]));
    }
    JSValue r = JS_Call(x->ctx, x->dispatch, JS_UNDEFINED, 3, (JSValueConst *)args);
    int prevented = 0;
    if (JS_IsException(r)) report_exc(x);
    else prevented = JS_ToBool(x->ctx, r) > 0;
    JS_FreeValue(x->ctx, r);
    JS_FreeValue(x->ctx, args[0]);
    JS_FreeValue(x->ctx, args[1]);
    JS_FreeValue(x->ctx, args[2]);
    run_jobs(x);
    return prevented;
}

static int dispatch_to(jsx_t *x, dnode_t *target, const char *type) { return dispatch_pt(x, target, type, NULL); }

int bjs_dispatch_pt(hdoc_t *d, dnode_t *target, const char *type, double cx, double cy, double px, double py, int up) {
    jsx_t *x = d ? d->js : NULL;
    if (!x || !target) return 0;
    double pt[5] = { cx, cy, px, py, up };
    return dispatch_pt(x, target, type, pt);
}

double bjs_next_timer(hdoc_t *d) {
    jsx_t *x = d ? d->js : NULL;
    if (!x || !x->ntimers) return -1;
    double m = 1e18, now = mono();
    for (int i = 0; i < x->ntimers; i++)
        if (x->timers[i].when < m) m = x->timers[i].when;
    return m > now ? m - now : 0;
}

int bjs_tick(hdoc_t *d) {
    jsx_t *x = d ? d->js : NULL;
    if (!x) return 0;
    int net = req_poll(x);
    net |= ws_poll(x);
    /* Web Audio: tashlab yuborilgan tugunlar FinalizationRegistry orqali C tomoniga xabar qilinadi,
     * u esa faqat GC paytida ishlaydi — tugunlar ko'paysa vaqti-vaqti bilan yig'amiz */
    if (mono() - x->wa_gc > 0.5 && wa_nodes(x) > 48) {
        x->wa_gc = mono();
        JS_RunGC(x->rt);
        run_jobs(x);
    }
    if (wa_pending(x) && JS_IsFunction(x->ctx, x->wa_tick)) { /* Web Audio: tugagan manbalar (onended) */
        begin(x, EVENT_BUDGET);
        JSValue r = JS_Call(x->ctx, x->wa_tick, JS_UNDEFINED, 0, NULL);
        if (JS_IsException(r)) report_exc(x);
        JS_FreeValue(x->ctx, r);
        run_jobs(x);
        net = 1;
    }
    if (!x->ntimers) return net;
    double now = mono();
    /* hozir vaqti kelganlar (bajarilayotganda qo'shilganlari keyingi safar) */
    int ids[64], n = 0;
    for (int i = 0; i < x->ntimers && n < 64; i++)
        if (x->timers[i].when <= now) ids[n++] = x->timers[i].id;
    for (int k = 0; k < n; k++) {
        int i = 0;
        while (i < x->ntimers && x->timers[i].id != ids[k]) i++;
        if (i == x->ntimers) continue; /* oldingi taymer o'chirdi */
        JSValue fn = JS_DupValue(x->ctx, x->timers[i].fn);
        if (x->timers[i].interval) x->timers[i].when = now + x->timers[i].interval / 1000.0;
        else timer_drop(x, i);
        begin(x, EVENT_BUDGET);
        JSValue r = JS_Call(x->ctx, x->run_timer, JS_UNDEFINED, 1, (JSValueConst *)&fn);
        if (JS_IsException(r)) report_exc(x);
        JS_FreeValue(x->ctx, r);
        JS_FreeValue(x->ctx, fn);
        run_jobs(x);
    }
    return n > 0 || net;
}
