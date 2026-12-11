/* Nur OS — o'rnatilgan ilovalar ro'yxati (/data/pkg/<id>/), shell, Sozlamalar va Do'kon uchun. */
#ifndef NUR_PKGDB_H
#define NUR_PKGDB_H

#include "ui.h"

#define PKGDB_MAX 32

typedef struct {
    app_t app;            /* shell uchun app_t (icon NULL, icon_text bilan) */
    char id[64], name[48], version[24], icon_text[16], description[160];
    char exec[320];
    int version_code;
} pkg_app_t;

/* O'rnatilgan ilovalarni o'qiydi (id bo'yicha tartiblangan). Soni. */
int pkgdb_load(pkg_app_t *out, int max);
/* Bitta ilovaning versiya kodi (o'rnatilmagan bo'lsa -1). */
int pkgdb_version(const char *id);
/* /data/pkg o'zgarganini aniqlash uchun belgi (o'zgarish vaqti, nanosoniya). */
long long pkgdb_stamp(void);

#endif
