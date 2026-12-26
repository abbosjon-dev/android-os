/* Nur OS — tarmoq mijozi: DNS (RFC 1035), HTTP/1.1 va HTTPS (mbedTLS). */
#define _GNU_SOURCE
#include "net.h"
#include "compress.h"
#include "cookies.h"
#include "ui.h"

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
#include <strings.h>
#include <unistd.h>

#include <sys/socket.h>
#include <sys/un.h>

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <psa/crypto.h>

#define NUR_NET_VERSION OS_VERSION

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

/* ---------------- Wi-Fi ---------------- */

static void unhex_ssid(const char *hex, char *out, int len) {
    int n = 0;
    for (const char *p = hex; p[0] && p[1] && n < len - 1; p += 2) {
        unsigned v;
        if (sscanf(p, "%2x", &v) != 1) break;
        out[n++] = (v < 32 || v == 127) ? '?' : (char)v;
    }
    out[n] = 0;
}

int wifi_get_status(wifi_status_t *w) {
    memset(w, 0, sizeof(*w));
    const char *path = getenv("NUR_WIFI_DIR") ? getenv("NUR_WIFI_DIR") : "/run/net";
    char fn[256];
    snprintf(fn, sizeof(fn), "%s/wifi", path);
    FILE *f = fopen(fn, "r");
    if (!f) return 0;
    char line[160], en[8] = "", sig[16] = "";
    while (fgets(line, sizeof(line), f)) {
        kv(line, "enabled", en, sizeof(en));
        kv(line, "state", w->state, sizeof(w->state));
        kv(line, "ssid", w->ssid_hex, sizeof(w->ssid_hex));
        kv(line, "signal", sig, sizeof(sig));
        kv(line, "ip", w->ip, sizeof(w->ip));
        kv(line, "error", w->error, sizeof(w->error));
    }
    fclose(f);
    w->present = strcmp(w->state, "noiface") != 0 && w->state[0];
    w->enabled = atoi(en);
    w->signal = atoi(sig);
    unhex_ssid(w->ssid_hex, w->ssid, sizeof(w->ssid));
    return !strcmp(w->state, "connected");
}

int wifi_scan_list(wifi_net_t *out, int max) {
    const char *path = getenv("NUR_WIFI_DIR") ? getenv("NUR_WIFI_DIR") : "/run/net";
    char fn[256];
    snprintf(fn, sizeof(fn), "%s/wifi_scan", path);
    FILE *f = fopen(fn, "r");
    if (!f) return 0;
    char line[256];
    int n = 0;
    while (n < max && fgets(line, sizeof(line), f)) {
        wifi_net_t *w = &out[n];
        memset(w, 0, sizeof(*w));
        if (sscanf(line, "%64[0-9a-f]\t%17s\t%d\t%d\t%d\t%d\t%d", w->ssid_hex, w->bssid, &w->dbm, &w->sec, &w->freq,
                   &w->saved, &w->connected) != 7)
            continue;
        unhex_ssid(w->ssid_hex, w->ssid, sizeof(w->ssid));
        n++;
    }
    fclose(f);
    return n;
}

int wifi_level(int dbm) { return dbm >= -60 ? 3 : dbm >= -70 ? 2 : dbm >= -80 ? 1 : 0; }

void (*wifi_cmd_hook)(const char *cmd);

int wifi_send(const char *cmd) {
    static const char *ok[] = { "scan", "connect\t", "forget\t", "enable\t", "disconnect", "hidden\t" };
    int valid = 0;
    for (size_t i = 0; i < sizeof(ok) / sizeof(ok[0]); i++)
        if (!strncmp(cmd, ok[i], strlen(ok[i]))) valid = 1;
    if (!valid || strlen(cmd) > 400) return -1;
    int s = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (s < 0) return -1;
    struct sockaddr_un sa = { .sun_family = AF_UNIX };
    snprintf(sa.sun_path, sizeof(sa.sun_path), "/run/wifid.sock");
    int r = (int)sendto(s, cmd, strlen(cmd), 0, (struct sockaddr *)&sa, sizeof(sa));
    close(s);
    return r < 0 ? -1 : 0;
}

