/* Nur OS — ilova jarayonlarini cheklash (sandbox). */
#ifndef NUR_SANDBOX_H
#define NUR_SANDBOX_H

#define SANDBOX_UID_BASE 10000

/* Ilova ruxsatlari (app_t.perms). */
enum {
    PERM_INTERNET = 1 << 0,  /* tarmoqqa chiqish */
    PERM_SYSTEM   = 1 << 1,  /* qayta yuklash / o'chirish */
};

/* fork() dan keyin, exec'dan oldin (bola jarayonda) chaqiriladi. 0 — muvaffaqiyat. */
int sandbox_enter(const char *app_id, int app_index, unsigned perms);
/* Ilovaning uid raqami. */
int sandbox_uid(int app_index);
/* /data/app/<id> */
void sandbox_app_dir(const char *app_id, char *buf, int len);
/* Eski joylashuvdagi ma'lumotlarni ko'chirish (shell ishga tushganda). */
void sandbox_migrate(void);

#endif
