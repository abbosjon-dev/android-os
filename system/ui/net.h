/* Nur OS — tarmoq: holat, DNS, HTTP va HTTPS mijozi. */
#ifndef NUR_NET_H
#define NUR_NET_H

#include <pthread.h>
#include <stddef.h>

typedef struct {
    int up;               /* IP manzil olingan */
    char iface[16];
    char ip[16], mask[16], gw[16], dns[16], mac[20];
    long lease;           /* soniya */
} net_state_t;

/* /run/net/state faylidan (netd yozadi) holatni o'qiydi. Ulangan bo'lsa 1. */
int net_get_state(net_state_t *st);

/* ---- Wi-Fi (wifid yozadigan /run/net/wifi va /run/net/wifi_scan) ---- */
enum { WIFI_OPEN = 0, WIFI_WPA2 = 1, WIFI_UNSUPPORTED = 2, WIFI_WPA3 = 3 };
typedef struct {
    int present;           /* Wi-Fi qurilmasi bor (wifid ishlayapti) */
    int enabled;
    char state[16];        /* disabled noiface idle connecting auth dhcp connected */
    char ssid[33], ssid_hex[65];
    int signal;            /* dBm */
    char ip[16];
    char error[96];
} wifi_status_t;
typedef struct {
    char ssid[33], ssid_hex[65], bssid[18];
    int dbm, sec, freq, saved, connected;
} wifi_net_t;
/* Holat; ulangan bo'lsa 1. */
int wifi_get_status(wifi_status_t *w);
int wifi_scan_list(wifi_net_t *out, int max);
/* Signal darajasi 0..3 (dBm dan). */
int wifi_level(int dbm);
/* wifid ga buyruq (Sozlamalar; ilova jarayonida shell orqali, PERM_SYSTEM kerak):
 * "scan", "connect\t<hex>\t<parol>", "forget\t<hex>", "enable\t0|1", "disconnect" */
void wifi_command(const char *cmd);
extern void (*wifi_cmd_hook)(const char *cmd);
/* Shell: buyruqni tekshirib wifid soketiga yuboradi. */
int wifi_send(const char *cmd);

/* Domen nomini IPv4 manzilga aylantiradi (o'zimizning DNS so'rovi). 0 — muvaffaqiyat. */
int dns_resolve(const char *host, char *ip_out, int len);

/* Ulanish haqida ma'lumot (HTTPS bo'lsa TLS versiyasi va shifr). */
typedef struct {
    int secure;
    char tls[16];
    char cipher[64];
    char final_url[2048]; /* oxirgi (yo'naltirishdan keyingi) manzil */
    char content_type[96];
    char acao[160];       /* Access-Control-Allow-Origin (JavaScript so'rovlari uchun) */
    int acac;             /* Access-Control-Allow-Credentials: true */
    char filename[128];   /* Content-Disposition: filename=… (bo'lsa) */
} http_info_t;

/* Qo'shimcha so'rov parametrlari (NULL — oddiy GET). */
typedef struct {
    const char *method;        /* "GET" (standart) yoki "POST" */
    const char *body;          /* POST tanasi */
    size_t body_len;
    const char *content_type;  /* standart: application/x-www-form-urlencoded */
    const char *accept;
    int cookies;               /* brauzer cookie omborini ishlatish (cookies.h) */
    const char *origin;        /* Origin sarlavhasi (JavaScript so'rovi) yoki NULL */
} http_req_t;

int http_request(const char *url, const http_req_t *rq, unsigned char **out, size_t *out_len, size_t max_len,
                 int timeout_ms, char *err, int err_len, http_info_t *info);
/* Nisbiy havolani to'liq manzilga aylantiradi. */
void url_resolve(const char *base, const char *ref, char *out, int len);

/* HTTP/HTTPS GET. HTTP holat kodi yoki <0 (xato). Yo'naltirishlarga (3xx) ergashadi.
 * body — javob tanasi (NUL bilan tugaydi). err — xato matni.
 * HTTPS'da sertifikat har doim tekshiriladi (/system/etc/security/cacerts.pem). */
int http_get(const char *url, char *body, int body_len, int timeout_ms, char *err, int err_len);
int http_get_ex(const char *url, char *body, int body_len, int timeout_ms, char *err, int err_len,
                http_info_t *info);

/* Javobni xotiraga o'qiydi (binar xavfsiz, ko'pi bilan max_len bayt).
 * *out — malloc qilingan (NUL bilan tugaydi), chaqiruvchi free() qiladi. */
int http_fetch(const char *url, unsigned char **out, size_t *out_len, size_t max_len, int timeout_ms,
               char *err, int err_len, http_info_t *info);
/* Faylni yuklab olish (atomik: avval .part, keyin rename). 200 — muvaffaqiyat. */
int http_download(const char *url, const char *path, size_t max_len, int timeout_ms, char *err, int err_len,
                  http_info_t *info, size_t *size_out);

/* Yuklangan ildiz sertifikatlar soni (0 — HTTPS ishlamaydi). */
int tls_ca_count(void);

/* Fon oqimida HTTP so'rovi (UI qotib qolmasligi uchun). */
typedef struct {
    pthread_mutex_t lock;
    int busy, done;
    int status;
    long elapsed_ms;
    char url[256];
    char path[256];       /* yuklab olish rejimi: fayl yo'li */
    char body[32768];
    char err[96];
    size_t size;
    http_info_t info;
} fetch_t;

void fetch_start(fetch_t *f, const char *url);
/* Faylni fon oqimida yuklab olish (status == 200 — tayyor). */
void fetch_download(fetch_t *f, const char *url, const char *path);
/* Yangi natija tayyor bo'lsa 1 qaytaradi (bir marta). */
int fetch_poll(fetch_t *f);

/* ---- WebSocket mijozi (RFC 6455). Bitta oqimdan ishlatiladi (o'qish va yozish birga). ---- */
typedef struct ws_conn ws_conn_t;
/* Ulanish va qo'l berib ko'rishish. NULL — xato (err). proto_out — server tanlagan protokol. */
ws_conn_t *ws_open(const char *url, const char *origin, const char *protocols, int timeout_ms,
                   char *proto_out, int proto_len, char *err, int err_len);
int ws_fd(const ws_conn_t *w);
/* Buferda o'qilmagan ma'lumot bor (poll qilmasdan ws_recv chaqirish mumkin). */
int ws_pending(ws_conn_t *w);
/* Bitta kadr (niqoblangan). opcode: 1 matn, 2 binar, 8 yopish, 9 ping. 0 — muvaffaqiyat. */
int ws_send(ws_conn_t *w, int opcode, const void *data, size_t len, int timeout_ms);
/* Keyingi xabar: 1 matn, 2 binar, 8 yopish (out — kod + sabab); ping'ga o'zi javob beradi.
 * timeout_ms — yangi kadrni kutish; kadr kelmasa 0. <0 — ulanish uzildi (-1), protokol xatosi (-2) yoki xabar juda katta (-3). out — malloc. */
int ws_recv(ws_conn_t *w, int timeout_ms, unsigned char **out, size_t *out_len, size_t max_len);
void ws_close(ws_conn_t *w);

#endif
