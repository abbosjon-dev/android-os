/* Nur OS — brauzer uchun kichik CSS dvijogi.
 *
 * Qo'llanadi:
 *   selektorlar  — teg, .klass, #id, *, ularning birikmasi (div.a#b), avlod (A B) va bola (A > B),
 *                  vergul bilan ro'yxat; psevdo-klass/atributli selektorlar e'tiborsiz qoldiriladi;
 *   kaskad       — o'ziga xoslik (specificity), manba tartibi, !important, style="" atributi;
 *   @media       — min-width / max-width (telefon kengligi deb ~400px olinadi), print chiqarib tashlanadi;
 *   xususiyatlar — color, background(-color), font-size, font-weight, font-style, font (qisman),
 *                  text-align, display, visibility, text-decoration, margin(-top/-bottom/-left),
 *                  padding-left.
 * Rangga oid qiymatlar meros bo'yicha o'tadi (color, font-*, text-align); boshqalari — yo'q.
 */
#ifndef NUR_CSS_H
#define NUR_CSS_H

#include <stdint.h>

enum {
    CP_COLOR = 1 << 0, CP_BG = 1 << 1, CP_FSIZE = 1 << 2, CP_WEIGHT = 1 << 3, CP_ITALIC = 1 << 4,
    CP_ALIGN = 1 << 5, CP_DISPLAY = 1 << 6, CP_DECO = 1 << 7, CP_MT = 1 << 8, CP_MB = 1 << 9,
    CP_ML = 1 << 10, CP_VIS = 1 << 11,
};
enum { CSS_ALIGN_LEFT, CSS_ALIGN_CENTER, CSS_ALIGN_RIGHT };
enum { CSS_DISP_NONE, CSS_DISP_BLOCK, CSS_DISP_INLINE };
enum { CSS_FS_PX, CSS_FS_EM }; /* font-size: CSS px yoki ota-onaga nisbatan */

typedef struct {
    uint32_t set;        /* CP_* — qaysi xususiyatlar berilgan */
    uint32_t important;  /* CP_* — !important bilan berilganlar */
    uint32_t color, bg;  /* ARGB (alfa 0 — shaffof) */
    float fsize;
    uint8_t fsize_unit, bold, italic, align, display, underline, hidden;
    int16_t mt, mb, ml;  /* CSS px */
} css_decl_t;

typedef struct css_sheet css_sheet_t;

/* Element (selektor tekshiruvi uchun): klass — bo'sh joy bilan ajratilgan ro'yxat. */
typedef struct {
    const char *tag, *id, *cls;
} css_elem_t;

css_sheet_t *css_new(void);
void css_free(css_sheet_t *s);
/* Uslublar jadvalini qo'shadi (manba tartibi bo'yicha keyingi). */
void css_parse(css_sheet_t *s, const char *text, int len);
int css_rule_count(const css_sheet_t *s);
/* style="" qiymati: e'lonlar ro'yxati. */
void css_parse_decls(const char *text, int len, css_decl_t *out);
/* chain[0..n-1] — ildizdan elementgacha (oxirgisi — elementning o'zi). inline — style="" (NULL bo'lishi mumkin). */
void css_compute(const css_sheet_t *s, const css_elem_t *chain, int n, const css_decl_t *inline_, css_decl_t *out);
/* Rang matnini o'qish (#rgb, #rrggbb, rgb(), nomlar). 1 — muvaffaqiyat. */
int css_color(const char *v, int n, uint32_t *out);

#endif
