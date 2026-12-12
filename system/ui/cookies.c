/* Nur OS — HTTP cookie ombori. Qarang: cookies.h */
#include "cookies.h"

#include <ctype.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

typedef struct {
    char *name, *value;
    char domain[128];
    char path[256];
    int host_only, secure, httponly;
    time_t expires;   /* 0 — sessiya */
    long seq;         /* yaratilish tartibi (eski — kichik) */
} cookie_t;

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static cookie_t *jar;
static int njar;
static long seq;
static char save_path[512];

static time_t real_now(void) { return time(NULL); }
time_t (*cookie_now)(void) = real_now;

/* ---------- URL ---------- */
typedef struct { int secure; char host[128]; char path[1024]; } curl_t;

static int parse_url(const char *url, curl_t *u) {
    memset(u, 0, sizeof(*u));
    if (!strncasecmp(url, "https://", 8)) { u->secure = 1; url += 8; }
    else if (!strncasecmp(url, "http://", 7)) url += 7;
    else return -1;
    int i = 0;
    while (*url && *url != '/' && *url != '?' && *url != '#' && *url != ':') {
        if (i >= (int)sizeof(u->host) - 1) return -1;
        u->host[i++] = (char)tolower((unsigned char)*url++);
    }
    u->host[i] = 0;
    if (!i) return -1;
    while (*url && *url != '/' && *url != '?' && *url != '#') url++; /* port */
    i = 0;
    if (*url != '/') u->path[i++] = '/';
    while (*url && *url != '?' && *url != '#' && i < (int)sizeof(u->path) - 1) u->path[i++] = *url++;
    u->path[i] = 0;
    return 0;
}

static int is_ip(const char *h) {
    for (; *h; h++)
        if (!isdigit((unsigned char)*h) && *h != '.') return 0;
    return 1;
}

static int domain_match(const char *host, const char *dom) {
    size_t hl = strlen(host), dl = strlen(dom);
    if (hl == dl) return !strcmp(host, dom);
    if (hl < dl + 1 || is_ip(host)) return 0;
    return host[hl - dl - 1] == '.' && !strcmp(host + hl - dl, dom);
}

static int path_match(const char *rp, const char *cp) {
    size_t cl = strlen(cp);
    if (strncmp(rp, cp, cl)) return 0;
    return rp[cl] == 0 || cp[cl - 1] == '/' || rp[cl] == '/';
}

static void default_path(const char *p, char *out, int n) {
    const char *s = strrchr(p, '/');
    if (!s || s == p) { snprintf(out, (size_t)n, "/"); return; }
    snprintf(out, (size_t)n, "%.*s", (int)(s - p), p);
}

/* ---------- Sana (RFC 6265 5.1.1, soddalashtirilgan) ---------- */
static time_t parse_date(const char *s) {
    static const char *mon[] = { "jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec" };
    int day = -1, month = -1, year = -1, hh = -1, mm = 0, ss = 0;
    while (*s) {
        while (*s && !isalnum((unsigned char)*s) && *s != ':') s++;
        char tok[32];
        int n = 0;
        while (*s && (isalnum((unsigned char)*s) || *s == ':') && n < 31) tok[n++] = *s++;
        while (*s && (isalnum((unsigned char)*s) || *s == ':')) s++;
        tok[n] = 0;
        if (!n) continue;
        if (hh < 0 && strchr(tok, ':') && sscanf(tok, "%d:%d:%d", &hh, &mm, &ss) >= 2) continue;
        if (isdigit((unsigned char)tok[0])) {
            int v = atoi(tok);
            if (day < 0 && n <= 2) { day = v; continue; }
            if (year < 0 && (n == 2 || n == 4)) { year = v; continue; }
            continue;
        }
        if (month < 0 && n >= 3)
            for (int m = 0; m < 12; m++)
                if (!strncasecmp(tok, mon[m], 3)) { month = m; break; }
    }
    if (year >= 70 && year <= 99) year += 1900;
    if (year >= 0 && year <= 69) year += 2000;
    if (day < 1 || day > 31 || month < 0 || year < 1601 || hh < 0 || hh > 23 || mm > 59 || ss > 59) return -1;
    /* timegm'siz: kunlar soni */
    static const int cum[] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
    long y = year, days = (y - 1970) * 365 + ((y - 1969) / 4) - ((y - 1901) / 100) + ((y - 1601) / 400);
    days += cum[month] + day - 1;
    if (month > 1 && ((y % 4 == 0 && y % 100) || y % 400 == 0)) days++;
    return (time_t)(days * 86400L + hh * 3600L + mm * 60L + ss);
}

