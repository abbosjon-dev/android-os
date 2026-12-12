/* Nur OS — ilova paketi formati (.nurpkg): o'qish, tekshirish, yozish. */
#define _GNU_SOURCE
#include "pkgfmt.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <sys/stat.h>

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/ecp.h>
#include <mbedtls/entropy.h>
#include <mbedtls/pk.h>
#include <mbedtls/sha256.h>
#include <psa/crypto.h>

#define ERR(...) (snprintf(err, (size_t)err_len, __VA_ARGS__), -1)

const char *pkg_host_arch(void) {
#if defined(__x86_64__)
    return "x86_64";
#elif defined(__aarch64__)
    return "arm64";
#else
    return "unknown";
#endif
}

/* ---------- Manifest ---------- */

static int valid_id(const char *id) {
    size_t n = strlen(id);
    if (n < 3 || n > 63 || !strchr(id, '.')) return 0;
    if (!islower((unsigned char)id[0])) return 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)id[i];
        if (!(islower(c) || isdigit(c) || c == '.' || c == '_')) return 0;
        if (c == '.' && (i == n - 1 || id[i + 1] == '.')) return 0;
    }
    return 1;
}

static int parse_color(const char *v, uint32_t *out) {
    unsigned r, g, b;
    if (sscanf(v, "#%02x%02x%02x", &r, &g, &b) != 3) return -1;
    *out = 0xFF000000u | (r << 16) | (g << 8) | b;
    return 0;
}

/* perms.c bilan bir xil nomlar (pkg vositasi UI kutubxonasisiz ham ishlashi uchun shu yerda). */
static int parse_perms(const char *v, unsigned *out) {
    *out = 0;
    char buf[128];
    snprintf(buf, sizeof(buf), "%s", v);
    for (char *save = NULL, *t = strtok_r(buf, ", \t", &save); t; t = strtok_r(NULL, ", \t", &save)) {
        if (!strcmp(t, "internet")) *out |= 1u << 0;
        else return -1; /* "system", "install" — faqat ichki ilovalar uchun */
    }
    return 0;
}

int manifest_parse(const char *text, size_t len, manifest_t *m, char *err, int err_len) {
    memset(m, 0, sizeof(*m));
    m->c1 = 0xFF5A8CFF;
    m->c2 = 0xFF3A5CD0;
    m->version_code = -1;
    if (len > 8192) return ERR("manifest juda katta");
    char *buf = strndup(text, len);
    if (!buf) return ERR("xotira yetmadi");
    int rc = 0;
    for (char *save = NULL, *line = strtok_r(buf, "\n", &save); line && !rc; line = strtok_r(NULL, "\n", &save)) {
        line[strcspn(line, "\r")] = 0;
        if (!*line || *line == '#') continue;
        char *eq = strchr(line, '=');
        if (!eq) { rc = ERR("manifest: noto'g'ri qator: %.40s", line); break; }
        *eq = 0;
        const char *k = line, *v = eq + 1;
        if (!strcmp(k, "id")) snprintf(m->id, sizeof(m->id), "%s", v);
        else if (!strcmp(k, "name")) snprintf(m->name, sizeof(m->name), "%s", v);
        else if (!strcmp(k, "version")) snprintf(m->version, sizeof(m->version), "%s", v);
        else if (!strcmp(k, "version_code")) m->version_code = atoi(v);
        else if (!strcmp(k, "arch")) snprintf(m->arch, sizeof(m->arch), "%s", v);
        else if (!strcmp(k, "icon_text")) snprintf(m->icon_text, sizeof(m->icon_text), "%s", v);
        else if (!strcmp(k, "description")) snprintf(m->description, sizeof(m->description), "%s", v);
        else if (!strcmp(k, "permissions")) {
            if (parse_perms(v, &m->perms) < 0) rc = ERR("ruxsat qabul qilinmaydi: %.40s", v);
        } else if (!strcmp(k, "color1") || !strcmp(k, "color2")) {
            if (parse_color(v, k[5] == '1' ? &m->c1 : &m->c2) < 0) rc = ERR("rang noto'g'ri: %s", v);
        }
        /* noma'lum kalitlar — kelajakdagi versiyalar uchun e'tiborsiz qoldiriladi */
    }
    free(buf);
    if (rc) return rc;
    if (!valid_id(m->id)) return ERR("ilova id noto'g'ri: \"%s\" (masalan: uz.muallif.ilova)", m->id);
    if (!m->name[0]) return ERR("manifest: name yo'q");
    if (!m->version[0] || m->version_code < 0) return ERR("manifest: version / version_code yo'q");
    if (!m->arch[0]) return ERR("manifest: arch yo'q");
    return 0;
}

