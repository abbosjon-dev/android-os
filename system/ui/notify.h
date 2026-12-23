/* Nur OS — bildirishnomalar. */
#ifndef NUR_NOTIFY_H
#define NUR_NOTIFY_H

#include <time.h>

#define NOTIFY_MAX 16

typedef struct {
    char app[32];
    char text[96];
    time_t when;
} notification_t;

/* Yangi bildirishnoma: tezkor panelga qo'shiladi va ekran tepasida qisqa ko'rinadi. */
void notify_post(const char *app, const char *text);
/* Ilova jarayonida: bildirishnomani shell'ga yuborish (NULL bo'lsa — mahalliy). */
extern void (*notify_hook_fn)(const char *app, const char *text);
/* shell: yangi bildirishnoma kelganda ovoz chiqarish */
extern void (*notify_sound_fn)(void);
int notify_count(void);
/* 0 — eng yangisi. */
const notification_t *notify_get(int i);
void notify_clear(void);
/* Hozir ko'rsatilayotgan "banner" (yoki NULL) va uning ko'rinish darajasi 0..1. */
const notification_t *notify_banner(float *visibility);

#endif
