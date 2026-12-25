/* Nur OS — oddiy HTML dvijogi (brauzer uchun).
 *
 * Ikki bosqich:
 *   html_parse()  — HTML matnini teglar va matn ro'yxatiga aylantiradi (havolalar, rasmlar,
 *                   formalar, <style> va <link> uslublari shu yerda yig'iladi; JavaScript bajarilmaydi);
 *   html_layout() — berilgan kenglik uchun qutilar (matn, rasm, maydon) joylashuvini hisoblaydi.
 * Rasm o'lchami ma'lum bo'lganda (yuklangandan keyin) qayta joylashtiriladi.
 */
#ifndef NUR_HTML_H
#define NUR_HTML_H

#include <stdint.h>

#include "css.h"
#include "font.h"

enum { HB_TEXT, HB_RECT, HB_IMG, HB_FIELD, HB_CLIP, HB_TF };

typedef struct {
    uint8_t kind, font, underline, button;
    int x, y, w, h;
    int size;
    uint32_t color;
    uint32_t bg;       /* HB_TEXT: CSS fon rangi (alfa 0 — yo'q) */
    int off, len;      /* HB_TEXT: matn doc->pool ichida */
    int link;          /* doc->links indeksi yoki -1 */
    int img;           /* HB_IMG: doc->imgs indeksi */
    int field;         /* HB_FIELD yoki tugma: doc->fields indeksi, yo'q bo'lsa -1 */
    /* HB_RECT (CSS blok qutisi): color — fon (alfa 0 — yo'q), chegara va burchak radiusi */
    uint32_t bcolor;
    uint8_t bw[4];     /* yuqori, o'ng, past, chap (piksel) */
    int radius;
    int op;            /* qutini yaratgan eng ichki elementning ops indeksi (-1 — yo'q); DOM tugunini topish uchun */
    int16_t rdy;       /* inline position: relative — qator tekislangandan keyingi vertikal siljish */
    int16_t z;         /* bo'yash qatlami (position/z-index); qutilar shu bo'yicha tartiblangan */
    uint8_t fixed;     /* position: fixed — aylantirilganda joyida qoladi */
    uint8_t oof;       /* oqimdan tashqari (absolute) — qator tekislashda hisobga olinmaydi */
    uint16_t sticky;   /* position: sticky — doc->stk indeksi + 1, 0 — yo'q */
    int clip;          /* kesuvchi HB_CLIP qutisi indeksi (overflow: hidden), -1 — yo'q.
                        * HB_CLIP o'zi chizilmaydi: x,y,w,h — kesish to'rtburchagi, bw[0] — 1: x, 2: y bo'yicha;
                        * uning clip maydoni — tashqi kesuvchi (zanjir). */
    int tf;            /* qutiga ta'sir qiluvchi eng ichki HB_TF qutisi (CSS transform), -1 — yo'q.
                        * HB_TF chizilmaydi: x,y,w,h — elementning chegara qutisi, off — doc->tfs indeksi;
                        * uning clip/tf maydonlari — tashqi kontekst. Bir element ham transform, ham overflow
                        * bo'lsa HB_CLIP ning tf'i shu HB_TF bo'ladi (kesish transform ichida). */
    int deco;          /* HB_RECT: doc->decos indeksi + 1 (gradient fon, soya), 0 — yo'q */
} hbox_t;

/* position: sticky — joylashuv pikselida. Element oddiy joyida [y, y+h); aylantirilganda oyna chetidan
 * top/bottom masofada yopishib turadi, lekin ota blok [ptop, pbot) dan chiqmaydi. HSTK_AUTO — berilmagan. */
#define HSTK_AUTO (-0x7fffffff)
typedef struct { int y, h, top, bottom, ptop, pbot; } hsticky_t;

/* blok bezagi: gradient fon (kind 0 — yo'q) va soya (CSS px emas — joylashuv pikselida) */
typedef struct {
    css_grad_t grad;
    int sx, sy, blur, spread;
    uint32_t scolor;   /* alfa 0 — soya yo'q */
} hdeco_t;

