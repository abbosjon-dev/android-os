/* Nur OS — oddiy HTML dvijogi (brauzer uchun).
 *
 * Ikki bosqich:
 *   html_parse()  — HTML matnini teglar va matn ro'yxatiga aylantiradi (havolalar, rasmlar,
 *                   formalar shu yerda yig'iladi; JavaScript va CSS bajarilmaydi);
 *   html_layout() — berilgan kenglik uchun qutilar (matn, rasm, maydon) joylashuvini hisoblaydi.
 * Rasm o'lchami ma'lum bo'lganda (yuklangandan keyin) qayta joylashtiriladi.
 */
#ifndef NUR_HTML_H
#define NUR_HTML_H

#include <stdint.h>

#include "font.h"

enum { HB_TEXT, HB_RECT, HB_IMG, HB_FIELD };

typedef struct {
    uint8_t kind, font, underline, button;
    int x, y, w, h;
    int size;
    uint32_t color;
    int off, len;      /* HB_TEXT: matn doc->pool ichida */
    int link;          /* doc->links indeksi yoki -1 */
    int img;           /* HB_IMG: doc->imgs indeksi */
    int field;         /* HB_FIELD yoki tugma: doc->fields indeksi, yo'q bo'lsa -1 */
} hbox_t;

typedef struct {
    char *url;
    int attr_w, attr_h;    /* width/height atributlari (CSS px), 0 — yo'q */
    int nat_w, nat_h;      /* haqiqiy o'lcham (yuklangandan keyin), 0 — noma'lum */
} himg_t;

enum { HF_TEXT, HF_PASSWORD, HF_HIDDEN, HF_SUBMIT, HF_TEXTAREA, HF_BUTTON };

typedef struct {
    int form;              /* -1 — formasiz */
    int type;              /* HF_* */
    char *name, *value;    /* boshlang'ich qiymat */
    char *placeholder;
} hfield_t;

typedef struct {
    char *action;
    int post;
} hform_t;

typedef struct {
    int kind, tag, a, b, c;  /* ichki: teglar va matn ro'yxati */
} hop_t;

typedef struct {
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
    char title[160];
    char base[2048];
    /* html_layout natijasi */
    hbox_t *box;
    int nbox, cbox;
    int height;
} hdoc_t;

/* utf8 bo'lmagan (windows-1251 / latin-1) matnni ham qabul qiladi. */
hdoc_t *html_parse(const char *html, int len, const char *url, const char *content_type);
/* Oddiy matnni (text/plain) hujjatga aylantiradi. */
hdoc_t *html_plain(const char *text, int len, const char *url);
void html_layout(hdoc_t *d, int width);
void html_free(hdoc_t *d);
const char *html_text(const hdoc_t *d, const hbox_t *b);
/* Matn qutisi uchun asosiy o'lcham (CSS 16px ga mos). */
int html_base_size(void);

#endif