void wifi_command(const char *cmd) {
    if (wifi_cmd_hook) wifi_cmd_hook(cmd);
    else wifi_send(cmd);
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

/* /etc/hosts: "IP nom [nom...]" qatorlari. */
static int hosts_lookup(const char *host, char *ip_out, int len) {
    FILE *f = fopen(getenv("NUR_HOSTS") ? getenv("NUR_HOSTS") : "/etc/hosts", "r");
    if (!f) return -1;
    char line[256];
    int ok = -1;
    while (ok < 0 && fgets(line, sizeof(line), f)) {
        line[strcspn(line, "#\r\n")] = 0;
        char *save = NULL, *ip = strtok_r(line, " \t", &save);
        struct in_addr a;
        if (!ip || inet_pton(AF_INET, ip, &a) != 1) continue;
        for (char *n = strtok_r(NULL, " \t", &save); n; n = strtok_r(NULL, " \t", &save))
            if (!strcasecmp(n, host)) { snprintf(ip_out, (size_t)len, "%s", ip); ok = 0; break; }
    }
    fclose(f);
    return ok;
}

int dns_resolve(const char *host, char *ip_out, int len) {
    struct in_addr a;
    if (inet_pton(AF_INET, host, &a) == 1) { snprintf(ip_out, (size_t)len, "%s", host); return 0; }
    if (strcmp(host, "localhost") == 0) { snprintf(ip_out, (size_t)len, "127.0.0.1"); return 0; }
    if (hosts_lookup(host, ip_out, len) == 0) return 0;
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

static int header_value(const char *headers, const char *name, char *out, int out_len);

/* Sarlavhada "nom: ...qiymat..." bormi (katta-kichik harfsiz). */
static int header_has(const char *headers, const char *name, const char *value) {
    char v[256];
    return header_value(headers, name, v, sizeof(v)) && strcasestr(v, value) != NULL;
}

/* "Transfer-Encoding: chunked" tanasini joyida (binar xavfsiz) oddiy ma'lumotga aylantiradi. */
static size_t dechunk(unsigned char *buf, size_t len) {
    size_t in = 0, out = 0;
    while (in < len) {
        size_t n = 0;
        int digits = 0;
        while (in < len && isxdigit(buf[in]) && digits < 8) {
            unsigned char c = buf[in++];
            n = n * 16 + (size_t)(isdigit(c) ? c - '0' : (tolower(c) - 'a' + 10));
            digits++;
        }
        if (!digits) break;
        while (in < len && buf[in] != '\n') in++; /* kengaytmalar va CRLF */
        in++;
        if (n == 0 || in >= len) break;
        if (n > len - in) n = len - in;
        memmove(buf + out, buf + in, n);
        out += n;
        in += n;
        if (in + 1 < len && buf[in] == '\r' && buf[in + 1] == '\n') in += 2;
    }
    return out;
}

/* ---------------- Ulanish: oddiy TCP yoki TLS ---------------- */

typedef struct {
    int fd;
    int tls;
    long deadline;
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
} conn_t;

/* Ildiz sertifikatlar (CA) va tasodifiy sonlar generatori — bir marta yuklanadi. */
static mbedtls_x509_crt g_ca;
static mbedtls_entropy_context g_entropy;
static mbedtls_ctr_drbg_context g_drbg;
static int g_tls_ok;
static int g_ca_count;
static pthread_once_t g_tls_once = PTHREAD_ONCE_INIT;
static pthread_mutex_t g_drbg_lock = PTHREAD_MUTEX_INITIALIZER;

static void tls_global_init(void) {
    if (psa_crypto_init() != PSA_SUCCESS) return;
    mbedtls_x509_crt_init(&g_ca);
    mbedtls_entropy_init(&g_entropy);
    mbedtls_ctr_drbg_init(&g_drbg);
    if (mbedtls_ctr_drbg_seed(&g_drbg, mbedtls_entropy_func, &g_entropy,
                              (const unsigned char *)"nur-os", 6) != 0) return;
    const char *paths[] = { getenv("NUR_CACERTS"), "/system/etc/security/cacerts.pem",
                            "/etc/ssl/certs/ca-certificates.crt", NULL };
    for (int i = 0; i < 3; i++) {
        if (!paths[i]) continue;
        /* Musbat natija — ba'zi sertifikatlar o'qilmadi, qolganlari yaroqli. */
        if (mbedtls_x509_crt_parse_file(&g_ca, paths[i]) >= 0) break;
    }
    for (mbedtls_x509_crt *c = &g_ca; c && c->raw.len; c = c->next) g_ca_count++;
    g_tls_ok = g_ca_count > 0;
}

int tls_ca_count(void) {
    pthread_once(&g_tls_once, tls_global_init);
    return g_ca_count;
}

/* Thread-safe RNG (bir nechta fon so'rovlari bir vaqtda bo'lishi mumkin). */
static int drbg_random(void *p, unsigned char *out, size_t len) {
    pthread_mutex_lock(&g_drbg_lock);
    int r = mbedtls_ctr_drbg_random(p, out, len);
    pthread_mutex_unlock(&g_drbg_lock);
    return r;
}

static int wait_fd(conn_t *c, short ev) {
    long left = c->deadline - now_ms();
    if (left <= 0) return 0;
    struct pollfd pf = { .fd = c->fd, .events = ev };
    return poll(&pf, 1, (int)left) > 0;
}

static int bio_send(void *ctx, const unsigned char *buf, size_t len) {
    conn_t *c = ctx;
    ssize_t n = send(c->fd, buf, len, MSG_NOSIGNAL);
    if (n >= 0) return (int)n;
    if (errno == EAGAIN || errno == EINTR) return MBEDTLS_ERR_SSL_WANT_WRITE;
    return MBEDTLS_ERR_NET_SEND_FAILED;
}

static int bio_recv(void *ctx, unsigned char *buf, size_t len) {
    conn_t *c = ctx;
    ssize_t n = recv(c->fd, buf, len, 0);
    if (n >= 0) return (int)n;
    if (errno == EAGAIN || errno == EINTR) return MBEDTLS_ERR_SSL_WANT_READ;
    return MBEDTLS_ERR_NET_RECV_FAILED;
}

/* TLS qo'l berib ko'rishish (handshake) va sertifikatni tekshirish. */
static int conn_tls_start(conn_t *c, const char *host, char *err, int err_len) {
    pthread_once(&g_tls_once, tls_global_init);
    if (!g_tls_ok) { snprintf(err, (size_t)err_len, "TLS: ildiz sertifikatlar topilmadi"); return -1; }
    mbedtls_ssl_init(&c->ssl);
    mbedtls_ssl_config_init(&c->conf);
    c->tls = 1;
    if (mbedtls_ssl_config_defaults(&c->conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                    MBEDTLS_SSL_PRESET_DEFAULT) != 0) {
        snprintf(err, (size_t)err_len, "TLS sozlanmadi");
        return -1;
    }
    mbedtls_ssl_conf_authmode(&c->conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&c->conf, &g_ca, NULL);
    mbedtls_ssl_conf_rng(&c->conf, drbg_random, &g_drbg);
    if (mbedtls_ssl_setup(&c->ssl, &c->conf) != 0 || mbedtls_ssl_set_hostname(&c->ssl, host) != 0) {
        snprintf(err, (size_t)err_len, "TLS sozlanmadi");
        return -1;
    }
    mbedtls_ssl_set_bio(&c->ssl, c, bio_send, bio_recv, NULL);
    for (;;) {
        int r = mbedtls_ssl_handshake(&c->ssl);
        if (r == 0) break;
        if (r == MBEDTLS_ERR_SSL_WANT_READ && wait_fd(c, POLLIN)) continue;
        if (r == MBEDTLS_ERR_SSL_WANT_WRITE && wait_fd(c, POLLOUT)) continue;
        uint32_t flags = mbedtls_ssl_get_verify_result(&c->ssl);
        if (r == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED && flags) {
            if (flags & MBEDTLS_X509_BADCERT_NOT_TRUSTED) snprintf(err, (size_t)err_len, "sertifikatga ishonib bo'lmaydi");
            else if (flags & MBEDTLS_X509_BADCERT_EXPIRED) snprintf(err, (size_t)err_len, "sertifikat muddati o'tgan");
            else if (flags & MBEDTLS_X509_BADCERT_FUTURE) snprintf(err, (size_t)err_len, "sertifikat hali kuchga kirmagan (soat noto'g'rimi?)");
            else if (flags & MBEDTLS_X509_BADCERT_CN_MISMATCH) snprintf(err, (size_t)err_len, "sertifikat boshqa sayt uchun");
            else snprintf(err, (size_t)err_len, "sertifikat tasdiqlanmadi");
        } else if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) {
            snprintf(err, (size_t)err_len, "TLS: vaqt tugadi");
        } else {
            snprintf(err, (size_t)err_len, "TLS xatosi -0x%04x", (unsigned)-r);
        }
        return -1;
    }
    return 0;
}

static int conn_write(conn_t *c, const char *buf, int len) {
    int off = 0;
    while (off < len) {
        int n;
        if (c->tls) {
            n = mbedtls_ssl_write(&c->ssl, (const unsigned char *)buf + off, (size_t)(len - off));
            if (n == MBEDTLS_ERR_SSL_WANT_WRITE && wait_fd(c, POLLOUT)) continue;
            if (n == MBEDTLS_ERR_SSL_WANT_READ && wait_fd(c, POLLIN)) continue;
        } else {
            n = (int)send(c->fd, buf + off, (size_t)(len - off), MSG_NOSIGNAL);
            if (n < 0 && errno == EAGAIN && wait_fd(c, POLLOUT)) continue;
        }
        if (n <= 0) return -1;
        off += n;
    }
    return off;
}

/* 0 — ulanish yopildi, <0 — xato yoki vaqt tugadi. */
static int conn_read(conn_t *c, char *buf, int len) {
    for (;;) {
        int n;
        if (c->tls) {
            n = mbedtls_ssl_read(&c->ssl, (unsigned char *)buf, (size_t)len);
            if (n == MBEDTLS_ERR_SSL_WANT_READ && wait_fd(c, POLLIN)) continue;
            if (n == MBEDTLS_ERR_SSL_WANT_WRITE && wait_fd(c, POLLOUT)) continue;
            /* TLS 1.3: server yangi sessiya chiptasini yuborishi mumkin — e'tiborsiz qoldiramiz. */
            if (n == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET) continue;
            if (n == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) return 0;
        } else {
            n = (int)recv(c->fd, buf, (size_t)len, 0);
            if (n < 0 && errno == EAGAIN && wait_fd(c, POLLIN)) continue;
        }
        return n;
    }
}

static void conn_close(conn_t *c) {
    if (c->tls) {
        mbedtls_ssl_close_notify(&c->ssl);
        mbedtls_ssl_free(&c->ssl);
        mbedtls_ssl_config_free(&c->conf);
    }
    if (c->fd >= 0) close(c->fd);
    c->fd = -1;
}

/* ---------------- HTTP ---------------- */

/* "Location: ..." sarlavhasining qiymati. */
static int header_value(const char *headers, const char *name, char *out, int out_len) {
    size_t nl = strlen(name);
    for (const char *p = headers; p && *p; ) {
        if (strncasecmp(p, name, nl) == 0 && p[nl] == ':') {
            p += nl + 1;
            while (*p == ' ') p++;
            int i = 0;
            while (p[i] && p[i] != '\r' && p[i] != '\n' && i < out_len - 1) { out[i] = p[i]; i++; }
            out[i] = 0;
            return 1;
        }
        p = strstr(p, "\r\n");
        if (p) p += 2;
    }
    return 0;
}

/* Nisbiy manzilni (href) asosiy manzilga nisbatan to'liq manzilga aylantiradi. */
void url_resolve(const char *base, const char *ref, char *out, int len) {
    while (*ref == ' ' || *ref == '\t' || *ref == '\n' || *ref == '\r') ref++;
    /* sxemasi bor (http:, mailto: ...) — o'zgarishsiz */
    const char *colon = strchr(ref, ':');
    size_t pre = strcspn(ref, "/?#");
    if (colon && (size_t)(colon - ref) < pre) {
        int ok = colon > ref;
        for (const char *c = ref; c < colon; c++)
            if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '+' ||
                  *c == '-' || *c == '.')) ok = 0;
        if (ok) { snprintf(out, (size_t)len, "%s", ref); return; }
    }
    const char *sch = strstr(base, "://");
    int scheme_len = sch ? (int)(sch - base) : 0;
    if (ref[0] == '/' && ref[1] == '/') { snprintf(out, (size_t)len, "%.*s:%s", scheme_len, base, ref); return; }
    const char *hs = sch ? sch + 3 : base;
    const char *pe = hs + strcspn(hs, "/?#");
    int origin_len = (int)(pe - base);
    char path[2048];
    snprintf(path, sizeof(path), "%.*s", (int)strcspn(pe, "?#"), pe);
    if (!path[0]) snprintf(path, sizeof(path), "/");
    if (!ref[0] || ref[0] == '#' || ref[0] == '?') {
        /* faqat so'rov yoki langar: yo'l saqlanadi (langarda — so'rov ham) */
        const char *q = ref[0] == '#' ? pe + strcspn(pe, "#") : pe + strcspn(pe, "?#");
        snprintf(out, (size_t)len, "%.*s%s", (int)(q - base), base, ref);
        return;
    }
    char joined[4096];
    if (ref[0] == '/') snprintf(joined, sizeof(joined), "%s", ref);
    else {
        char *ls = strrchr(path, '/');
        if (ls) ls[1] = 0;
        snprintf(joined, sizeof(joined), "%s%s", path, ref);
    }
    /* so'rov qismini ajratamiz, yo'lda "." va ".." ni hal qilamiz */
    size_t qpos = strcspn(joined, "?#");
    char tail[2048];
    snprintf(tail, sizeof(tail), "%s", joined + qpos);
    int slash_end = qpos > 0 && joined[qpos - 1] == '/';
    joined[qpos] = 0;
    char res[4096] = "";
    int rl = 0;
    char *save, *seg = strtok_r(joined, "/", &save);
    while (seg) {
        if (!strcmp(seg, "..")) {
            char *x = strrchr(res, '/');
            if (x) *x = 0;
            rl = (int)strlen(res);
        } else if (strcmp(seg, ".")) {
            rl += snprintf(res + rl, sizeof(res) - (size_t)rl, "/%s", seg);
            if (rl >= (int)sizeof(res)) rl = sizeof(res) - 1;
        }
        seg = strtok_r(NULL, "/", &save);
    }
    if (slash_end || !res[0]) snprintf(res + rl, sizeof(res) - (size_t)rl, "/");
    snprintf(out, (size_t)len, "%.*s%s%s", origin_len, base, res, tail);
}