/* ---------- Ombor ---------- */
static void drop(int i) {
    free(jar[i].name);
    free(jar[i].value);
    jar[i] = jar[--njar];
}

static void purge_expired(void) {
    time_t now = cookie_now();
    for (int i = njar - 1; i >= 0; i--)
        if (jar[i].expires && jar[i].expires <= now) drop(i);
}

static void save_locked(void) {
    if (!save_path[0]) return;
    char tmp[600];
    snprintf(tmp, sizeof(tmp), "%s.tmp", save_path);
    FILE *f = fopen(tmp, "w");
    if (!f) return;
    for (int i = 0; i < njar; i++) {
        cookie_t *c = &jar[i];
        if (!c->expires) continue;
        fprintf(f, "%s\t%d\t%s\t%d\t%d\t%lld\t%ld\t%s\t%s\n", c->domain, c->host_only, c->path, c->secure, c->httponly,
                (long long)c->expires, c->seq, c->name, c->value);
    }
    if (fclose(f) == 0) rename(tmp, save_path);
    else unlink(tmp);
}

static int valid_text(const char *s, int allow_space) {
    for (; *s; s++) {
        unsigned char ch = (unsigned char)*s;
        if (ch < 0x20 || ch == 0x7f || ch == ';') return 0;
        if (!allow_space && ch == ' ') return 0;
    }
    return 1;
}

/* qo'shish yoki almashtirish (qulf ostida). 1 — doimiy saqlash kerak. */
static int store(cookie_t *nc, int from_js) {
    int persist = nc->expires != 0;
    for (int i = 0; i < njar; i++) {
        cookie_t *c = &jar[i];
        if (strcmp(c->name, nc->name) || strcmp(c->domain, nc->domain) || strcmp(c->path, nc->path)) continue;
        if (from_js && c->httponly) { free(nc->name); free(nc->value); return 0; }
        if (c->expires) persist = 1;
        nc->seq = c->seq; /* yaratilish vaqti saqlanadi */
        free(c->name);
        free(c->value);
        *c = *nc;
        if (nc->expires && nc->expires <= cookie_now()) drop(i);
        return persist;
    }
    if (nc->expires && nc->expires <= cookie_now()) { free(nc->name); free(nc->value); return 0; } /* o'chirish */
    /* chegaralar: shu domenda va jami — eng eskisini chiqaramiz */
    int same = 0, old = -1;
    for (int i = 0; i < njar; i++)
        if (!strcmp(jar[i].domain, nc->domain)) {
            same++;
            if (old < 0 || jar[i].seq < jar[old].seq) old = i;
        }
    if (same >= COOKIE_PER_HOST && old >= 0) { if (jar[old].expires) persist = 1; drop(old); }
    if (njar >= COOKIE_MAX) {
        old = 0;
        for (int i = 1; i < njar; i++)
            if (jar[i].seq < jar[old].seq) old = i;
        if (jar[old].expires) persist = 1;
        drop(old);
    }
    cookie_t *p = realloc(jar, sizeof(*p) * (size_t)(njar + 1));
    if (!p) { free(nc->name); free(nc->value); return 0; }
    jar = p;
    jar[njar++] = *nc;
    return persist;
}

