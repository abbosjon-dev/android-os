/* Nur OS — kiritish qurilmalari (Linux evdev: sensorli ekran, sichqoncha, klaviatura). */
#ifndef NUR_INPUT_H
#define NUR_INPUT_H

typedef enum {
    EV_POINTER_DOWN,
    EV_POINTER_MOVE,
    EV_POINTER_UP,
    EV_KEY_PRESS,
    EV_KEY_RELEASE,
    EV_TEXT,    /* matn kiritildi (ekran yoki jismoniy klaviaturadan) */
    EV_PASTE,   /* so'ralgan almashinuv buferi keldi: ui_clip_text() */
} event_type_t;

/* event_t.mods */
#define MOD_SHIFT 1
#define MOD_CTRL  2

typedef struct {
    event_type_t type;
    int x, y;   /* ekran koordinatalari (pointer hodisalari uchun) */
    int key;    /* Linux KEY_* kodi (EV_KEY_PRESS/RELEASE uchun) */
    char text[8]; /* UTF-8 matn (EV_TEXT uchun) */
    int mods;   /* MOD_* (EV_KEY_PRESS uchun) */
} event_t;

#define INPUT_MAX_DEVICES 16

/* /dev/input/event* qurilmalarini ochadi. Ochilgan qurilmalar soni. */
int input_open(int screen_w, int screen_h);
/* poll() uchun fayl deskriptorlari. */
int input_fds(int *fds, int max);
/* Tayyor hodisalarni o'qiydi; out ichiga max tagacha yozadi. */
int input_read(event_t *out, int max);
/* Sichqoncha (nisbiy) qurilmasi bo'lsa kursor ko'rsatiladi. */
int input_has_cursor(int *x, int *y);

#endif