static int http_once(const char *url, const http_req_t *rq, unsigned char **out, size_t *out_len, size_t max_len,
                     int timeout_ms, char *err, int err_len, char *location, int loc_len, http_info_t *info) {
    char host[128], path[2048] = "/";
    const char *full_url = url;
    int tls, port;
    if (strncmp(url, "https://", 8) == 0) { tls = 1; port = 443; url += 8; }
    else if (strncmp(url, "http://", 7) == 0) { tls = 0; port = 80; url += 7; }
    else { snprintf(err, (size_t)err_len, "faqat http:// va https://"); return -1; }
    const char *slash = strchr(url, '/');
    int hl = slash ? (int)(slash - url) : (int)strlen(url);
    if (hl <= 0 || hl >= (int)sizeof(host)) { snprintf(err, (size_t)err_len, "noto'g'ri manzil"); return -1; }
    memcpy(host, url, (size_t)hl);
    host[hl] = 0;
    if (slash) snprintf(path, sizeof(path), "%s", slash);
    path[strcspn(path, "#")] = 0; /* langar serverga yuborilmaydi */
    char *colon = strchr(host, ':');
    if (colon) { *colon = 0; port = atoi(colon + 1); }

    char ip[16];
    if (dns_resolve(host, ip, sizeof(ip)) < 0) { snprintf(err, (size_t)err_len, "DNS: %s topilmadi", host); return -2; }
    conn_t c = { .fd = connect_timeout(ip, port, timeout_ms), .deadline = now_ms() + timeout_ms };
    if (c.fd < 0) { snprintf(err, (size_t)err_len, "ulanib bo'lmadi: %s", strerror(errno)); return -3; }
    if (tls) {
        if (conn_tls_start(&c, host, err, err_len) < 0) { conn_close(&c); return -8; }
        if (info) {
            info->secure = 1;
            snprintf(info->tls, sizeof(info->tls), "%s", mbedtls_ssl_get_version(&c.ssl));
            snprintf(info->cipher, sizeof(info->cipher), "%s", mbedtls_ssl_get_ciphersuite(&c.ssl));
        }
    }

    char req[8192], hostport[160];
    if ((tls && port != 443) || (!tls && port != 80)) snprintf(hostport, sizeof(hostport), "%s:%d", host, port);
    else snprintf(hostport, sizeof(hostport), "%s", host);
    const char *method = rq && rq->method ? rq->method : "GET";
    int rl = snprintf(req, sizeof(req),
                      "%s %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: Mozilla/5.0 (Linux; Mobile) NurOS/" NUR_NET_VERSION
                      "\r\nAccept: %s\r\nAccept-Encoding: br, gzip, deflate\r\nAccept-Language: uz,ru;q=0.8,en;q=0.6\r\nConnection: close\r\n",
                      method, path, hostport, rq && rq->accept ? rq->accept : "*/*");
    if (rq && rq->cookies && rl < (int)sizeof(req) - 128) {
        char ck[4096];
        if (cookie_get(full_url, ck, sizeof(ck), 0) > 0)
            rl += snprintf(req + rl, sizeof(req) - (size_t)rl, "Cookie: %s\r\n", ck);
    }
    if (rq && rq->origin && !strpbrk(rq->origin, "\r\n") && rl < (int)sizeof(req) - 300)
        rl += snprintf(req + rl, sizeof(req) - (size_t)rl, "Origin: %.200s\r\n", rq->origin);
    if (rq && rq->body && rl < (int)sizeof(req) - 200)
        rl += snprintf(req + rl, sizeof(req) - (size_t)rl, "Content-Type: %s\r\nContent-Length: %zu\r\n",
                       rq->content_type ? rq->content_type : "application/x-www-form-urlencoded", rq->body_len);
    if (rl < (int)sizeof(req) - 3) rl += snprintf(req + rl, sizeof(req) - (size_t)rl, "\r\n");
    if (rl >= (int)sizeof(req)) { conn_close(&c); snprintf(err, (size_t)err_len, "manzil juda uzun"); return -1; }
    int sent = conn_write(&c, req, rl) == rl;
    if (sent && rq && rq->body && rq->body_len)
        sent = conn_write(&c, rq->body, (int)rq->body_len) == (int)rq->body_len;
    if (!sent) {
        conn_close(&c);
        snprintf(err, (size_t)err_len, "so'rov yuborilmadi");
        return -4;
    }
    /* Javobni to'liq o'qiymiz (sarlavhalar + tana), hajmi max_len + 16 KB gacha. */
    size_t cap = 65536, total = 0, limit = max_len + 16384;
    unsigned char *resp = malloc(cap + 1);
    int too_big = 0;
    while (resp) {
        if (total == cap) {
            if (cap >= limit) { too_big = 1; break; }
            size_t ncap = cap * 2 > limit ? limit : cap * 2;
            unsigned char *nr = realloc(resp, ncap + 1);
            if (!nr) { too_big = 1; break; }
            resp = nr;
            cap = ncap;
        }
        int n = conn_read(&c, (char *)resp + total, (int)(cap - total > 1 << 20 ? 1 << 20 : cap - total));
        if (n <= 0) break;
        total += (size_t)n;
    }
    conn_close(&c);
    if (!resp || total == 0) { free(resp); snprintf(err, (size_t)err_len, "javob kelmadi"); return -5; }
    if (too_big) { free(resp); snprintf(err, (size_t)err_len, "javob juda katta"); return -10; }
    resp[total] = 0;
    int status = 0;
    sscanf((char *)resp, "HTTP/%*d.%*d %d", &status);
    unsigned char *b = memmem(resp, total, "\r\n\r\n", 4);
    if (status == 0 || !b) { free(resp); snprintf(err, (size_t)err_len, "noto'g'ri javob"); return -6; }
    *b = 0;
    if (location) header_value((char *)resp, "location", location, loc_len);
    if (info) {
        header_value((char *)resp, "content-type", info->content_type, sizeof(info->content_type));
        header_value((char *)resp, "access-control-allow-origin", info->acao, sizeof(info->acao));
        info->acac = header_has((char *)resp, "access-control-allow-credentials", "true");
        char cd[320];
        info->filename[0] = 0;
        if (header_value((char *)resp, "content-disposition", cd, sizeof(cd))) {
            char *f = strcasestr(cd, "filename=");
            if (f) {
                f += 9;
                int q = *f == '"';
                if (q) f++;
                int n = 0;
                while (f[n] && n < (int)sizeof(info->filename) - 1 && (q ? f[n] != '"' : (f[n] != ';' && f[n] != ' '))) n++;
                memcpy(info->filename, f, (size_t)n);
                info->filename[n] = 0;
            }
        }
    }
    if (rq && rq->cookies) { /* Set-Cookie (bir nechta bo'lishi mumkin) */
        for (char *p = strstr((char *)resp, "\r\n"); p; p = strstr(p, "\r\n")) {
            p += 2;
            if (strncasecmp(p, "set-cookie:", 11)) continue;
            char *e = strstr(p, "\r\n");
            char save = 0;
            if (e) { save = *e; *e = 0; }
            cookie_set(full_url, p + 11, 0);
            if (e) *e = save;
        }
    }
    size_t hdr = (size_t)(b + 4 - resp), blen = total - hdr;
    int chunked = header_has((char *)resp, "transfer-encoding", "chunked");
    char *resp_hdr = strndup((char *)resp, hdr); /* sarlavhalar tanadan keyin ham kerak */
    if (!resp_hdr) { free(resp); snprintf(err, (size_t)err_len, "xotira yetmadi"); return -5; }
    memmove(resp, resp + hdr, blen);
    if (chunked) blen = dechunk(resp, blen);
    /* Content-Encoding: siqilgan tana ochiladi (natija ham max_len bilan cheklanadi) */
    char ce[64] = "";
    header_value((char *)resp_hdr, "content-encoding", ce, sizeof(ce));
    if (ce[0] && strcasecmp(ce, "identity") && blen > 0 && status != 204 && status != 304 && !(rq && rq->method && !strcmp(rq->method, "HEAD"))) {
        size_t dl = 0;
        unsigned char *dec = NULL;
        if (!strcasecmp(ce, "gzip") || !strcasecmp(ce, "x-gzip")) dec = z_gunzip(resp, blen, max_len, &dl);
        else if (!strcasecmp(ce, "br")) dec = z_brotli(resp, blen, max_len, &dl);
        else if (!strcasecmp(ce, "deflate")) dec = z_inflate(resp, blen, max_len, &dl);
        if (!dec) { free(resp_hdr); free(resp); snprintf(err, (size_t)err_len, "siqilgan javobni ochib bo'lmadi (%s)", ce); return -11; }
        free(resp);
        resp = dec;
        blen = dl;
    }
    free(resp_hdr);
    if (blen > max_len) { free(resp); snprintf(err, (size_t)err_len, "javob juda katta"); return -10; }
    resp[blen] = 0;
    *out = resp;
    *out_len = blen;
    err[0] = 0;
    return status;
}

