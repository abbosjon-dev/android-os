/* Nur OS — matn chizish (stb_truetype asosida, glif keshi bilan). */
#ifndef NUR_FONT_H
#define NUR_FONT_H

#include "gfx.h"

typedef enum { FONT_LIGHT, FONT_REGULAR, FONT_MEDIUM, FONT_SEMIBOLD, FONT_COUNT } font_weight_t;

typedef enum { ALIGN_LEFT, ALIGN_CENTER, ALIGN_RIGHT } text_align_t;

/* dir ichidan Inter-*.otf shriftlarini yuklaydi. 0 — muvaffaqiyat. */
int font_init(const char *dir);

int text_width(font_weight_t f, int size, const char *utf8);
/* text_draw ning y sidan tayanch chiziqqacha masofa; ascent/descent — piksel (NULL bo'lishi mumkin) */
int text_baseline(font_weight_t f, int size, int *ascent_px, int *descent_px);
int text_width_n(font_weight_t f, int size, const char *utf8, int len);
/* Matn qatorining yuqori chap burchagi (x, y) bo'yicha chiziladi.
 * Qatorning balandligi ≈ size * 1.2. */
void text_draw(surface_t *s, font_weight_t f, int size, int x, int y, uint32_t color, const char *utf8);
void text_draw_n(surface_t *s, font_weight_t f, int size, int x, int y, uint32_t color, const char *utf8, int len);
/* r to'rtburchak ichida gorizontal tekislash va vertikal markazlash. */
void text_draw_in(surface_t *s, font_weight_t f, int size, rect_t r, text_align_t align, uint32_t color, const char *utf8);

/* Matnni r.w kengligida so'zlar bo'yicha qatorlarga bo'lib chizadi ('\n' ham hisobga olinadi).
 * s == NULL bo'lsa faqat o'lchaydi. max_lines > 0 — qatorlar chegarasi.
 * end_x/end_y — matn oxiri (kursor) joyi. Umumiy balandlikni qaytaradi. */
int text_wrap(surface_t *s, font_weight_t f, int size, rect_t r, int line_h, uint32_t color, const char *utf8,
              int max_lines, int *end_x, int *end_y);

#endif