void cookie_set(const char *url, const char *header, int from_js) {
    curl_t u;
    if (!header || parse_url(url, &u) < 0) return;
    size_t hlen = strlen(header);
    if (hlen > COOKIE_MAX_LEN + 1024) return;
    char *h = strdup(header), *save = NULL;
    if (!h) return;
    /* name=value */
    char *nv = strtok_r(h, ";", &save);
    char *eq = nv ? strchr(nv, '=') : NULL;
    if (!eq) { free(h); return; }
    *eq = 0;
    char *name = nv, *value = eq + 1;
    while (*name == ' ' || *name == '\t') name++;
    for (char *e = name + strlen(name); e > name && (e[-1] == ' ' || e[-1] == '\t');) *--e = 0;
    while (*value == ' ' || *value == '\t') value++;
    for (char *e = value + strlen(value); e > value && (e[-1] == ' ' || e[-1] == '\t');) *--e = 0;
    if (!*name || !valid_text(name, 0) || strchr(name, '=') || !valid_text(value, 1) ||
        strlen(name) + strlen(value) > COOKIE_MAX_LEN) { free(h); return; }

    cookie_t c;
    memset(&c, 0, sizeof(c));
    c.host_only = 1;
    snprintf(c.domain, sizeof(c.domain), "%s", u.host);
    default_path(u.path, c.path, sizeof(c.path));
    long max_age = 0;
    int have_max_age = 0;
    time_t exp = 0;
    for (char *a; (a = strtok_r(NULL, ";", &save));) {
        while (*a == ' ' || *a == '\t') a++;
        char *v = strchr(a, '=');
        if (v) *v++ = 0;
        else v = "";
        for (char *e = a + strlen(a); e > a && (e[-1] == ' ' || e[-1] == '\t');) *--e = 0;
        while (*v == ' ' || *v == '\t') v++;
        if (!strcasecmp(a, "secure")) c.secure = 1;
        else if (!strcasecmp(a, "httponly")) c.httponly = 1;
        else if (!strcasecmp(a, "path")) { if (v[0] == '/' && strlen(v) < sizeof(c.path)) snprintf(c.path, sizeof(c.path), "%s", v); }
        else if (!strcasecmp(a, "max-age")) {
            char *end;
            long ma = strtol(v, &end, 10);
            if (*v && !*end) { max_age = ma; have_max_age = 1; }
        } else if (!strcasecmp(a, "expires")) {
            time_t t = parse_date(v);
            if (t >= 0) exp = t ? t : 1;
        } else if (!strcasecmp(a, "domain") && *v) {
            if (*v == '.') v++;
            char d[128];
            int n = 0;
            for (; v[n] && n < 127; n++) d[n] = (char)tolower((unsigned char)v[n]);
            d[n] = 0;
            if (!n || v[n]) { free(h); return; }
            if (!domain_match(u.host, d)) { free(h); return; } /* boshqa sayt uchun */
            /* "com", "uz" kabi yuqori darajali domen uchun ruxsat yo'q */
            if (!strchr(d, '.') && strcmp(d, u.host)) { free(h); return; }
            snprintf(c.domain, sizeof(c.domain), "%s", d);
            c.host_only = is_ip(u.host); /* IP manzilda Domain= faqat o'zi bo'lishi mumkin */
        }
    }
    if (from_js && c.httponly) { free(h); return; }
    if (c.secure && !u.secure) { free(h); return; } /* http sahifa Secure cookie o'rnata olmaydi */
    time_t now = cookie_now();
    if (have_max_age) c.expires = max_age <= 0 ? 1 : (max_age > 400L * 86400 ? now + 400L * 86400 : now + max_age);
    else if (exp) c.expires = exp > now + 400L * 86400 ? now + 400L * 86400 : exp;
    c.name = strdup(name);
    c.value = strdup(value);
    free(h);
    if (!c.name || !c.value) { free(c.name); free(c.value); return; }
    pthread_mutex_lock(&mu);
    c.seq = ++seq;
    purge_expired();
    if (store(&c, from_js)) save_locked();
    pthread_mutex_unlock(&mu);
}