int http_fetch(const char *url, unsigned char **out, size_t *out_len, size_t max_len, int timeout_ms,
               char *err, int err_len, http_info_t *info) {
    return http_request(url, NULL, out, out_len, max_len, timeout_ms, err, err_len, info);
}

int http_request(const char *url, const http_req_t *rq0, unsigned char **out, size_t *out_len, size_t max_len,
                 int timeout_ms, char *err, int err_len, http_info_t *info) {
    char cur[2048], loc[2048];
    http_req_t rqv = rq0 ? *rq0 : (http_req_t){ 0 };
    const http_req_t *rq = rq0 ? &rqv : NULL;
    snprintf(cur, sizeof(cur), "%s", url);
    *out = NULL;
    *out_len = 0;
    if (info) memset(info, 0, sizeof(*info));
    for (int hop = 0; hop < 4; hop++) {
        loc[0] = 0;
        if (info) info->secure = 0;
        free(*out);
        *out = NULL;
        int st = http_once(cur, rq, out, out_len, max_len, timeout_ms, err, err_len, loc, sizeof(loc), info);
        if (info && !info->final_url[0]) snprintf(info->final_url, sizeof(info->final_url), "%s", cur);
        if (st < 0 || st < 300 || st >= 400 || st == 304 || !loc[0]) return st;
        if (rq && st != 307 && st != 308) { rqv.method = NULL; rqv.body = NULL; rqv.body_len = 0; } /* 303: GET */
        /* Yo'naltirish (redirect): nisbiy yo'l bo'lsa, xostni saqlaymiz. */
        char next[2048];
        url_resolve(cur, loc, next, sizeof(next));
        snprintf(cur, sizeof(cur), "%s", next);
        if (info) snprintf(info->final_url, sizeof(info->final_url), "%s", cur);
    }
    free(*out);
    *out = NULL;
    snprintf(err, (size_t)err_len, "juda ko'p yo'naltirish");
    return -9;
}

