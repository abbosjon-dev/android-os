/* Nur OS — tarmoq mijozi: DNS (RFC 1035) va HTTP/1.0. */
#include "net.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define STATE_FILE "/run/net/state"

static void kv(const char *line, const char *key, char *out, int len) {
    size_t k = strlen(key);
    if (strncmp(line, key, k) == 0 && line[k] == '=') {
        snprintf(out, (size_t)len, "%s", line + k + 1);
        out[strcspn(out, "\n")] = 0;
    }
}

int net_get_state(net_state_t *st) {
    memset(st, 0, sizeof(*st));
    FILE *f = fopen(getenv("NUR_NET_STATE") ? getenv("NUR_NET_STATE") : STATE_FILE, "r");
    if (!f) return 0;
    char line[128], lease[24] = "", up[8] = "";
    while (fgets(line, sizeof(line), f)) {
        kv(line, "iface", st->iface, sizeof(st->iface));
        kv(line, "ip", st->ip, sizeof(st->ip));
        kv(line, "mask", st->mask, sizeof(st->mask));
        kv(line, "gw", st->gw, sizeof(st->gw));
        kv(line, "dns", st->dns, sizeof(st->dns));
        kv(line, "mac", st->mac, sizeof(st->mac));
        kv(line, "lease", lease, sizeof(lease));
        kv(line, "up", up, sizeof(up));
    }
    fclose(f);
    st->lease = atol(lease);
    st->up = atoi(up) == 1 && st->ip[0];
    return st->up;
}

static long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

/* ---------------- DNS ---------------- */

static int dns_server(char *out, int len) {
    net_state_t st;
    if (net_get_state(&st) && st.dns[0]) { snprintf(out, (size_t)len, "%s", st.dns); return 0; }
    FILE *f = fopen("/etc/resolv.conf", "r");
    if (!f) return -1;
    char line[128];
    int ok = -1;
    while (ok < 0 && fgets(line, sizeof(line), f))
        if (sscanf(line, "nameserver %15s", out) == 1) ok = 0;
    fclose(f);
    return ok;
}

/* Javobdagi nomni o'tkazib yuboradi (siqilgan ko'rsatkichlarni ham). */
static int skip_name(const unsigned char *p, int off, int len) {
    while (off < len) {
        unsigned char l = p[off];
        if (l == 0) return off + 1;
        if ((l & 0xC0) == 0xC0) return off + 2;
        off += l + 1;
    }
    return -1;
}

int dns_resolve(const char *host, char *ip_out, int len) {
    struct in_addr a;
    if (inet_pton(AF_INET, host, &a) == 1) { snprintf(ip_out, (size_t)len, "%s", host); return 0; }
    char server[16];
    if (dns_server(server, sizeof(server)) < 0) return -1;

    unsigned char q[512];
    uint16_t id = (uint16_t)(now_ms() ^ getpid());
    int n = 0;
    q[n++] = (unsigned char)(id >> 8); q[n++] = (unsigned char)id;
    q[n++] = 0x01; q[n++] = 0x00;            /* rekursiya so'raladi */
    q[n++] = 0; q[n++] = 1;                  /* 1 ta savol */
    memset(q + n, 0, 6); n += 6;
    const char *p = host;
    while (*p && n < 400) {                  /* "www.example.com" -> 3www7example3com0 */
        const char *dot = strchr(p, '.');
        int l = dot ? (int)(dot - p) : (int)strlen(p);
        if (l <= 0 || l > 63) return -1;
        q[n++] = (unsigned char)l;
        memcpy(q + n, p, (size_t)l); n += l;
        p += l + (dot ? 1 : 0);
    }
    q[n++] = 0;
    q[n++] = 0; q[n++] = 1;                  /* turi: A */
    q[n++] = 0; q[n++] = 1;                  /* klassi: IN */

    int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (s < 0) return -1;
    struct sockaddr_in sa = { .sin_family = AF_INET, .sin_port = htons(53) };
    inet_pton(AF_INET, server, &sa.sin_addr);
    int result = -1;
    for (int attempt = 0; attempt < 3 && result < 0; attempt++) {
        sendto(s, q, (size_t)n, 0, (struct sockaddr *)&sa, sizeof(sa));
        struct pollfd pf = { .fd = s, .events = POLLIN };
        if (poll(&pf, 1, 2000) <= 0) continue;
        unsigned char r[1500];
        ssize_t rl = recv(s, r, sizeof(r), 0);
        if (rl < 12 || r[0] != q[0] || r[1] != q[1]) continue;
        if ((r[3] & 0x0F) != 0) break;       /* nom topilmadi va h.k. */
        int qd = (r[4] << 8) | r[5], an = (r[6] << 8) | r[7];
        int off = 12;
        for (int i = 0; i < qd && off > 0; i++) { off = skip_name(r, off, (int)rl); off += 4; }
        for (int i = 0; i < an && off > 0 && off + 10 <= rl; i++) {
            off = skip_name(r, off, (int)rl);
            if (off < 0 || off + 10 > rl) break;
            int type = (r[off] << 8) | r[off + 1], rdlen = (r[off + 8] << 8) | r[off + 9];
            off += 10;
            if (type == 1 && rdlen == 4 && off + 4 <= rl) {
                snprintf(ip_out, (size_t)len, "%d.%d.%d.%d", r[off], r[off + 1], r[off + 2], r[off + 3]);
                result = 0;
                break;
            }
            off += rdlen;
        }
        if (result < 0) break;
    }
    close(s);
    return result;
}