int manifest_format(const manifest_t *m, char *buf, int len) {
    char perms[64] = "";
    if (m->perms & 1u) snprintf(perms, sizeof(perms), "internet");
    return snprintf(buf, (size_t)len,
                    "id=%s\nname=%s\nversion=%s\nversion_code=%d\narch=%s\npermissions=%s\n"
                    "color1=#%06x\ncolor2=#%06x\nicon_text=%s\ndescription=%s\n",
                    m->id, m->name, m->version, m->version_code, m->arch, perms, m->c1 & 0xFFFFFF,
                    m->c2 & 0xFFFFFF, m->icon_text, m->description);
}

/* ---------- Fayl ---------- */

static uint32_t rd32(const unsigned char *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void wr32(unsigned char *p, uint32_t v) {
    p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); p[2] = (unsigned char)(v >> 16); p[3] = (unsigned char)(v >> 24);
}

void pkg_free(pkgfile_t *p) {
    free(p->data);
    memset(p, 0, sizeof(*p));
}

int pkg_read(const char *path, pkgfile_t *p, char *err, int err_len) {
    memset(p, 0, sizeof(*p));
    FILE *f = fopen(path, "rb");
    if (!f) return ERR("faylni ochib bo'lmadi: %s", strerror(errno));
    struct stat st;
    if (fstat(fileno(f), &st) < 0 || st.st_size < 24 || (size_t)st.st_size > PKG_MAX_SIZE) {
        fclose(f);
        return ERR("paket hajmi noto'g'ri");
    }
    p->len = (size_t)st.st_size;
    p->data = malloc(p->len + 1);
    if (!p->data || fread(p->data, 1, p->len, f) != p->len) {
        fclose(f);
        pkg_free(p);
        return ERR("faylni o'qib bo'lmadi");
    }
    fclose(f);
    p->data[p->len] = 0;
    int v2 = memcmp(p->data, PKG_MAGIC2, 8) == 0;
    if (!v2 && memcmp(p->data, PKG_MAGIC, 8) != 0) { pkg_free(p); return ERR("bu Nur OS paketi emas"); }
    int nparts = v2 ? 5 : 4;
    size_t off = 8;
    const unsigned char *parts[5];
    size_t lens[5];
    for (int i = 0; i < nparts; i++) {
        if (off + 4 > p->len) { pkg_free(p); return ERR("paket buzilgan (qisqa)"); }
        size_t n = rd32(p->data + off);
        off += 4;
        if (n > p->len - off) { pkg_free(p); return ERR("paket buzilgan (o'lcham)"); }
        parts[i] = p->data + off;
        lens[i] = n;
        off += n;
        if (i == nparts - 3) p->signed_len = off;
    }
    if (off != p->len) { pkg_free(p); return ERR("paket buzilgan (ortiqcha ma'lumot)"); }
    int k = 0;
    p->manifest = (const char *)parts[k];
    p->manifest_len = lens[k++];
    p->app = parts[k];
    p->app_len = lens[k++];
    p->res = NULL;
    p->res_len = 0;
    if (v2) { p->res = parts[k]; p->res_len = lens[k++]; }
    p->sig = parts[k];
    p->sig_len = lens[k++];
    p->pub = parts[k];
    p->pub_len = lens[k];
    if (p->res_len && pkg_res_check(p->res, p->res_len, err, err_len) < 0) { pkg_free(p); return -1; }
    if (!p->app_len) { pkg_free(p); return ERR("paketda ilova fayli yo'q"); }
    return 0;
}

int pkg_verify(const pkgfile_t *p, char *err, int err_len) {
    psa_crypto_init();
    unsigned char hash[32];
    if (mbedtls_sha256(p->data, p->signed_len, hash, 0) != 0) return ERR("SHA-256 xatosi");
    mbedtls_pk_context pk;
    mbedtls_pk_init(&pk);
    int rc = mbedtls_pk_parse_public_key(&pk, p->pub, p->pub_len);
    if (rc == 0 && !mbedtls_pk_can_do(&pk, MBEDTLS_PK_ECDSA)) rc = -1;
    if (rc != 0) { mbedtls_pk_free(&pk); return ERR("muallif kaliti noto'g'ri"); }
    rc = mbedtls_pk_verify(&pk, MBEDTLS_MD_SHA256, hash, sizeof(hash), p->sig, p->sig_len);
    mbedtls_pk_free(&pk);
    if (rc != 0) return ERR("imzo noto'g'ri: paket o'zgartirilgan yoki buzilgan");
    return 0;
}

