/* Nur OS — SVG rasmlarini chizish (canvas rasterizatori orqali).
 *
 * Qo'llanadi: svg (ichma-ich ham), g, rect (rx/ry), circle, ellipse, line, polyline, polygon,
 * path (barcha buyruqlar, yoylar ham), text/tspan, use/symbol, defs, linearGradient,
 * radialGradient (objectBoundingBox va userSpaceOnUse, gradientTransform). Uslub: taqdimot
 * atributlari, style="", <style> ichidagi oddiy qoidalar (teg, .class, #id, vergul bilan);
 * fill, stroke, stroke-width, uchlar va ulanishlar, opacity, fill/stroke-opacity, fill-rule,
 * transform, display/visibility, currentColor, font-size/weight, text-anchor.
 * Qo'llanmaydi: filter, mask, clipPath, pattern, marker, stroke-dasharray, <image>. */
#ifndef NUR_SVG_H
#define NUR_SVG_H

#include <stddef.h>
#include <stdint.h>

/* Ma'lumot SVG hujjatimi (boshida <svg yoki <?xml … <svg). */
int svg_is(const unsigned char *data, size_t len);

/* SVG ni piksellarga chizadi (malloc, 0xAARRGGBB oddiy alfa). scale — CSS px dan pikselga;
 * max_w/max_px — chegaralar (0 — yo'q); color — currentColor. iw/ih — tabiiy o'lcham (CSS px). */
uint32_t *svg_render(const char *src, size_t len, float scale, int max_w, int max_px, uint32_t color, int *w, int *h,
                     int *iw, int *ih);

#endif
