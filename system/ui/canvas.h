/* Nur OS — <canvas> uchun 2D rasterizator.
 *
 * Bufer: oddiy (premultiplied emas) ARGB, boshida to'liq shaffof. O'lcham — CSS pikselda (cw x ch),
 * zichlik k bo'yicha kattalashtirilgan (w = cw*k): rasm ekranda xira ko'rinmaydi. Barcha
 * koordinatalar CSS pikselda beriladi, joriy transformatsiya (burish ham) qo'llanadi.
 * Yo'llar: chiziq, kvadratik/kub Bezier, yoy, ellips, to'rtburchak. Bo'yash: nonzero/evenodd,
 * anti-aliasing (5 ta qo'shimcha qator + gorizontal aniq qoplash). Chiziq qalinligi, uchlari
 * (butt/round/square), ulanishlari (miter/round/bevel), gradientlar, kesish (clip),
 * globalAlpha, source-over / destination-out / copy, matn, rasmlar, piksel o'qish/yozish. */
#ifndef NUR_CANVAS_H
#define NUR_CANVAS_H

#include <stdint.h>

typedef struct canvas canvas_t;

enum { CV_PAINT_COLOR, CV_PAINT_LINEAR, CV_PAINT_RADIAL };
#define CV_MAX_STOPS 16
typedef struct {
    int kind;
    uint32_t color;
    float x0, y0, r0, x1, y1, r1;        /* gradient (foydalanuvchi koordinatalarida) */
    int nstop;
    float off[CV_MAX_STOPS];
    uint32_t col[CV_MAX_STOPS];
} cv_paint_t;

enum { CV_CAP_BUTT, CV_CAP_ROUND, CV_CAP_SQUARE };
enum { CV_JOIN_MITER, CV_JOIN_ROUND, CV_JOIN_BEVEL };
enum { CV_OP_OVER, CV_OP_DEST_OUT, CV_OP_COPY, CV_OP_DEST_OVER, CV_OP_LIGHTER };
enum { CV_ALIGN_START, CV_ALIGN_CENTER, CV_ALIGN_END };
enum { CV_BASE_ALPHABETIC, CV_BASE_TOP, CV_BASE_MIDDLE, CV_BASE_BOTTOM };

canvas_t *canvas_new(int cw, int ch, float k);
void canvas_free(canvas_t *c);
/* O'lchamni o'zgartiradi: rasm va holat tozalanadi (HTML qoidasi). */
void canvas_resize(canvas_t *c, int cw, int ch);
const uint32_t *canvas_pixels(const canvas_t *c, int *w, int *h);
unsigned canvas_gen(const canvas_t *c);   /* har o'zgarishda oshadi */
int canvas_css_w(const canvas_t *c);
int canvas_css_h(const canvas_t *c);

/* holat */
void cv_save(canvas_t *c);
void cv_restore(canvas_t *c);
void cv_transform(canvas_t *c, const double m[6], int reset);   /* reset — setTransform */
void cv_get_transform(const canvas_t *c, double m[6]);
void cv_set_paint(canvas_t *c, int stroke, const cv_paint_t *p);
void cv_set_line(canvas_t *c, double width, int cap, int join, double miter);
void cv_set_alpha(canvas_t *c, double a);
void cv_set_op(canvas_t *c, int op);
void cv_set_font(canvas_t *c, double px, int weight, int align, int baseline);

/* yo'l */
void cv_begin(canvas_t *c);
void cv_move(canvas_t *c, double x, double y);
void cv_line(canvas_t *c, double x, double y);
void cv_close(canvas_t *c);
void cv_quad(canvas_t *c, double cx, double cy, double x, double y);
void cv_bezier(canvas_t *c, double c1x, double c1y, double c2x, double c2y, double x, double y);
void cv_arc(canvas_t *c, double x, double y, double r, double a0, double a1, int ccw);
void cv_arc_to(canvas_t *c, double x1, double y1, double x2, double y2, double r);
void cv_ellipse(canvas_t *c, double x, double y, double rx, double ry, double rot, double a0, double a1, int ccw);
void cv_rect(canvas_t *c, double x, double y, double w, double h);
void cv_round_rect(canvas_t *c, double x, double y, double w, double h, double r);

void cv_fill(canvas_t *c, int evenodd);
void cv_stroke(canvas_t *c);
void cv_clip(canvas_t *c, int evenodd);
int cv_in_path(canvas_t *c, double x, double y, int evenodd);
void cv_fill_rect(canvas_t *c, double x, double y, double w, double h);
void cv_stroke_rect(canvas_t *c, double x, double y, double w, double h);
void cv_clear_rect(canvas_t *c, double x, double y, double w, double h);

/* matn: x, y — textAlign/textBaseline bo'yicha; max_w <= 0 — chegarasiz */
void cv_text(canvas_t *c, const char *s, double x, double y, double max_w, int stroke);
double cv_measure(canvas_t *c, const char *s);

/* rasm: src — oddiy ARGB (sw x sh piksel). s* — manba to'rtburchagi (piksel), d* — CSS px. */
void cv_draw_image(canvas_t *c, const uint32_t *src, int sw, int sh, double sx, double sy, double sww, double shh,
                   double dx, double dy, double dw, double dh);
/* RGBA baytlar (w*h*4), CSS piksel to'rida */
void cv_get_image(const canvas_t *c, int x, int y, int w, int h, uint8_t *out);
void cv_put_image(canvas_t *c, const uint8_t *rgba, int w, int h, int dx, int dy);

#endif