void pkg_fingerprint(const unsigned char *pub, size_t pub_len, char *out, int out_len) {
    unsigned char h[32];
    mbedtls_sha256(pub, pub_len, h, 0);
    int o = 0;
    for (int i = 0; i < 8 && o + 3 < out_len; i++) o += snprintf(out + o, (size_t)(out_len - o), "%s%02x", i ? ":" : "", h[i]);
}

static void to_hex(const unsigned char *h, int n, char *out) {
    static const char d[] = "0123456789abcdef";
    for (int i = 0; i < n; i++) { out[2 * i] = d[h[i] >> 4]; out[2 * i + 1] = d[h[i] & 15]; }
    out[2 * n] = 0;
}

void pkg_fingerprint_full(const unsigned char *pub, size_t pub_len, char out[65]) {
    unsigned char h[32];
    mbedtls_sha256(pub, pub_len, h, 0);
    to_hex(h, 32, out);
}

static int list_lookup(const char *path, const char *fp_hex, char *name, int name_len, const char *dflt) {
    if (strlen(fp_hex) != 64) return 0;
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char line[256];
    int found = 0;
    while (!found && fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (line[0] == '#' || strlen(line) < 64) continue;
        if (strncasecmp(line, fp_hex, 64) || (line[64] && line[64] != ' ')) continue;
        found = 1;
        if (name) snprintf(name, (size_t)name_len, "%s", line[64] ? line + 65 : dflt);
    }
    fclose(f);
    return found;
}

int pkg_trusted_hex(const char *fp_hex, char *name, int name_len) {
    const char *path = getenv("NUR_PKG_TRUSTED") ? getenv("NUR_PKG_TRUSTED") : PKG_TRUSTED_FILE;
    return list_lookup(path, fp_hex, name, name_len, "Ishonchli muallif");
}

int pkg_repo_trusted_hex(const char *fp_hex, char *name, int name_len) {
    const char *path = getenv("NUR_PKG_REPOS") ? getenv("NUR_PKG_REPOS") : PKG_REPOS_FILE;
    return list_lookup(path, fp_hex, name, name_len, "Ishonchli ombor");
}

/* ---------- Ombor indeksi imzosi ---------- */
static int unhex(const char *s, size_t n, unsigned char *out, size_t max) {
    if (n % 2 || n / 2 > max) return -1;
    for (size_t i = 0; i < n; i += 2) {
        int hi = isxdigit((unsigned char)s[i]) ? (isdigit((unsigned char)s[i]) ? s[i] - '0' : (tolower(s[i]) - 'a' + 10)) : -1;
        int lo = isxdigit((unsigned char)s[i + 1]) ? (isdigit((unsigned char)s[i + 1]) ? s[i + 1] - '0' : (tolower(s[i + 1]) - 'a' + 10)) : -1;
        if (hi < 0 || lo < 0) return -1;
        out[i / 2] = (unsigned char)(hi * 16 + lo);
    }
    return (int)(n / 2);
}

/* Matndan "#expires=<unix>" qiymati (yo'q bo'lsa 0). */
static long long index_expires(const char *idx, size_t len) {
    const char *k = "#expires=";
    size_t kl = strlen(k);
    for (size_t i = 0; i + kl < len; i++) {
        if ((i == 0 || idx[i - 1] == '\n') && !strncmp(idx + i, k, kl)) return atoll(idx + i + kl);
    }
    return 0;
}

