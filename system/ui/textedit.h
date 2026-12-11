/* Nur OS — matn tahrirlash maydoni (bir yoki ko'p qatorli).
 *
 * Kursor, belgilash (uzoq bosish, tutqichlar, Shift+strelkalar), nusxa olish / kesish /
 * qo'yish (menyu yoki Ctrl+C/X/V/A), surish. Ilovalar, brauzer manzil satri va
 * Wi-Fi paroli shu komponentdan foydalanadi.
 */
#ifndef NUR_TEXTEDIT_H
#define NUR_TEXTEDIT_H

#include "font.h"
#include "input.h"

enum { TE_USED = 1, TE_CHANGED = 2, TE_SUBMIT = 4 };

typedef struct {
    char *buf;
    int cap, len;
    int cur, anchor;            /* belgilash = [min, max) */
    int multiline, password;
    const char *placeholder;
    font_weight_t font;
    int size, line_h;           /* 0 — standart (DP(32) / DP(46)) */
    int focused;
    /* ichki holat */
    float scroll;
    int menu, menu_press;
    int pressing, moved, long_done, drag, last_y, last_x, press_x, press_y;
    double press_t, blink_t;
    int want_x, keep_visible;
    int ver, lay_ver, lay_w, nlines, lcap;
    int *ls, *le;
    rect_t rl;                  /* oxirgi chizilgan soha */
} textedit_t;

void te_init(textedit_t *t, char *buf, int cap, int multiline);
void te_set(textedit_t *t, const char *text);
void te_focus(textedit_t *t, int on);
void te_select_all(textedit_t *t);
void te_draw(surface_t *s, textedit_t *t, rect_t r);
/* TE_* bitlari: hodisa ishlatildimi, matn o'zgardimi, Enter (bir qatorli maydonda). */
int te_event(textedit_t *t, const event_t *ev, rect_t r);
/* Uzoq bosish va kursor miltillashi; qayta chizish kerak bo'lsa 1. */
int te_tick(textedit_t *t);
void te_free(textedit_t *t);

#endif
