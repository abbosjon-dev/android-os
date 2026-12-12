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
    EV_PINCH,   /* ikki barmoq: x,y — markaz, key — PINCH_*, mods — masshtab ×1000 (boshlanishga nisbatan; END — oxirgi qiymat) */
} event_type_t;

/* Ko'p barmoq. Birinchi barmoq odatdagi EV_POINTER_* hodisalarini beradi. Ikkinchi barmoq
 * tushganda birinchisi bekor qilinadi (EV_POINTER_UP, key = PTR_CANCEL, ekrandan tashqarida)
 * va EV_PINCH hodisalari boshlanadi. event_t tuzilishi o'zgarmagan — eski ilovalar ham ishlaydi. */
enum { PINCH_BEGIN = 0, PINCH_UPDATE = 1, PINCH_END = 2 };
#define PTR_CANCEL 1
#define PINCH_SCALE(e) ((float)(e)->mods / 1000.0f)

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
