/* Nur OS — foydalanuvchi bergan ruxsatlar (/data/system/permissions.conf).
 *
 * Fayl qatorlari: "<ilova-id> <ruxsat> <0|1>", masalan "weather internet 1".
 * Faqat shell (root) yozadi; ilovalar o'qishi mumkin (Sozlamalar ko'rsatishi uchun).
 */
#ifndef NUR_PERMS_H
#define NUR_PERMS_H

/* 1 — ruxsat berilgan, 0 — rad etilgan, -1 — hali so'ralmagan. */
int perm_get(const char *app_id, unsigned perm);
int perm_set(const char *app_id, unsigned perm, int granted);
/* Ilova o'chirilganda — uning barcha yozuvlarini o'chiradi. */
int perm_forget(const char *app_id);

/* Ruxsat nomi ("internet") va matni ("Internet"). */
const char *perm_name(unsigned perm);
const char *perm_title(unsigned perm);
/* "internet,..." qatoridan bitlar. Noma'lum nom bo'lsa -1. */
int perm_parse_list(const char *list, unsigned *out);

#endif
