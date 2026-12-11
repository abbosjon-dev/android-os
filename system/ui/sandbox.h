/* Nur OS — ilova jarayonlarini cheklash (sandbox). */
#ifndef NUR_SANDBOX_H
#define NUR_SANDBOX_H

#define SANDBOX_UID_BASE 10000

/* Ilova ruxsatlari (app_t.perms). */
enum {
    PERM_INTERNET = 1 << 0,  /* tarmoqqa chiqish */
    PERM_SYSTEM   = 1 << 1,  /* tizim: qayta yuklash, o'chirish, ruxsatlarni boshqarish (faqat ichki ilovalar) */
    PERM_INSTALL  = 1 << 2,  /* ilova o'rnatish (faqat ichki ilovalar: Do'kon) */
};
/* Foydalanuvchidan so'raladigan ("xavfli") ruxsatlar; qolganlari faqat ichki ilovalarga beriladi. */
#define PERM_USER_MASK PERM_INTERNET
#define INSTALLED_UID_BASE 10100

/* fork() dan keyin, exec'dan oldin (bola jarayonda) chaqiriladi. 0 — muvaffaqiyat. */
int sandbox_enter(const char *app_id, int uid, unsigned perms);
/* Ichki ilovaning uid raqami (tartib raqami bo'yicha). */
int sandbox_uid(int app_index);
/* /data/app/<id> */
void sandbox_app_dir(const char *app_id, char *buf, int len);
/* Eski joylashuvdagi ma'lumotlarni ko'chirish (shell ishga tushganda). */
void sandbox_migrate(void);

#endif
