/* Nur OS — doimiy sozlamalar (/data/system/settings.conf, "kalit=qiymat"). */
#ifndef NUR_PREFS_H
#define NUR_PREFS_H

/* Ma'lumotlar papkasi: NUR_DATA muhit o'zgaruvchisi yoki /data. */
const char *data_dir(void);
/* data_dir() ichida yo'l yasaydi, kerakli papkalarni yaratadi. */
void data_path(char *buf, int len, const char *rel);
void mkdirs(const char *path);

void prefs_load(void);
int prefs_get_int(const char *key, int def);
void prefs_set_int(const char *key, int value);
/* Faqat xotirada o'zgartirish (diskka yozmaydi). */
void prefs_set_local(const char *key, int value);

/* Faylni xavfsiz yozish: vaqtinchalik fayl + fsync + rename. 0 — muvaffaqiyat. */
int write_file_atomic(const char *path, const char *data, int len);

#endif
