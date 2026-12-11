/* Nur OS — tarmoq: holat, DNS va HTTP mijozi (tashqi kutubxonalarsiz). */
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

/* Oddiy HTTP GET (faqat http://). HTTP holat kodi yoki <0 (xato).
 * body — javob tanasi (NUL bilan tugaydi). err — xato matni. */
int http_get(const char *url, char *body, int body_len, int timeout_ms, char *err, int err_len);

/* Fon oqimida HTTP so'rovi (UI qotib qolmasligi uchun). */
typedef struct {
    pthread_mutex_t lock;
    int busy, done;
    int status;
    long elapsed_ms;
    char url[256];
    char body[4096];
    char err[96];
} fetch_t;

void fetch_start(fetch_t *f, const char *url);
/* Yangi natija tayyor bo'lsa 1 qaytaradi (bir marta). */
int fetch_poll(fetch_t *f);

#endif