int pkg_index_verify(const char *idx, size_t len, const char *sig, size_t sig_len, long long now, char *name,
                     int name_len, char *err, int err_len) {
    if (!sig || sig_len < 8 || strncmp(sig, "NURSIG1\n", 8)) return ERR("ombor imzosi yo'q");
    const char *p = sig + 8, *e = sig + sig_len;
    const char *nl = memchr(p, '\n', (size_t)(e - p));
    if (!nl) return ERR("ombor imzosi buzilgan");
    unsigned char pub[256], sg[MBEDTLS_PK_SIGNATURE_MAX_SIZE];
    int pl = unhex(p, (size_t)(nl - p), pub, sizeof(pub));
    p = nl + 1;
    nl = memchr(p, '\n', (size_t)(e - p));
    int sl = nl ? unhex(p, (size_t)(nl - p), sg, sizeof(sg)) : -1;
    if (pl <= 0 || sl <= 0) return ERR("ombor imzosi buzilgan");
    char fp[65];
    pkg_fingerprint_full(pub, (size_t)pl, fp);
    if (!pkg_repo_trusted_hex(fp, name, name_len)) return ERR("ombor kaliti ishonchli emas");
    psa_crypto_init();
    unsigned char hash[32];
    mbedtls_sha256((const unsigned char *)idx, len, hash, 0);
    mbedtls_pk_context pk;
    mbedtls_pk_init(&pk);
    int rc = mbedtls_pk_parse_public_key(&pk, pub, (size_t)pl);
    if (rc == 0 && !mbedtls_pk_can_do(&pk, MBEDTLS_PK_ECDSA)) rc = -1;
    if (rc == 0) rc = mbedtls_pk_verify(&pk, MBEDTLS_MD_SHA256, hash, sizeof(hash), sg, (size_t)sl);
    mbedtls_pk_free(&pk);
    if (rc != 0) return ERR("ombor indeksi imzosi noto'g'ri");
    long long exp = index_expires(idx, len);
    if (!exp) return ERR("ombor indeksida muddat yo'q");
    if (now > exp) return ERR("ombor indeksi eskirgan");
    return 0;
}

int pkg_trusted(const unsigned char *pub, size_t pub_len, char *name, int name_len) {
    char hex[65];
    pkg_fingerprint_full(pub, pub_len, hex);
    return pkg_trusted_hex(hex, name, name_len);
}

int pkg_file_sha256(const char *path, char out[65]) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    mbedtls_sha256_context c;
    mbedtls_sha256_init(&c);
    mbedtls_sha256_starts(&c, 0);
    unsigned char buf[16384], h[32];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) mbedtls_sha256_update(&c, buf, n);
    int bad = ferror(f);
    fclose(f);
    mbedtls_sha256_finish(&c, h);
    mbedtls_sha256_free(&c);
    if (bad) return -1;
    to_hex(h, 32, out);
    return 0;
}

/* ---------- Yasash va imzolash ---------- */

typedef struct {
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context drbg;
} rng_t;

static int rng_init(rng_t *r) {
    psa_crypto_init();
    mbedtls_entropy_init(&r->entropy);
    mbedtls_ctr_drbg_init(&r->drbg);
    return mbedtls_ctr_drbg_seed(&r->drbg, mbedtls_entropy_func, &r->entropy, (const unsigned char *)"nurpkg", 6);
}

static void rng_free(rng_t *r) {
    mbedtls_ctr_drbg_free(&r->drbg);
    mbedtls_entropy_free(&r->entropy);
}

int pkg_keygen(const char *key_pem, char *err, int err_len) {
    rng_t r;
    if (rng_init(&r) != 0) return ERR("tasodifiy sonlar generatori ishlamadi");
    mbedtls_pk_context pk;
    mbedtls_pk_init(&pk);
    int rc = mbedtls_pk_setup(&pk, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY));
    if (!rc) rc = mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(pk), mbedtls_ctr_drbg_random, &r.drbg);
    unsigned char pem[1024];
    if (!rc) rc = mbedtls_pk_write_key_pem(&pk, pem, sizeof(pem));
    mbedtls_pk_free(&pk);
    rng_free(&r);
    if (rc) return ERR("kalit yaratilmadi (-0x%04x)", (unsigned)-rc);
    FILE *f = fopen(key_pem, "wx");
    if (!f) return ERR("%s: %s", key_pem, strerror(errno));
    fchmod(fileno(f), 0600);
    fputs((char *)pem, f);
    return fclose(f) == 0 ? 0 : ERR("kalitni yozib bo'lmadi");
}

