/* Nur OS — HTML dvigatelining ichki ta'riflari (html.c va dom.c uchun; ilovalar ishlatmaydi). */
#ifndef NUR_HTML_INT_H
#define NUR_HTML_INT_H

#include <stdlib.h>

#include "html.h"

#define MAX_OPS   400000
#define MAX_BOXES 200000

enum { OP_TEXT, OP_OPEN, OP_CLOSE };
enum { F_HIDDEN = 1, F_CENTER = 2 };

/* ---------- Teglar ---------- */
enum {
    T_OTHER, T_A, T_B, T_STRONG, T_I, T_EM, T_U, T_P, T_DIV, T_BR, T_HR, T_H1, T_H2, T_H3, T_H4, T_H5, T_H6,
    T_UL, T_OL, T_LI, T_DL, T_DT, T_DD, T_PRE, T_CODE, T_KBD, T_SAMP, T_TT, T_BLOCKQUOTE, T_TABLE, T_TR, T_TD,
    T_TH, T_CAPTION, T_IMG, T_INPUT, T_TEXTAREA, T_BUTTON, T_FORM, T_SMALL, T_SUP, T_SUB, T_CENTER, T_SECTION,
    T_ARTICLE, T_HEADER, T_FOOTER, T_NAV, T_MAIN, T_ASIDE, T_FIGURE, T_FIGCAPTION, T_ADDRESS, T_DETAILS,
    T_SUMMARY, T_FIELDSET, T_LEGEND, T_BODY, T_HTML, T_TBODY, T_THEAD, T_TFOOT, T_MARK, T_LABEL, T_SPAN,
    T_SELECT, T_CANVAS, T_AUDIO, T_COUNT
};

/* Forma maydoni bo'lgan teglar (hdoc_t.fields'ga bog'langan). */
#define IS_FIELD_TAG(t) ((t) == T_INPUT || (t) == T_TEXTAREA || (t) == T_BUTTON || (t) == T_SELECT)

#define GROW(arr, n, cap)                                                        \
    do {                                                                         \
        if ((n) >= (cap)) {                                                      \
            int nc_ = (cap) ? (cap) * 2 : 64;                                    \
            void *np_ = realloc((arr), sizeof(*(arr)) * (size_t)nc_);            \
            if (!np_) abort();                                                   \
            (arr) = np_;                                                         \
            (cap) = nc_;                                                         \
        }                                                                        \
    } while (0)

extern const char *const tag_names[T_COUNT];
int html_is_block(int t);
int html_lookup_tag(const char *name, int n);
int html_pool_add(hdoc_t *d, const char *s, int n);
void html_op(hdoc_t *d, int kind, int tag, int a, int b, int c);
/* Tuzatilgan uslub jadvali (style="" yoki JavaScript) — d->inl ga qo'shiladi, indeks qaytadi. */
int html_add_inline(hdoc_t *d, const css_decl_t *dc);

#endif
