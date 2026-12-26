/* Nur OS — WOFF2 → TTF/OTF (malloc). Xato yoki qo'llanmaydigan fayl (shrift to'plami) — NULL. */
#ifndef NUR_WOFF2_H
#define NUR_WOFF2_H

#include <stddef.h>

unsigned char *woff2_decode(const unsigned char *in, size_t len, size_t *out_len);

#endif