/* ---------------- HTTP ---------------- */

static int connect_timeout(const char *ip, int port, int timeout_ms) {
    int s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (s < 0) return -1;
    struct sockaddr_in sa = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port) };
    inet_pton(AF_INET, ip, &sa.sin_addr);
    if (connect(s, (struct sockaddr *)&sa, sizeof(sa)) < 0 && errno != EINPROGRESS) { close(s); return -1; }
    struct pollfd pf = { .fd = s, .events = POLLOUT };
    int err = 0;
    socklen_t el = sizeof(err);
    if (poll(&pf, 1, timeout_ms) <= 0 || getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &el) < 0 || err) {
        close(s);
        errno = err ? err : ETIMEDOUT;
        return -1;
    }
    return s;
}

/* Sarlavhada "nom: ...qiymat..." bormi (katta-kichik harfsiz). */
static int header_has(const char *headers, const char *name, const char *value) {
    char low[4096];
    int i;
    for (i = 0; headers[i] && i < (int)sizeof(low) - 1; i++) low[i] = (char)tolower((unsigned char)headers[i]);
    low[i] = 0;
    char *h = strstr(low, name);
    if (!h) return 0;
    char *eol = strstr(h, "\r\n");
    char *v = strstr(h, value);
    return v && (!eol || v < eol);
}

/* "Transfer-Encoding: chunked" tanasini oddiy matnga aylantiradi. */
static void dechunk(const char *in, char *out, int out_len) {
    int o = 0;
    for (;;) {
        char *end;
        long n = strtol(in, &end, 16);
        if (end == in || n <= 0) break;
        const char *data = strstr(end, "\r\n");
        if (!data) break;
        data += 2;
        if ((long)strlen(data) < n) n = (long)strlen(data);
        if (o + n >= out_len) n = out_len - 1 - o;
        memcpy(out + o, data, (size_t)n);
        o += (int)n;
        in = data + n;
        if (strncmp(in, "\r\n", 2) == 0) in += 2;
        if (o >= out_len - 1) break;
    }
    out[o] = 0;
}

