/* Nur OS — ekran klaviaturasi (o'zbek lotin alifbosi). */
#ifndef NUR_KEYBOARD_H
#define NUR_KEYBOARD_H

#include "gfx.h"
#include "input.h"

int kbd_height(void);
void kbd_reset(void);
void kbd_draw(surface_t *s, rect_t r);
/* Klaviatura sohasidagi hodisani ishlaydi. Tugma bosilsa out ga EV_TEXT yoki
 * EV_KEY_PRESS (KEY_BACKSPACE / KEY_ENTER) yozib 1 qaytaradi. */
int kbd_event(const event_t *ev, rect_t r, event_t *out);

/* Jismoniy klaviatura: KEY_* kodini matnga aylantiradi (shift holatini hisobga olib).
 * Matn bo'lsa 1 qaytaradi. */
int keymap_text(int key, int shift, char *out, int len);

#endif
