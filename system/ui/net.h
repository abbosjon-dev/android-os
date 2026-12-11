/* Nur OS — tarmoq: holat, DNS, HTTP va HTTPS mijozi. */
#ifndef NUR_NET_H
#define NUR_NET_H

#include <pthread.h>

typedef struct {
    int up;               /* IP manzil olingan */
    char iface[16];
    char ip[16], mask[16], gw[16], dns[16], mac[20];
    long lease;           /* soniya */
} net_state_t;

/* /run/net/state faylidan (netd yozadi) holatni o'qiydi. Ulangan bo'lsa 1. */
int net_get_state(net_state_t *st);

/* Domen nomini IPv4 manzilga aylantiradi (o'zimizning DNS so'rovi). 0 — muvaffaqiyat. */
int dns_resolve(const char *host, char *ip_out, int len);

/* Ulanish haqida ma'lumot (HTTPS bo'lsa TLS versiyasi va shifr). */
typedef struct {
    int secure;
    char tls[16];
    char cipher[64];
    char final_url[384];  /* yo'naltirishdan keyingi manzil (bo'lsa) */
} http_info_t;

/* HTTP/HTTPS GET. HTTP holat kodi yoki <0 (xato). Yo'naltirishlarga (3xx) ergashadi.
 * body — javob tanasi (NUL bilan tugaydi). err — xato matni.
 * HTTPS'da sertifikat har doim tekshiriladi (/system/etc/security/cacerts.pem). */
int http_get(const char *url, char *body, int body_len, int timeout_ms, char *err, int err_len);
int http_get_ex(const char *url, char *body, int body_len, int timeout_ms, char *err, int err_len,
                http_info_t *info);

/* Yuklangan ildiz sertifikatlar soni (0 — HTTPS ishlamaydi). */
int tls_ca_count(void);

/* Fon oqimida HTTP so'rovi (UI qotib qolmasligi uchun). */
typedef struct {
    pthread_mutex_t lock;
    int busy, done;
    int status;
    long elapsed_ms;
    char url[256];
    char body[4096];
    char err[96];
    http_info_t info;
} fetch_t;

void fetch_start(fetch_t *f, const char *url);
/* Yangi natija tayyor bo'lsa 1 qaytaradi (bir marta). */
int fetch_poll(fetch_t *f);

#endif