/* transform parametrlari (joylashuv pikselida): p' = o + s*(p - o) + t, o — markaz (origin) */
typedef struct {
    float sx, sy;
    float tx, txp, ty, typ;   /* siljitish: px va chegara qutisi o'lchamiga nisbatan ulush (0..1) */
    float rot, skx;           /* burilish va qiyshayish (radian): p' = o + R(rot)·K(skx)·S·(p - o) + t */
    float oxp, ox, oyp, oy;   /* transform-origin: ulush + px */
    float opacity;            /* 0..1 (guruh shaffofligi — avlodlarga ko'paytiriladi) */
    int op;                   /* elementning ops indeksi (animatsiya holati kaliti) */
    /* animation: doc->kfs[kf0 .. kf0+nkf-1], nkf = 0 — yo'q */
    uint32_t a_name;
    int kf0, nkf;
    float a_dur, a_delay, a_iter;   /* iter < 0 — cheksiz */
    uint8_t a_dir, a_fill, a_paused;
    css_ease_t a_ease;
    /* transition: [0] — transform, [1] — opacity */
    uint8_t tr_on;            /* CSS_TP_* */
    float tr_dur[2], tr_delay[2];
    css_ease_t tr_ease[2];
    css_filter_t filter;      /* CSS filter (blur/drop-shadow — CSS px) */
} htf_t;

/* @keyframes bosqichi (joylashuv pikselida) */
typedef struct {
    float off;
    uint8_t has;              /* 1 — transform, 2 — opacity, 4 — o'z vaqt funksiyasi */
    float sx, sy, tx, txp, ty, typ, rot, skx, opacity;
    css_ease_t ease;
} hkf_t;

typedef struct {
    char *url;
    int attr_w, attr_h;    /* width/height atributlari (CSS px), 0 — yo'q */
    int nat_w, nat_h;      /* haqiqiy o'lcham (yuklangandan keyin), 0 — noma'lum */
    int canvas;            /* 1 — <canvas> (url bo'sh, piksellar cv da) */
    struct canvas *cv;     /* JS getContext() da yaratiladi */
    uint32_t color;        /* currentColor (joylashtirishda yoziladi; SVG uchun) */
    int svg_inline;        /* 1 — sahifa ichidagi <svg> (url = data:image/svg+xml;raw,…) */
    int audio;             /* <audio>: HA_* bitlari (0 — rasm/canvas) */
    int aid;               /* brauzer ovoz elementi (0 — hali yaratilmagan) */
    int src_gen;           /* src o'zgarganda oshadi (brauzer qayta yuklaydi) */
} himg_t;
enum { HA_AUDIO = 1, HA_CONTROLS = 2, HA_AUTOPLAY = 4, HA_LOOP = 8, HA_MUTED = 16 };
#define HA_CTRL_W 300          /* boshqaruv paneli (CSS px) */
#define HA_CTRL_H 54
/* audio atributi nomidan bit (controls, autoplay, loop, muted), 0 — boshqa */
int html_audio_flag(const char *name);
/* bitlarga qarab o'lchamni yangilaydi */
void html_audio_size(himg_t *im);

enum { HF_TEXT, HF_PASSWORD, HF_HIDDEN, HF_SUBMIT, HF_TEXTAREA, HF_BUTTON, HF_CHECKBOX, HF_RADIO, HF_SELECT, HF_RANGE };
#define HF_IS_CHECK(t) ((t) == HF_CHECKBOX || (t) == HF_RADIO)

typedef struct {
    int form;              /* -1 — formasiz */
    int type;              /* HF_* */
    char *name, *value;    /* boshlang'ich qiymat */
    char *placeholder;
    char *tname;           /* type atributi (asl yozuvi), NULL — berilmagan */
    int checked;           /* checkbox/radio: joriy holat */
    /* <select>: variantlar (matn va qiymat), tanlangan indeks (-1 — yo'q) */
    char **opt_label, **opt_value;
    int nopt, sel;
    /* range: oraliq va qadam */
    double rmin, rmax, rstep;
} hfield_t;

/* range qiymatini oraliq va qadamga moslab satrga aylantiradi (malloc). */
char *html_range_fmt(hfield_t *f, double v);
/* <select>: i-variantni tanlash (value yangilanadi). */
void html_select_set(hfield_t *f, int i);

typedef struct {
    char *action;
    int post;
} hform_t;

typedef struct {
    int kind, tag, a, b, c;  /* ichki: teglar va matn ro'yxati */
    int id, cls, sty;        /* OP_OPEN: id / class (pool ofseti) va style="" (doc->inl indeksi), yo'q — -1 */
    int js;                  /* OP_OPEN: onclick="" kodi (pool ofseti), yo'q — -1 */
    int xa;                  /* OP_OPEN: boshqa atributlar "nom\x1fqiymat\x1e..." (pool ofseti), yo'q — -1 */
} hop_t;

