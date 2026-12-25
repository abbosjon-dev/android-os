/* Nur OS — UI umumiy qismlari: mavzu, vidjetlar, ilova interfeysi. */
#ifndef NUR_UI_H
#define NUR_UI_H

#include "font.h"
#include "gfx.h"
#include "input.h"
#include "sandbox.h"

#define OS_NAME     "Nur OS"
#define OS_VERSION  "2.2"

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
/* Mavzuni almashtirib, sozlamaga saqlaydi. */
void theme_toggle(void);
/* Animatsiyalar yoqilganmi (sozlama). */
int ui_animations(void);
void ui_set_animations(int on);
/* Ilova jarayonida sozlama o'zgarishini shell'ga yuborish uchun (aks holda NULL — to'g'ridan-to'g'ri saqlanadi). */
extern void (*ui_pref_hook)(const char *key, int value);
/* Sozlamani saqlash (ilova jarayonida — shell orqali). */
void ui_set_pref(const char *key, int value);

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

/* ---- Aylantirish (scroll) — barmoq bilan surish va inertsiya ---- */
typedef struct {
    float offset, velocity;
    int view_h;
    int dragging, moved;
    int last_y;
    double last_t;
} scroll_t;
void scroll_event(scroll_t *sc, const event_t *ev, rect_t area);
/* Inertsiya va chegaralarni qo'llaydi; harakatda bo'lsa 1 qaytaradi. */
int scroll_tick(scroll_t *sc, int content_h);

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
    void (*close)(void);                   /* bosh ekranga qaytishda (ixtiyoriy) */
    void (*draw)(surface_t *s, rect_t r);
    void (*event)(const event_t *ev, rect_t r);
    int (*tick)(void);                     /* 1 qaytarsa — qayta chizish kerak */
    int (*wants_keyboard)(void);           /* ekran klaviaturasi kerakmi (ixtiyoriy) */
    unsigned perms;                        /* so'raladigan ruxsatlar: PERM_* (sandbox.h) */
    /* O'rnatilgan (paketdan) ilovalar uchun — ichki ilovalarda NULL/0: */
    const char *icon_text;                 /* ikonka o'rniga harf/belgi (icon NULL bo'lsa) */
    const char *exec;                      /* bajariladigan fayl (/data/pkg/<id>/app) */
    const char *version;
    int uid;                               /* 0 — ichki ilova (uid = 10000 + tartib raqami) */
    const uint32_t *icon_px;               /* paketdagi res/icon.png (icon_w × icon_h), NULL — yo'q */
    int icon_w, icon_h;
    /* Fon ishi (ixtiyoriy, faqat ichki ilovalar): ilova ekranda bo'lmasa ham taxminan har soniyada
     * chaqiriladi; shell bunday ilovani yuklanishda fonda ishga tushiradi. 1 — qayta chizish kerak. */
    int (*bg)(void);
    /* Ovoz (ixtiyoriy): stereo int16 namunalarni lr ga yozadi (ko'pi bilan frames kadr) va
     * yozilganlar sonini qaytaradi; 0 — hozir ovoz yo'q. Chastota: audio_set_rate() (audio.h).
     * Ilova yopiq (fonda) bo'lsa ham chaqiriladi — musiqa ekran o'chganda ham yangrayveradi. */
    int (*audio)(int16_t *lr, int frames);
    /* Media buyrug'i (ixtiyoriy): MEDIA_CMD_* — tezkor panel yoki qulf ekranidan. */
    void (*media)(int cmd);
} app_t;

void ui_app_icon(surface_t *s, const app_t *a, rect_t r);
/* shell: ovoz chiqyaptimi (holat qatorida nota belgisi) */
extern int ui_status_audio;

/* ---- Media sessiya: "hozir yangramoqda" (tezkor panel va qulf ekranida boshqaruv) ---- */
enum { MEDIA_NONE = 0, MEDIA_PLAYING = 1, MEDIA_PAUSED = 2 };
enum { MEDIA_CMD_TOGGLE = 1, MEDIA_CMD_NEXT = 2, MEDIA_CMD_PREV = 3 };
void ui_media_publish(const char *title, const char *artist, int state, int permille);
extern void (*ui_media_hook)(const char *title, const char *artist, int state, int permille);
/* Belgilar: 0 — ijro, 1 — pauza, 2 — keyingi, 3 — oldingi */
void ui_media_icon(surface_t *s, int kind, float cx, float cy, float r, uint32_t c);
void ui_fill_tri(surface_t *s, float x0, float y0, float x1, float y1, float x2, float y2, uint32_t c);
/* Media kartochkasi (shell: panel va qulf ekrani). */
void ui_media_card(surface_t *s, rect_t r, const char *title, const char *artist, int playing, int permille,
                   uint32_t bg, uint32_t fg, uint32_t fg2);
/* Kartochkadagi tugma: MEDIA_CMD_* yoki 0. */
int ui_media_card_hit(rect_t r, int x, int y);
/* Tizim logotipi (yorug'lik — "nur"). */
void draw_logo(surface_t *s, float cx, float cy, float size);

extern const app_t app_settings, app_clock, app_calculator, app_monitor, app_about, app_notes, app_weather, app_network,
    app_store, app_browser, app_files, app_gallery, app_calendar, app_music;

/* Tizimga buyruq. shell'da — init'ga signal; ilova jarayonida — shell'ga so'rov
 * (ui_system_hook orqali; shell ilovaning PERM_SYSTEM ruxsatini tekshiradi). */
enum { SYS_REQ_REBOOT = 1, SYS_REQ_POWEROFF = 2 };
void ui_request_reboot(void);
void ui_request_poweroff(void);
extern void (*ui_system_hook)(int what);

/* Boshqa tizim so'rovlari (ilova jarayonida shell'ga yuboriladi, shell ruxsatni tekshiradi). */
void ui_request_perm(const char *app_id, unsigned perm, int granted);   /* Sozlamalar */
void ui_request_uninstall(const char *app_id);                          /* Sozlamalar */
void ui_request_install(const char *pkg_path);                          /* Do'kon */
/* Ekran qulfi: 1 — PIN o'rnatish/o'zgartirish, 2 — o'chirish (Sozlamalar). Oynani shell chizadi. */
void ui_request_lock(int op);
/* Diqqat so'rovi (budilnik/taymer): ekran yonadi va ilova oldingi planga chiqadi (faqat fon ishi bor ichki ilovalar). */
void ui_request_alert(void);
extern void (*ui_alert_hook)(void);   /* shell ichida (ilovalar shell jarayonida bo'lsa) */
extern void (*ui_lock_hook)(int op);   /* shell ichida (test rejimi) */
extern void (*ui_sysreq_hook)(int type, const char *text, int a, int b);

/* ---- Almashinuv buferi (nusxa olish / qo'yish) ----
 * Bufer shell'da saqlanadi; ilova faqat oldingi planda bo'lsa o'qiy oladi. */
#define CLIP_MAX 8192
void ui_clip_set(const char *text, int len);
/* Qo'yish so'rovi: 1 — matn hozir tayyor (ui_clip_text); 0 — keyin EV_PASTE hodisasi keladi. */
int ui_clip_request(void);
const char *ui_clip_text(void);
void ui_clip_store(const char *text, int len);
extern void (*ui_clip_hook)(int get, const char *text, int len);

/* Kun va oy nomlari (o'zbekcha). */
extern const char *const uz_weekdays[7];
extern const char *const uz_months[12];

#endif