int http_get_ex(const char *url, char *body, int body_len, int timeout_ms, char *err, int err_len,
                http_info_t *info) {
    unsigned char *data;
    size_t len;
    body[0] = 0;
    int st = http_fetch(url, &data, &len, 4u << 20, timeout_ms, err, err_len, info);
    if (data) {
        snprintf(body, (size_t)body_len, "%s", (char *)data);
        free(data);
    }
    return st;
}

int http_get(const char *url, char *body, int body_len, int timeout_ms, char *err, int err_len) {
    return http_get_ex(url, body, body_len, timeout_ms, err, err_len, NULL);
}

int http_download(const char *url, const char *path, size_t max_len, int timeout_ms, char *err, int err_len,
                  http_info_t *info, size_t *size_out) {
    unsigned char *data;
    size_t len;
    int st = http_fetch(url, &data, &len, max_len, timeout_ms, err, err_len, info);
    if (st != 200) {
        if (st > 0) snprintf(err, (size_t)err_len, "server javobi: HTTP %d", st);
        free(data);
        return st < 0 ? st : -st;
    }
    char tmp[600];
    snprintf(tmp, sizeof(tmp), "%s.part", path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    size_t off = 0;
    while (fd >= 0 && off < len) {
        ssize_t n = write(fd, data + off, len - off);
        if (n <= 0) break;
        off += (size_t)n;
    }
    free(data);
    if (fd < 0 || off != len || fsync(fd) < 0 || close(fd) < 0 || rename(tmp, path) < 0) {
        if (fd >= 0) close(fd);
        unlink(tmp);
        snprintf(err, (size_t)err_len, "faylni yozib bo'lmadi");
        return -11;
    }
    if (size_out) *size_out = len;
    return 200;
}

/* ---------------- Fon so'rovi ---------------- */

static void *fetch_thread(void *arg) {
    fetch_t *f = arg;
    static __thread char body[sizeof(f->body)];
    char url[256], path[256], err[96];
    pthread_mutex_lock(&f->lock);
    snprintf(url, sizeof(url), "%s", f->url);
    snprintf(path, sizeof(path), "%s", f->path);
    pthread_mutex_unlock(&f->lock);
    long t0 = now_ms();
    http_info_t info;
    size_t size = 0;
    int st;
    body[0] = 0;
    if (path[0]) st = http_download(url, path, 64u << 20, 60000, err, sizeof(err), &info, &size);
    else st = http_get_ex(url, body, sizeof(body), 10000, err, sizeof(err), &info);
    pthread_mutex_lock(&f->lock);
    f->info = info;
    f->status = st;
    f->size = size;
    f->elapsed_ms = now_ms() - t0;
    memcpy(f->body, body, sizeof(f->body));
    snprintf(f->err, sizeof(f->err), "%s", err);
    f->busy = 0;
    f->done = 1;
    pthread_mutex_unlock(&f->lock);
    return NULL;
}

static void fetch_begin(fetch_t *f, const char *url, const char *path) {
    /* fetch_t statik (nol bilan) e'lon qilinadi; glibc'da nol mutex = PTHREAD_MUTEX_INITIALIZER. */
    pthread_mutex_lock(&f->lock);
    if (f->busy) { pthread_mutex_unlock(&f->lock); return; }
    f->busy = 1;
    f->done = 0;
    snprintf(f->url, sizeof(f->url), "%s", url);
    snprintf(f->path, sizeof(f->path), "%s", path ? path : "");
    pthread_mutex_unlock(&f->lock);
    pthread_t t;
    if (pthread_create(&t, NULL, fetch_thread, f) == 0) pthread_detach(t);
    else { f->busy = 0; f->done = 1; f->status = -7; snprintf(f->err, sizeof(f->err), "oqim yaratilmadi"); }
}

void fetch_start(fetch_t *f, const char *url) { fetch_begin(f, url, NULL); }
void fetch_download(fetch_t *f, const char *url, const char *path) { fetch_begin(f, url, path); }

int fetch_poll(fetch_t *f) {
    pthread_mutex_lock(&f->lock);
    int d = f->done;
    f->done = 0;
    pthread_mutex_unlock(&f->lock);
    return d;
}

/* ---------------- WebSocket (RFC 6455) ---------------- */
#include <mbedtls/base64.h>
#include <mbedtls/sha1.h>

struct ws_conn {
    conn_t c;
    unsigned char rbuf[16384];
    int rpos, rlen;
    unsigned char *frag;      /* bo'laklangan xabar yig'ilmoqda */
    size_t flen;
    int fop;
};

/* Buferdan aniq n bayt. 0 — muvaffaqiyat. */
static int ws_read_full(ws_conn_t *w, unsigned char *out, size_t n) {
    while (n > 0) {
        if (w->rpos < w->rlen) {
            size_t k = (size_t)(w->rlen - w->rpos);
            if (k > n) k = n;
            memcpy(out, w->rbuf + w->rpos, k);
            w->rpos += (int)k;
            out += k;
            n -= k;
            continue;
        }
        int r = conn_read(&w->c, (char *)w->rbuf, sizeof(w->rbuf));
        if (r <= 0) return -1;
        w->rpos = 0;
        w->rlen = r;
    }
    return 0;
}

ws_conn_t *ws_open(const char *url, const char *origin, const char *protocols, int timeout_ms,
                   char *proto_out, int proto_len, char *err, int err_len) {
    char host[128], path[2048] = "/";
    int tls, port;
    if (proto_out && proto_len > 0) proto_out[0] = 0;
    if (!strncasecmp(url, "wss://", 6)) { tls = 1; port = 443; url += 6; }
    else if (!strncasecmp(url, "ws://", 5)) { tls = 0; port = 80; url += 5; }
    else { snprintf(err, (size_t)err_len, "faqat ws:// va wss://"); return NULL; }
    int hl = (int)strcspn(url, "/?#");
    if (hl <= 0 || hl >= (int)sizeof(host)) { snprintf(err, (size_t)err_len, "noto'g'ri manzil"); return NULL; }
    memcpy(host, url, (size_t)hl);
    host[hl] = 0;
    if (url[hl] == '/' || url[hl] == '?') snprintf(path, sizeof(path), "%s%s", url[hl] == '?' ? "/" : "", url + hl);
    path[strcspn(path, "#")] = 0;
    char *colon = strchr(host, ':');
    if (colon) { *colon = 0; port = atoi(colon + 1); }
    if (port <= 0 || port > 65535) { snprintf(err, (size_t)err_len, "noto'g'ri port"); return NULL; }
    /* cookie'lar http(s) manzili bo'yicha */
    char hurl[2300];
    snprintf(hurl, sizeof(hurl), "%s://%s%s%s%s", tls ? "https" : "http", host, colon ? ":" : "", colon ? colon + 1 : "", path);

    char ip[16];
    if (dns_resolve(host, ip, sizeof(ip)) < 0) { snprintf(err, (size_t)err_len, "DNS: %s topilmadi", host); return NULL; }
    ws_conn_t *w = calloc(1, sizeof(*w));
    if (!w) { snprintf(err, (size_t)err_len, "xotira yetmadi"); return NULL; }
    w->c.fd = connect_timeout(ip, port, timeout_ms);
    w->c.deadline = now_ms() + timeout_ms;
    if (w->c.fd < 0) { snprintf(err, (size_t)err_len, "ulanib bo'lmadi: %s", strerror(errno)); free(w); return NULL; }
    if (tls && conn_tls_start(&w->c, host, err, err_len) < 0) { conn_close(&w->c); free(w); return NULL; }

    unsigned char nonce[16], key[32];
    size_t kl = 0;
    pthread_once(&g_tls_once, tls_global_init); /* tasodifiy sonlar generatori */
    if (drbg_random(&g_drbg, nonce, sizeof(nonce)) != 0) {
        snprintf(err, (size_t)err_len, "tasodifiy son olinmadi");
        ws_close(w);
        return NULL;
    }
    mbedtls_base64_encode(key, sizeof(key), &kl, nonce, sizeof(nonce));
    key[kl] = 0;
    char req[8192], hostport[160];
    if ((tls && port != 443) || (!tls && port != 80)) snprintf(hostport, sizeof(hostport), "%s:%d", host, port);
    else snprintf(hostport, sizeof(hostport), "%s", host);
    int rl = snprintf(req, sizeof(req),
                      "GET %s HTTP/1.1\r\nHost: %s\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                      "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n"
                      "User-Agent: Mozilla/5.0 (Linux; Mobile) NurOS/" NUR_NET_VERSION "\r\n",
                      path, hostport, (char *)key);
    if (origin && !strpbrk(origin, "\r\n") && rl < (int)sizeof(req) - 300)
        rl += snprintf(req + rl, sizeof(req) - (size_t)rl, "Origin: %.200s\r\n", origin);
    if (protocols && protocols[0] && !strpbrk(protocols, "\r\n") && rl < (int)sizeof(req) - 600)
        rl += snprintf(req + rl, sizeof(req) - (size_t)rl, "Sec-WebSocket-Protocol: %.500s\r\n", protocols);
    char ck[4096];
    if (rl < (int)sizeof(req) - 4200 && cookie_get(hurl, ck, sizeof(ck), 0) > 0)
        rl += snprintf(req + rl, sizeof(req) - (size_t)rl, "Cookie: %s\r\n", ck);
    rl += snprintf(req + rl, sizeof(req) - (size_t)rl, "\r\n");
    if (rl >= (int)sizeof(req) || conn_write(&w->c, req, rl) != rl) {
        snprintf(err, (size_t)err_len, "so'rov yuborilmadi");
        ws_close(w);
        return NULL;
    }
    /* javob sarlavhalari: \r\n\r\n gacha; ortig'i rbuf'da qoladi (birinchi kadrlar) */
    char hdr[8192];
    int hn = 0, end = -1;
    for (;;) {
        if (w->rpos >= w->rlen) {
            int r = conn_read(&w->c, (char *)w->rbuf, sizeof(w->rbuf));
            if (r <= 0) { snprintf(err, (size_t)err_len, "server javob bermadi"); ws_close(w); return NULL; }
            w->rpos = 0;
            w->rlen = r;
        }
        while (w->rpos < w->rlen && hn < (int)sizeof(hdr) - 1) {
            hdr[hn++] = (char)w->rbuf[w->rpos++];
            if (hn >= 4 && !memcmp(hdr + hn - 4, "\r\n\r\n", 4)) { end = hn; break; }
        }
        if (end >= 0) break;
        if (hn >= (int)sizeof(hdr) - 1) { snprintf(err, (size_t)err_len, "javob sarlavhasi juda katta"); ws_close(w); return NULL; }
    }
    hdr[hn] = 0;
    int status = 0;
    if (sscanf(hdr, "HTTP/1.%*d %d", &status) != 1 || status != 101) {
        snprintf(err, (size_t)err_len, "server WebSocket'ni qabul qilmadi (HTTP %d)", status);
        ws_close(w);
        return NULL;
    }
    /* Set-Cookie */
    for (char *p = hdr; (p = strcasestr(p, "\nSet-Cookie:")); p++) {
        char line[4096];
        int l = (int)strcspn(p + 12, "\r\n");
        if (l >= (int)sizeof(line)) continue;
        memcpy(line, p + 12, (size_t)l);
        line[l] = 0;
        cookie_set(hurl, line, 0);
    }
    char acc[128] = "", expect[64];
    unsigned char sh[20];
    char kg[128];
    snprintf(kg, sizeof(kg), "%s258EAFA5-E914-47DA-95CA-C5AB0DC85B11", (char *)key);
    mbedtls_sha1((const unsigned char *)kg, strlen(kg), sh);
    size_t el = 0;
    mbedtls_base64_encode((unsigned char *)expect, sizeof(expect), &el, sh, sizeof(sh));
    expect[el] = 0;
    if (!header_value(hdr, "Sec-WebSocket-Accept", acc, sizeof(acc)) || strcmp(acc, expect) ||
        !header_has(hdr, "Upgrade", "websocket")) {
        snprintf(err, (size_t)err_len, "noto'g'ri WebSocket javobi");
        ws_close(w);
        return NULL;
    }
    char pr[256] = "";
    if (header_value(hdr, "Sec-WebSocket-Protocol", pr, sizeof(pr))) {
        /* server faqat so'ralganlardan birini tanlashi mumkin */
        int ok = 0;
        if (protocols && pr[0]) {
            const char *p = protocols;
            size_t pl = strlen(pr);
            while (*p) {
                while (*p == ' ' || *p == ',') p++;
                size_t l = strcspn(p, ", ");
                if (l == pl && !strncmp(p, pr, l)) ok = 1;
                p += l;
            }
        }
        if (!ok) { snprintf(err, (size_t)err_len, "server so'ralmagan protokolni tanladi"); ws_close(w); return NULL; }
        if (proto_out) snprintf(proto_out, (size_t)proto_len, "%s", pr);
    }
    return w;
}

int ws_fd(const ws_conn_t *w) { return w->c.fd; }

int ws_pending(ws_conn_t *w) {
    if (w->rpos < w->rlen) return 1;
    return w->c.tls && mbedtls_ssl_get_bytes_avail(&w->c.ssl) > 0;
}

int ws_send(ws_conn_t *w, int opcode, const void *data, size_t len, int timeout_ms) {
    unsigned char h[14], mask[4];
    int hl = 0;
    h[hl++] = (unsigned char)(0x80 | (opcode & 15));
    if (len < 126) h[hl++] = (unsigned char)(0x80 | len);
    else if (len < 65536) { h[hl++] = 0x80 | 126; h[hl++] = (unsigned char)(len >> 8); h[hl++] = (unsigned char)len; }
    else {
        h[hl++] = 0x80 | 127;
        for (int i = 7; i >= 0; i--) h[hl++] = (unsigned char)((uint64_t)len >> (8 * i));
    }
    drbg_random(&g_drbg, mask, 4);
    memcpy(h + hl, mask, 4);
    hl += 4;
    w->c.deadline = now_ms() + timeout_ms;
    if (conn_write(&w->c, (const char *)h, hl) != hl) return -1;
    unsigned char buf[4096];
    const unsigned char *d = data;
    for (size_t off = 0; off < len;) {
        size_t k = len - off > sizeof(buf) ? sizeof(buf) : len - off;
        for (size_t i = 0; i < k; i++) buf[i] = d[off + i] ^ mask[(off + i) & 3];
        if (conn_write(&w->c, (const char *)buf, (int)k) != (int)k) return -1;
        off += k;
    }
    return 0;
}

int ws_recv(ws_conn_t *w, int timeout_ms, unsigned char **out, size_t *out_len, size_t max_len) {
    *out = NULL;
    *out_len = 0;
    for (;;) {
        /* kadr boshlanmagan bo'lsa — kutish vaqti tugashi xato emas (0) */
        if (w->rpos >= w->rlen) {
            w->c.deadline = now_ms() + timeout_ms;
            errno = 0;
            int r = conn_read(&w->c, (char *)w->rbuf, sizeof(w->rbuf));
            if (r < 0 && (w->c.tls ? (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) : errno == EAGAIN))
                return 0;
            if (r <= 0) return -1;
            w->rpos = 0;
            w->rlen = r;
        }
        w->c.deadline = now_ms() + 15000; /* boshlangan kadr shu vaqt ichida kelishi kerak */
        unsigned char h[2];
        if (ws_read_full(w, h, 2)) return -1;
        int fin = h[0] & 0x80, op = h[0] & 15;
        if (h[0] & 0x70) return -2;           /* kengaytmalar kelishilmagan */
        if (h[1] & 0x80) return -2;           /* server kadrlari niqoblanmaydi */
        uint64_t len = h[1] & 127;
        if (len == 126) {
            unsigned char e[2];
            if (ws_read_full(w, e, 2)) return -1;
            len = (uint64_t)e[0] << 8 | e[1];
        } else if (len == 127) {
            unsigned char e[8];
            if (ws_read_full(w, e, 8)) return -1;
            len = 0;
            for (int i = 0; i < 8; i++) len = len << 8 | e[i];
        }
        int control = op & 8;
        if (control && (len > 125 || !fin)) return -2;
        if (op != 0 && op != 1 && op != 2 && op != 8 && op != 9 && op != 10) return -2;
        size_t have = control ? 0 : w->flen;
        if (len > max_len || have + len > max_len) return -3;
        unsigned char *p = malloc((size_t)(have + len) + 1);
        if (!p) return -3;
        if (have) memcpy(p, w->frag, have);
        if (ws_read_full(w, p + have, (size_t)len)) { free(p); return -1; }
        p[have + len] = 0;
        if (control) {
            if (op == 9) { /* ping -> pong */
                int r = ws_send(w, 10, p, (size_t)len, 15000);
                free(p);
                if (r) return -1;
                continue;
            }
            if (op == 10) { free(p); continue; }
            *out = p;          /* close: 2 bayt kod + sabab */
            *out_len = (size_t)len;
            return 8;
        }
        if (op == 0 && !w->fop) { free(p); return -2; }   /* davomi, lekin boshi yo'q */
        if (op != 0 && w->fop) { free(p); return -2; }    /* oldingi bo'laklanish tugamagan */
        free(w->frag);
        w->frag = NULL;
        w->flen = 0;
        if (!fin) {
            w->frag = p;
            w->flen = (size_t)(have + len);
            if (op) w->fop = op;
            continue;
        }
        int mop = op ? op : w->fop;
        w->fop = 0;
        *out = p;
        *out_len = (size_t)(have + len);
        return mop;
    }
}

void ws_close(ws_conn_t *w) {
    if (!w) return;
    conn_close(&w->c);
    free(w->frag);
    free(w);
}
