/* Nur OS — UI umumiy qismlari: mavzu, vidjetlar, ilova interfeysi. */
#ifndef NUR_UI_H
#define NUR_UI_H

#include "font.h"
#include "gfx.h"
#include "input.h"

#define OS_NAME     "Nur OS"
#define OS_VERSION  "0.1 (1-bosqich)"

/* ---- O'lcham: dizayn 720 piksel kenglik uchun chizilgan ---- */
extern float ui_scale;
#define DP(v) ((int)((v) * ui_scale + 0.5f))

/* ---- Mavzu ---- */
typedef struct {
    int dark;
    uint32_t bg, surface, surface2, text, text2, accent, on_accent, divider, danger;
} theme_t;
extern theme_t theme;
void theme_set(int dark);

/* ---- Bosish holati (tugmalarni "bosilgan" ko'rsatish uchun) ---- */
typedef struct {
    int down;
    int x, y;
    int start_x, start_y;
} pointer_t;
extern pointer_t ptr;
void ptr_update(const event_t *ev);
/* Barmoq hozir r ichida bosib turibdimi. */
int ui_pressed(rect_t r);
/* Hodisa r ichidagi "teginish" (bosish va qo'yib yuborish r ichida). */
int ui_tapped(const event_t *ev, rect_t r);

/* ---- Vidjetlar ---- */
void ui_button(surface_t *s, rect_t r, const char *label, uint32_t bg, uint32_t fg, int font_size);
void ui_toggle(surface_t *s, rect_t r, int on);
/* Ilova sarlavhasi; sarlavhadan keyingi bo'sh joyni qaytaradi. */
rect_t ui_header(surface_t *s, rect_t content, const char *title);
void ui_status_bar(surface_t *s, int height, uint32_t fg);
void ui_progress(surface_t *s, rect_t r, float value, uint32_t fg, uint32_t bg);

/* ---- Ilovalar ---- */
typedef struct app {
    const char *id;
    const char *title;
    uint32_t c1, c2;                       /* ikonka gradienti */
    void (*icon)(surface_t *s, rect_t r);  /* ikonka rasmi */
    void (*open)(void);
    void (*draw)(surface_t *s, rect_t r);
    void (*event)(const event_t *ev, rect_t r);
    int (*tick)(void);                     /* 1 qaytarsa — qayta chizish kerak */
} app_t;

void ui_app_icon(surface_t *s, const app_t *a, rect_t r);

extern const app_t app_settings, app_clock, app_calculator, app_monitor, app_about;

/* Tizimga buyruq (init'ga signal). */
void ui_request_reboot(void);
void ui_request_poweroff(void);

/* Kun va oy nomlari (o'zbekcha). */
extern const char *const uz_weekdays[7];
extern const char *const uz_months[12];

#endif
