/* Nur OS — ilova paketi formati (.nurpkg).
 *
 *   "NURPKG01"                       8 bayt, sehrli so'z
 *   u32 manifest_len, manifest       matn: "kalit=qiymat" qatorlari
 *   u32 app_len, app                 ilovaning bajariladigan fayli (statik ELF)
 *   u32 sig_len, sig                 ECDSA P-256 imzosi (DER) — yuqoridagi hamma baytlarning SHA-256'i ustidan
 *   u32 pub_len, pub                 muallifning ochiq kaliti (SubjectPublicKeyInfo, DER)
 *
 * Sonlar little-endian. Imzo paket butunligini va muallifni tasdiqlaydi: ilovani yangilashda
 * yangi versiya xuddi shu kalit bilan imzolangan bo'lishi shart (Android'dagi kabi).
 *
 * Manifest:
 *   id=uz.nur.valyuta          (kichik lotin harflari, raqamlar, '.', '_'; kamida bitta nuqta)
 *   name=Valyuta
 *   version=1.0
 *   version_code=1
 *   arch=x86_64 | arm64
 *   permissions=internet       (ixtiyoriy; vergul bilan)
 *   color1=#2fbf71  color2=#128a5a  icon_text=$
 *   description=...            (ixtiyoriy)
 */
#ifndef NUR_PKGFMT_H
#define NUR_PKGFMT_H

#include <stddef.h>
#include <stdint.h>

#define PKG_MAGIC "NURPKG01"
#define PKG_MAX_SIZE (64u << 20)

typedef struct {
    char id[64];
    char name[48];
    char version[24];
    int version_code;
    char arch[16];
    unsigned perms;
    uint32_t c1, c2;
    char icon_text[16];
    char description[160];
} manifest_t;

typedef struct {
    unsigned char *data;  /* butun fayl */
    size_t len;
    const char *manifest;
    size_t manifest_len;
    const unsigned char *app, *sig, *pub;
    size_t app_len, sig_len, pub_len;
    size_t signed_len;    /* imzolangan qism uzunligi */
} pkgfile_t;

/* Joriy tizim arxitekturasi nomi ("x86_64" yoki "arm64"). */
const char *pkg_host_arch(void);

int manifest_parse(const char *text, size_t len, manifest_t *m, char *err, int err_len);
/* Manifestni fayl sifatida yozish uchun matnga aylantiradi. */
int manifest_format(const manifest_t *m, char *buf, int len);

int pkg_read(const char *path, pkgfile_t *p, char *err, int err_len);
int pkg_verify(const pkgfile_t *p, char *err, int err_len);
void pkg_free(pkgfile_t *p);

/* Ochiq kalitning qisqa barmoq izi (SHA-256 ning boshlanishi, hex). */
void pkg_fingerprint(const unsigned char *pub, size_t pub_len, char *out, int out_len);

/* To'liq barmoq izi: ochiq kalit (DER) SHA-256'i, 64 ta hex belgi. */
void pkg_fingerprint_full(const unsigned char *pub, size_t pub_len, char out[65]);

/* Ishonchli mualliflar ro'yxati: /system/etc/pkg/trusted (NUR_PKG_TRUSTED bilan almashtirish mumkin).
 * Qator: "<64 hex barmoq izi> <muallif nomi>". Topilsa 1 va name ga nom yoziladi. */
#define PKG_TRUSTED_FILE "/system/etc/pkg/trusted"
int pkg_trusted_hex(const char *fp_hex, char *name, int name_len);
int pkg_trusted(const unsigned char *pub, size_t pub_len, char *name, int name_len);

/* Ishonchli omborlar: /system/etc/pkg/repos (NUR_PKG_REPOS), format trusted bilan bir xil. */
#define PKG_REPOS_FILE "/system/etc/pkg/repos"
int pkg_repo_trusted_hex(const char *fp_hex, char *name, int name_len);

/* Ombor indeksi imzosi (index.txt.sig):
 *   NURSIG1\n<ochiq kalit DER, hex>\n<ECDSA imzo DER, hex>\n — index.txt baytlari SHA-256'i ustidan.
 * Kalit ishonchli omborlar ro'yxatida bo'lishi, indeksda "#expires=<unix vaqt>" bo'lishi va muddati
 * o'tmagan bo'lishi shart (eski indeksni qayta yuborib yangilanishlarni yashirishga qarshi).
 * 0 — to'g'ri; name — ombor nomi. */
int pkg_index_verify(const char *idx, size_t len, const char *sig, size_t sig_len, long long now, char *name,
                     int name_len, char *err, int err_len);
/* Kompyuterda: index.txt.sig yozadi. */
int pkg_index_sign(const char *index_path, const char *key_pem, char *err, int err_len);

/* Faylning SHA-256 xeshi (hex). 0 — muvaffaqiyat. */
int pkg_file_sha256(const char *path, char out[65]);

/* Paket yasash (kompyuterda, nurpkg vositasi): key_pem — maxfiy kalit fayli. */
int pkg_write(const char *path, const char *manifest, size_t manifest_len, const unsigned char *app, size_t app_len,
              const char *key_pem, char *err, int err_len);
/* Maxfiy kalit faylidan ochiq kalit barmoq izi. */
int pkg_pubkey_fingerprint(const char *key_pem, char out[65], char *err, int err_len);
/* Yangi ECDSA P-256 kalit juftligi (PEM). */
int pkg_keygen(const char *key_pem, char *err, int err_len);

#endif