/* Elementning qo'shnilar orasidagi o'rni (CSS :nth-child, +, ~ uchun) */
typedef struct {
    int idx, cnt, tidx, tcnt; /* 1 dan */
    int prev;                 /* oldingi qo'shni elementning OP_OPEN indeksi, -1 */
    int empty;
} hsib_t;

typedef struct {
    char *src;               /* tashqi skript manzili (brauzer yuklab code ga yozadi) yoki NULL */
    char *code;
} hscript_t;

typedef struct hdoc_s {
    /* html_parse natijasi */
    char *pool;
    int plen, pcap, plen0;   /* plen0 — tahlildan keyingi uzunlik (joylashuv shundan keyin yozadi) */
    hop_t *ops;
    int nops, cops;
    char **links;
    int nlinks, clinks;
    himg_t *imgs;
    int nimgs, cimgs;
    hform_t *forms;
    int nforms, cforms;
    hfield_t *fields;
    int nfields, cfields;
    /* CSS */
    css_sheet_t *css;
    css_decl_t *inl;         /* style="" atributlari */
    int ninl, cinl;
    char *css_urls[8];       /* <link rel=stylesheet> — brauzer yuklab html_add_css() bilan qo'shadi */
    int ncss_urls;
    css_decl_t *ostyle;      /* har bir OP_OPEN uchun hisoblangan uslub (kesh) */
    uint8_t *ostyle_ok;
    hsib_t *sib;             /* ops bo'yicha (ostyle_ok bilan birga yangilanadi) */
    int focus_field;         /* :focus — fokusdagi maydon indeksi (-1), brauzer o'rnatadi */
    uint32_t bg;             /* body/html foni (alfa 0 — yo'q) */
    char title[160];
    char base[2048];
    /* JavaScript: <script> lar hujjat tartibida; DOM daraxti va dvigatel holati (brauzer boshqaradi) */
    hscript_t *scripts;
    int nscripts, cscripts;
    struct dom *dom;
    void *js;
    void (*js_free)(struct hdoc_s *d);
    /* html_layout natijasi */
    hbox_t *box;
    int nbox, cbox;
    htf_t *tfs;              /* transform parametrlari (HB_TF.off) */
    int ntf, ctf;
    hdeco_t *decos;          /* blok bezaklari (HB_RECT.deco - 1) va matn soyalari (HB_TEXT.deco - 1) */
    int ndeco, cdeco;
    int *face_font;          /* @font-face (css_font_faces tartibida) → shrift raqami, -1 — yuklanmagan; brauzer to'ldiradi */
    int nface_font;
    hsticky_t *stk;          /* position: sticky elementlari (hbox_t.sticky - 1) */
    int nstk, cstk;
    hkf_t *kfs;              /* animatsiya bosqichlari (htf_t.kf0) */
    int nkf, ckf;
    int height;
} hdoc_t;

/* utf8 bo'lmagan (windows-1251 / latin-1) matnni ham qabul qiladi. */
hdoc_t *html_parse(const char *html, int len, const char *url, const char *content_type);
/* Oddiy matnni (text/plain) hujjatga aylantiradi. */
hdoc_t *html_plain(const char *text, int len, const char *url);
void html_layout(hdoc_t *d, int width);
/* Tashqi uslublar jadvalini qo'shadi (keyingi html_layout qo'llaydi). */
void html_add_css(hdoc_t *d, const char *text, int len);
/* base — jadval manzili (@font-face url'lari shunga nisbatan) */
void html_add_css_base(hdoc_t *d, const char *text, int len, const char *base);
void html_free(hdoc_t *d);
/* Uslub keshini tozalaydi (:focus, :checked o'zgarganda); keyin html_layout kerak. */
void html_restyle(hdoc_t *d);
const char *html_text(const hdoc_t *d, const hbox_t *b);
/* Matn qutisi uchun asosiy o'lcham (CSS 16px ga mos). */
int html_base_size(void);
/* Joylashtirish pikseli / CSS px (masshtab bilan). */
float html_css_scale(void);
extern float html_zoom; /* sahifa masshtabi (chimdish), 1.0 = asl */
/* Ko'rinadigan oyna (position: fixed uchun): balandlik va hujjat chetidagi chekinish, joylashtirish pikselida. */
extern int html_view_h, html_view_margin;
/* JavaScript yoqilgan: <noscript> ichidagi matn ko'rsatilmaydi (standart: 1). */
extern int html_js_enabled;

#endif