int http_get(const char *url, char *body, int body_len, int timeout_ms, char *err, int err_len) {
    char host[128], path[256] = "/";
    int port = 80;
    body[0] = 0;
    if (strncmp(url, "http://", 7) != 0) { snprintf(err, (size_t)err_len, "faqat http:// qo'llab-quvvatlanadi"); return -1; }
    const char *h = url + 7, *slash = strchr(h, '/');
    int hl = slash ? (int)(slash - h) : (int)strlen(h);
    if (hl <= 0 || hl >= (int)sizeof(host)) { snprintf(err, (size_t)err_len, "noto'g'ri manzil"); return -1; }
    memcpy(host, h, (size_t)hl);
    host[hl] = 0;
    if (slash) snprintf(path, sizeof(path), "%s", slash);
    char *colon = strchr(host, ':');
    if (colon) { *colon = 0; port = atoi(colon + 1); }

    char ip[16];
    if (dns_resolve(host, ip, sizeof(ip)) < 0) { snprintf(err, (size_t)err_len, "DNS: %s topilmadi", host); return -2; }
    int s = connect_timeout(ip, port, timeout_ms);
    if (s < 0) { snprintf(err, (size_t)err_len, "ulanib bo'lmadi: %s", strerror(errno)); return -3; }

    char req[512];
    int rl = snprintf(req, sizeof(req),
                      "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: NurOS/0.3\r\nAccept: */*\r\nConnection: close\r\n\r\n",
                      path, host);
    if (send(s, req, (size_t)rl, MSG_NOSIGNAL) != rl) {
        close(s);
        snprintf(err, (size_t)err_len, "so'rov yuborilmadi");
        return -4;
    }
    char *resp = malloc(65536);
    int total = 0;
    long deadline = now_ms() + timeout_ms;
    while (resp && total < 65535) {
        long left = deadline - now_ms();
        if (left <= 0) break;
        struct pollfd pf = { .fd = s, .events = POLLIN };
        if (poll(&pf, 1, (int)left) <= 0) break;
        ssize_t n = recv(s, resp + total, (size_t)(65535 - total), 0);
        if (n <= 0) break;
        total += (int)n;
    }
    close(s);
    if (!resp || total == 0) { free(resp); snprintf(err, (size_t)err_len, "javob kelmadi"); return -5; }
    resp[total] = 0;
    int status = 0;
    sscanf(resp, "HTTP/%*d.%*d %d", &status);
    char *b = strstr(resp, "\r\n\r\n");
    if (b) {
        *b = 0;
        if (header_has(resp, "transfer-encoding", "chunked")) dechunk(b + 4, body, body_len);
        else snprintf(body, (size_t)body_len, "%s", b + 4);
    }
    free(resp);
    if (status == 0) { snprintf(err, (size_t)err_len, "noto'g'ri javob"); return -6; }
    err[0] = 0;
    return status;
}

/* ---------------- Fon so'rovi ---------------- */

static void *fetch_thread(void *arg) {
    fetch_t *f = arg;
    char url[256], body[4096], err[96];
    pthread_mutex_lock(&f->lock);
    snprintf(url, sizeof(url), "%s", f->url);
    pthread_mutex_unlock(&f->lock);
    long t0 = now_ms();
    int st = http_get(url, body, sizeof(body), 8000, err, sizeof(err));
    pthread_mutex_lock(&f->lock);
    f->status = st;
    f->elapsed_ms = now_ms() - t0;
    snprintf(f->body, sizeof(f->body), "%s", body);
    snprintf(f->err, sizeof(f->err), "%s", err);
    f->busy = 0;
    f->done = 1;
    pthread_mutex_unlock(&f->lock);
    return NULL;
}

void fetch_start(fetch_t *f, const char *url) {
    /* fetch_t statik (nol bilan) e'lon qilinadi; glibc'da nol mutex = PTHREAD_MUTEX_INITIALIZER. */
    pthread_mutex_lock(&f->lock);
    if (f->busy) { pthread_mutex_unlock(&f->lock); return; }
    f->busy = 1;
    f->done = 0;
    snprintf(f->url, sizeof(f->url), "%s", url);
    pthread_mutex_unlock(&f->lock);
    pthread_t t;
    if (pthread_create(&t, NULL, fetch_thread, f) == 0) pthread_detach(t);
    else { f->busy = 0; f->done = 1; f->status = -7; snprintf(f->err, sizeof(f->err), "oqim yaratilmadi"); }
}

int fetch_poll(fetch_t *f) {
    pthread_mutex_lock(&f->lock);
    int d = f->done;
    f->done = 0;
    pthread_mutex_unlock(&f->lock);
    return d;
}
