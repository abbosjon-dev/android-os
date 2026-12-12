/* Nur OS — ilova resurslari (paket ichidagi rasmlar va boshqa fayllar).
 *
 * Paketga resurslar `nurpkg build ... <arch> <res_papka>` bilan qo'shiladi va o'rnatilganda
 * /data/pkg/<id>/res/ ga yoziladi (faqat o'qish uchun). Ilova ularni nomi bo'yicha oladi:
 *
 *   int w, h;
 *   uint32_t *px = res_image("flags/usd.png", 0, &w, &h);   // 0xAARRGGBB, free() bilan bo'shatiladi
 *   gfx_blit(s, x, y, w, h, px, w);
 *
 * Qobiq "icon.png" resursini bosh ekrandagi ikonka sifatida ishlatadi.
 * Kompyuterda sinash uchun papkani NUR_APP_RES muhit o'zgaruvchisi bilan berish mumkin.
 */
#ifndef NUR_RES_H
#define NUR_RES_H

#include <stddef.h>
#include <stdint.h>

/* Resurslar papkasi (NULL — resurslar yo'q). */
const char *res_dir(void);
/* Faylni to'liq o'qiydi (malloc, oxirida qo'shimcha NUL). Topilmasa NULL. */
unsigned char *res_load(const char *name, size_t *len);
/* Rasm (PNG/JPEG/GIF/BMP). max_w > 0 bo'lsa kengligi shundan oshmaydi. Topilmasa NULL. */
uint32_t *res_image(const char *name, int max_w, int *w, int *h);

#endif