typedef struct { int i; size_t pl; long seq; } ord_t;
static int ord_cmp(const void *a, const void *b) {
    const ord_t *x = a, *y = b;
    if (x->pl != y->pl) return x->pl > y->pl ? -1 : 1;
    return x->seq < y->seq ? -1 : x->seq > y->seq;
}

int cookie_get(const char *url, char *out, int n, int for_js) {
    curl_t u;
    if (n > 0) out[0] = 0;
    if (parse_url(url, &u) < 0 || n <= 0) return 0;
    pthread_mutex_lock(&mu);
    purge_expired();
    ord_t *o = malloc(sizeof(*o) * (size_t)(njar ? njar : 1));
    int k = 0;
    for (int i = 0; o && i < njar; i++) {
        cookie_t *c = &jar[i];
        if (c->host_only ? strcmp(u.host, c->domain) : !domain_match(u.host, c->domain)) continue;
        if (!path_match(u.path, c->path)) continue;
        if (c->secure && !u.secure) continue;
        if (for_js && c->httponly) continue;
        o[k++] = (ord_t){ i, strlen(c->path), c->seq };
    }
    if (o) qsort(o, (size_t)k, sizeof(*o), ord_cmp);
    int len = 0;
    for (int j = 0; j < k; j++) {
        cookie_t *c = &jar[o[j].i];
        int need = (int)(strlen(c->name) + strlen(c->value)) + 3;
        if (len + need >= n) break;
        len += snprintf(out + len, (size_t)(n - len), "%s%s=%s", len ? "; " : "", c->name, c->value);
    }
    free(o);
    pthread_mutex_unlock(&mu);
    return len;
}

int cookie_count(void) {
    pthread_mutex_lock(&mu);
    purge_expired();
    int n = njar;
    pthread_mutex_unlock(&mu);
    return n;
}

void cookie_clear(void) {
    pthread_mutex_lock(&mu);
    while (njar) drop(njar - 1);
    if (save_path[0]) unlink(save_path);
    pthread_mutex_unlock(&mu);
}

void cookie_init(const char *path) {
    pthread_mutex_lock(&mu);
    while (njar) drop(njar - 1);
    save_path[0] = 0;
    if (path) snprintf(save_path, sizeof(save_path), "%s", path);
    FILE *f = path ? fopen(path, "r") : NULL;
    char line[COOKIE_MAX_LEN + 1024];
    time_t now = cookie_now();
    while (f && fgets(line, sizeof(line), f) && njar < COOKIE_MAX) {
        line[strcspn(line, "\n")] = 0;
        char *fld[9], *s = line;
        int nf = 0;
        while (nf < 9) {
            fld[nf++] = s;
            char *t = nf < 9 ? strchr(s, '\t') : NULL;
            if (!t) break;
            *t = 0;
            s = t + 1;
        }
        if (nf != 9) continue;
        cookie_t c;
        memset(&c, 0, sizeof(c));
        if (strlen(fld[0]) >= sizeof(c.domain) || strlen(fld[2]) >= sizeof(c.path)) continue;
        memcpy(c.domain, fld[0], strlen(fld[0]) + 1);
        c.host_only = atoi(fld[1]);
        memcpy(c.path, fld[2], strlen(fld[2]) + 1);
        c.secure = atoi(fld[3]);
        c.httponly = atoi(fld[4]);
        c.expires = (time_t)atoll(fld[5]);
        c.seq = atol(fld[6]);
        if (c.expires <= now || !fld[7][0] || c.path[0] != '/' || !valid_text(fld[7], 0) || !valid_text(fld[8], 1)) continue;
        c.name = strdup(fld[7]);
        c.value = strdup(fld[8]);
        if (c.seq > seq) seq = c.seq;
        if (!store(&c, 0)) {}
    }
    if (f) fclose(f);
    pthread_mutex_unlock(&mu);
}