int pkg_write(const char *path, const char *manifest, size_t manifest_len, const unsigned char *app, size_t app_len,
              const unsigned char *res, size_t res_len, const char *key_pem, char *err, int err_len) {
    if (res_len && pkg_res_check(res, res_len, err, err_len) < 0) return -1;
    manifest_t m;
    if (manifest_parse(manifest, manifest_len, &m, err, err_len) < 0) return -1;
    rng_t r;
    if (rng_init(&r) != 0) return ERR("tasodifiy sonlar generatori ishlamadi");
    mbedtls_pk_context pk;
    mbedtls_pk_init(&pk);
    int rc = mbedtls_pk_parse_keyfile(&pk, key_pem, NULL, mbedtls_ctr_drbg_random, &r.drbg);
    if (rc || !mbedtls_pk_can_do(&pk, MBEDTLS_PK_ECDSA)) {
        mbedtls_pk_free(&pk);
        rng_free(&r);
        return ERR("kalitni o'qib bo'lmadi: %s", key_pem);
    }
    size_t body_len = 8 + 4 + manifest_len + 4 + app_len + (res_len ? 4 + res_len : 0);
    unsigned char *buf = malloc(body_len + 4 + MBEDTLS_PK_SIGNATURE_MAX_SIZE + 4 + 256);
    if (!buf) { mbedtls_pk_free(&pk); rng_free(&r); return ERR("xotira yetmadi"); }
    size_t off = 0;
    memcpy(buf, res_len ? PKG_MAGIC2 : PKG_MAGIC, 8); off += 8;
    wr32(buf + off, (uint32_t)manifest_len); off += 4;
    memcpy(buf + off, manifest, manifest_len); off += manifest_len;
    wr32(buf + off, (uint32_t)app_len); off += 4;
    memcpy(buf + off, app, app_len); off += app_len;
    if (res_len) {
        wr32(buf + off, (uint32_t)res_len); off += 4;
        memcpy(buf + off, res, res_len); off += res_len;
    }

    unsigned char hash[32], sig[MBEDTLS_PK_SIGNATURE_MAX_SIZE], der[256];
    size_t sig_len = 0;
    mbedtls_sha256(buf, off, hash, 0);
    rc = mbedtls_pk_sign(&pk, MBEDTLS_MD_SHA256, hash, sizeof(hash), sig, sizeof(sig), &sig_len,
                         mbedtls_ctr_drbg_random, &r.drbg);
    int der_len = rc ? -1 : mbedtls_pk_write_pubkey_der(&pk, der, sizeof(der));
    mbedtls_pk_free(&pk);
    rng_free(&r);
    if (rc || der_len <= 0) { free(buf); return ERR("imzolab bo'lmadi"); }
    wr32(buf + off, (uint32_t)sig_len); off += 4;
    memcpy(buf + off, sig, sig_len); off += sig_len;
    wr32(buf + off, (uint32_t)der_len); off += 4;
    memcpy(buf + off, der + sizeof(der) - (size_t)der_len, (size_t)der_len); off += (size_t)der_len;

    FILE *f = fopen(path, "wb");
    int ok = f && fwrite(buf, 1, off, f) == off;
    if (f && fclose(f) != 0) ok = 0;
    free(buf);
    return ok ? 0 : ERR("%s: yozib bo'lmadi", path);
}

int pkg_index_sign(const char *index_path, const char *key_pem, char *err, int err_len) {
    FILE *f = fopen(index_path, "rb");
    if (!f) return ERR("%s: %s", index_path, strerror(errno));
    mbedtls_sha256_context c;
    mbedtls_sha256_init(&c);
    mbedtls_sha256_starts(&c, 0);
    unsigned char buf[16384], hash[32];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) mbedtls_sha256_update(&c, buf, n);
    fclose(f);
    mbedtls_sha256_finish(&c, hash);
    mbedtls_sha256_free(&c);
    rng_t r;
    if (rng_init(&r) != 0) return ERR("tasodifiy sonlar generatori ishlamadi");
    mbedtls_pk_context pk;
    mbedtls_pk_init(&pk);
    unsigned char sig[MBEDTLS_PK_SIGNATURE_MAX_SIZE], der[256];
    size_t sig_len = 0;
    int rc = mbedtls_pk_parse_keyfile(&pk, key_pem, NULL, mbedtls_ctr_drbg_random, &r.drbg);
    if (!rc && !mbedtls_pk_can_do(&pk, MBEDTLS_PK_ECDSA)) rc = -1;
    if (!rc) rc = mbedtls_pk_sign(&pk, MBEDTLS_MD_SHA256, hash, sizeof(hash), sig, sizeof(sig), &sig_len,
                                  mbedtls_ctr_drbg_random, &r.drbg);
    int dl = rc ? -1 : mbedtls_pk_write_pubkey_der(&pk, der, sizeof(der));
    mbedtls_pk_free(&pk);
    rng_free(&r);
    if (rc || dl <= 0) return ERR("indeksni imzolab bo'lmadi (%s)", key_pem);
    char path[1024], hx[2 * MBEDTLS_PK_SIGNATURE_MAX_SIZE + 1];
    snprintf(path, sizeof(path), "%s.sig", index_path);
    f = fopen(path, "w");
    if (!f) return ERR("%s: %s", path, strerror(errno));
    fputs("NURSIG1\n", f);
    to_hex(der + sizeof(der) - (size_t)dl, dl, hx);
    fprintf(f, "%s\n", hx);
    to_hex(sig, (int)sig_len, hx);
    fprintf(f, "%s\n", hx);
    return fclose(f) == 0 ? 0 : ERR("%s: yozib bo'lmadi", path);
}

