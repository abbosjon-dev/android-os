/* Nur OS — doimiy sozlamalar (/data/system/settings.conf, "kalit=qiymat"). */
#ifndef NUR_PREFS_H
#define NUR_PREFS_H

/* Ma'lumotlar papkasi: NUR_DATA muhit o'zgaruvchisi yoki /data. */
const char *data_dir(void);
/* data_dir() ichida yo'l yasaydi, kerakli papkalarni yaratadi. */
void data_path(char *buf, int len, const char *rel);
void mkdirs(const char *path);
/* Umumiy xotira: $NUR_MEDIA (ilova jarayonida) yoki data_dir()/media. */
void media_dir(char *buf, int len);
/* Ilovaning shaxsiy papkasidagi yo'l: $NUR_APP_DATA/<rel> (sandbox'da /data/app/<id>),
 * aks holda data_dir()/app/<id>/<rel>. Kerakli papkalarni yaratadi. */
void app_data_path(const char *app_id, char *buf, int len, const char *rel);

void prefs_load(void);
int prefs_get_int(const char *key, int def);
/* "sec_" bilan boshlanuvchi sozlamalarni faqat PERM_SYSTEM ilovasi (Sozlamalar) o'zgartira oladi. */
#define PREF_SECURE_PREFIX "sec_"
#define PREF_UNKNOWN_SOURCES "sec_unknown_sources"
#define PREF_AUTO_UPDATE "sec_auto_update"     /* yangilanishlarni fonda o'rnatish (standart: yoqilgan) */
#define PREF_LOCK_PIN "sec_lock_pin"           /* PIN o'rnatilganmi (faqat ko'rsatish uchun; shell yozadi) */
#define PREF_SCREEN_TIMEOUT "screen_timeout"   /* ekranni o'chirish, soniya (0 — hech qachon) */
#define SCREEN_TIMEOUT_DEFAULT 300
#define PREF_VOLUME "volume"                   /* umumiy ovoz balandligi, 0..100 */
#define VOLUME_DEFAULT 70
#define PREF_SOUNDS "sounds"                   /* bildirishnoma ovozi (1/0) */
void prefs_set_int(const char *key, int value);
/* Faqat xotirada o'zgartirish (diskka yozmaydi). */
void prefs_set_local(const char *key, int value);

/* Faylni xavfsiz yozish: vaqtinchalik fayl + fsync + rename. 0 — muvaffaqiyat. */
int write_file_atomic(const char *path, const char *data, int len);

#endif
