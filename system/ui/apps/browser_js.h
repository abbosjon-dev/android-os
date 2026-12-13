/* Nur OS — brauzer uchun JavaScript (QuickJS).
 *
 * Har bir skriptli hujjat o'z QuickJS muhitiga ega (xotira 64 MB, vaqt chegarasi). Skriptlar
 * sahifani dom.h orqali o'zgartiradi; brauzer har chaqiruvdan keyin doc->dom->dirty ni tekshirib
 * dom_sync() va qayta joylashtirishni bajaradi. Brauzer funksiyalari faqat hook'lar orqali
 * chaqiriladi va ular ishni darhol emas, JavaScript tugagach bajarishi kerak (navigatsiya).
 */
#ifndef NUR_BROWSER_JS_H
#define NUR_BROWSER_JS_H

#include "../dom.h"

typedef struct {
    void (*navigate)(const char *url);        /* location.href = ... */
    void (*alert)(const char *msg);
    const char *(*field_get)(int field);      /* joriy matn (NULL — hali maydon yo'q) */
    void (*field_set)(int field, const char *v);
    int (*view_width)(void);                  /* window.innerWidth (CSS px) */
    const char *(*page_url)(void);            /* sahifa manzili (cookie va so'rovlar manbasi) */
    int (*session_id)(void);                  /* varaq identifikatori (sessionStorage), > 0 */
    /* Element o'lchamlari (CSS px): x, y (oynaga nisbatan), w, h, scrollLeft, scrollTop, scrollWidth,
     * scrollHeight, clientWidth, clientHeight. op < 0 — sahifaning o'zi. 0 — topilmadi. */
    int (*metrics)(int op, double m[10]);
    /* Aylantirish (CSS px); NAN — o'zgarmaydi. op < 0 — sahifa. */
    void (*scroll_to)(int op, double left, double top);
    void (*flush)(void);                      /* DOM'ni sinxronlab qayta joylashtirish (o'lcham so'ralganda) */
    /* Yuklangan rasm piksellari (drawImage): w, h — bufer, nat_w, nat_h — asl o'lcham. NULL — tayyor emas */
    const uint32_t *(*img_pixels)(int img, int *w, int *h, int *nat_w, int *nat_h);
} bjs_host_t;

/* Hujjat skriptlarini ishga tushiradi (DOM quriladi). 0 — muvaffaqiyat; skript yo'q bo'lsa hech narsa qilmaydi. */
int bjs_start(hdoc_t *d, const bjs_host_t *host);
/* Vaqti kelgan taymerlarni bajaradi. 1 — biror narsa bajarildi. */
int bjs_tick(hdoc_t *d);
/* Keyingi taymergacha qolgan vaqt (soniya), taymer yo'q bo'lsa -1. */
double bjs_next_timer(hdoc_t *d);
/* Hodisani tugunga yuboradi (ko'tariladi). 1 — preventDefault() chaqirilgan. */
int bjs_dispatch(hdoc_t *d, dnode_t *target, const char *type);
/* Sensor hodisasi koordinatalar bilan (CSS px: client va page). up — barmoq ko'tarildi. */
int bjs_dispatch_pt(hdoc_t *d, dnode_t *target, const char *type, double cx, double cy, double px, double py, int up);
int bjs_active(const hdoc_t *d);

#endif