int pkg_pubkey_fingerprint(const char *key_pem, char out[65], char *err, int err_len) {
    rng_t r;
    if (rng_init(&r) != 0) return ERR("tasodifiy sonlar generatori ishlamadi");
    mbedtls_pk_context pk;
    mbedtls_pk_init(&pk);
    unsigned char der[256];
    int rc = mbedtls_pk_parse_keyfile(&pk, key_pem, NULL, mbedtls_ctr_drbg_random, &r.drbg);
    int n = rc ? -1 : mbedtls_pk_write_pubkey_der(&pk, der, sizeof(der));
    mbedtls_pk_free(&pk);
    rng_free(&r);
    if (n <= 0) return ERR("kalitni o'qib bo'lmadi: %s", key_pem);
    pkg_fingerprint_full(der + sizeof(der) - (size_t)n, (size_t)n, out);
    return 0;
}

/* ---------- Resurslar ---------- */
static unsigned rd16(const unsigned char *p) { return p[0] | (unsigned)p[1] << 8; }

int pkg_res_name_ok(const char *name, int len) {
    if (len <= 0 || len > PKG_RES_NAME_MAX || name[0] == '/' || name[len - 1] == '/') return 0;
    for (int i = 0; i < len; i++) {
        char c = name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.' || c == '/'))
            return 0;
        if (c == '/' && name[i + 1] == '/') return 0;
        /* har bir bo'lak "." yoki ".." bo'lmasin va nuqta bilan boshlanmasin */
        if ((i == 0 || name[i - 1] == '/') && c == '.') return 0;
    }
    return 1;
}

int pkg_res_next(const unsigned char *res, size_t len, size_t *off, const char **name, int *name_len,
                 const unsigned char **data, size_t *data_len) {
    if (*off == 0) {
        if (len < 8 || memcmp(res, "NRES", 4) != 0) return -1;
        *off = 8;
    }
    if (*off == len) return 0;
    if (len - *off < 2) return -1;
    unsigned nl = rd16(res + *off);
    *off += 2;
    if (nl == 0 || nl > len - *off) return -1;
    *name = (const char *)res + *off;
    *name_len = (int)nl;
    *off += nl;
    if (len - *off < 4) return -1;
    size_t dl = rd32(res + *off);
    *off += 4;
    if (dl > len - *off) return -1;
    *data = res + *off;
    *data_len = dl;
    *off += dl;
    return 1;
}

int pkg_res_check(const unsigned char *res, size_t len, char *err, int err_len) {
    if (len > PKG_RES_MAX_SIZE + 65536) return ERR("resurslar juda katta");
    if (len < 8 || memcmp(res, "NRES", 4) != 0) return ERR("resurslar arxivi buzilgan");
    size_t count = rd32(res + 4), off = 0, total = 0;
    if (count > PKG_RES_MAX_FILES) return ERR("resurs fayllari juda ko'p");
    const char *name;
    int nl, n = 0;
    const unsigned char *data;
    size_t dl;
    int r;
    while ((r = pkg_res_next(res, len, &off, &name, &nl, &data, &dl)) == 1) {
        if (!pkg_res_name_ok(name, nl)) return ERR("resurs nomi noto'g'ri: %.*s", nl > 40 ? 40 : nl, name);
        total += dl;
        if (++n > PKG_RES_MAX_FILES || total > PKG_RES_MAX_SIZE) return ERR("resurslar juda katta");
        /* bir xil nom ikki marta bo'lmasin (fayl va shu nomdagi papka ham) */
        size_t o2 = 0;
        const char *n2;
        int l2;
        const unsigned char *d2;
        size_t s2;
        for (int j = 0; j < n - 1 && pkg_res_next(res, len, &o2, &n2, &l2, &d2, &s2) == 1; j++) {
            int m = l2 < nl ? l2 : nl;
            if (!memcmp(n2, name, (size_t)m) &&
                (l2 == nl || (l2 > nl && n2[nl] == '/') || (nl > l2 && name[l2] == '/')))
                return ERR("resurs nomi takrorlangan: %.*s", nl > 40 ? 40 : nl, name);
        }
    }
    if (r < 0) return ERR("resurslar arxivi buzilgan");
    if ((size_t)n != count) return ERR("resurslar soni mos emas");
    return n;
}

