/* Nur OS — ilovalar ombori (Do'kon va yangilanishlarni tekshirish uchun umumiy kod).
 *
 * Ombor: <url>/<arch>/index.txt + index.txt.sig (nurpkg index yaratadi va imzolaydi) va .nurpkg fayllar.
 * Manzil: /data/system/store_url, bo'lmasa /system/etc/store_url.
 * Indeks qatori: id|nomi|versiya|versiya_kodi|fayl|hajm|ruxsatlar|rang1|rang2|belgi|tavsif|sha256|muallif_kaliti
 */
#ifndef NUR_REPO_H
#define NUR_REPO_H

#include <stdint.h>

#define REPO_MAX 32

typedef struct {
    char id[64], name[48], version[24], file[96], perms[32], icon_text[16], desc[160];
    char sha256[65], signer[65];
    char developer[96];   /* ishonchli ro'yxatdagi nomi; bo'sh — noma'lum muallif */
    int vcode;
    long size;
    uint32_t c1, c2;
} repo_item_t;

void repo_url(char *out, int len);
/* <url>/<arch>/<name> */
void repo_file_url(const char *name, char *out, int len);
int repo_parse(const char *body, repo_item_t *items, int max);
/* index.txt ni index.txt.sig bilan tekshiradi (ishonchli ombor kaliti, muddat). 0 — to'g'ri. */
int repo_verify(const char *idx, const char *sig, char *name, int name_len, char *err, int err_len);
/* O'rnatilganlardan nechtasining yangi versiyasi bor. */
int repo_updates(const repo_item_t *items, int n);

#endif