typedef struct { unsigned char *buf; size_t len, cap; int count; } rbuf_t;

static int rb_put(rbuf_t *b, const void *p, size_t n) {
    if (b->len + n > b->cap) {
        size_t c = (b->cap + n) * 2;
        unsigned char *nb = realloc(b->buf, c);
        if (!nb) return -1;
        b->buf = nb;
        b->cap = c;
    }
    memcpy(b->buf + b->len, p, n);
    b->len += n;
    return 0;
}

static int cmp_str(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static int res_walk(const char *root, const char *rel, rbuf_t *b, char *err, int err_len) {
    char path[1024];
    snprintf(path, sizeof(path), "%s%s%s", root, rel[0] ? "/" : "", rel);
    DIR *d = opendir(path);
    if (!d) return ERR("%s: %s", path, strerror(errno));
    char *names[PKG_RES_MAX_FILES];
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) && n < PKG_RES_MAX_FILES)
        if (e->d_name[0] != '.') names[n++] = strdup(e->d_name);
    closedir(d);
    qsort(names, (size_t)n, sizeof(names[0]), cmp_str); /* barqaror tartib — takrorlanuvchan paket */
    int rc = 0;
    for (int i = 0; i < n && rc == 0; i++) {
        char r2[256], full[1300];
        snprintf(r2, sizeof(r2), "%s%s%s", rel, rel[0] ? "/" : "", names[i]);
        snprintf(full, sizeof(full), "%s/%s", root, r2);
        struct stat st;
        if (stat(full, &st) < 0) { rc = ERR("%s: %s", full, strerror(errno)); break; }
        if (S_ISDIR(st.st_mode)) { rc = res_walk(root, r2, b, err, err_len); continue; }
        if (!S_ISREG(st.st_mode)) continue;
        int nl = (int)strlen(r2);
        if (!pkg_res_name_ok(r2, nl)) { rc = ERR("resurs nomi mos emas (kichik harflar, raqamlar, _-.): %s", r2); break; }
        if (st.st_size > (off_t)PKG_RES_MAX_SIZE) { rc = ERR("%s: juda katta", r2); break; }
        FILE *f = fopen(full, "rb");
        unsigned char *data = malloc((size_t)st.st_size + 1);
        size_t got = f && data ? fread(data, 1, (size_t)st.st_size, f) : 0;
        if (f) fclose(f);
        if (!data || got != (size_t)st.st_size) { free(data); rc = ERR("%s: o'qib bo'lmadi", full); break; }
        unsigned char h[6] = { (unsigned char)nl, (unsigned char)(nl >> 8) };
        unsigned char l4[4];
        wr32(l4, (uint32_t)got);
        if (rb_put(b, h, 2) || rb_put(b, r2, (size_t)nl) || rb_put(b, l4, 4) || rb_put(b, data, got))
            rc = ERR("xotira yetmadi");
        free(data);
        b->count++;
    }
    for (int i = 0; i < n; i++) free(names[i]);
    return rc;
}

int pkg_res_build(const char *dir, unsigned char **out, size_t *len, char *err, int err_len) {
    rbuf_t b = { 0 };
    *out = NULL;
    *len = 0;
    if (rb_put(&b, "NRES\0\0\0\0", 8) < 0) return ERR("xotira yetmadi");
    if (res_walk(dir, "", &b, err, err_len) < 0) { free(b.buf); return -1; }
    if (b.count == 0) { free(b.buf); return 0; }
    wr32(b.buf + 4, (uint32_t)b.count);
    if (pkg_res_check(b.buf, b.len, err, err_len) < 0) { free(b.buf); return -1; }
    *out = b.buf;
    *len = b.len;
    return 0;
}
