/* Nur OS — WPA2-PSK / WPA3-SAE 4 bosqichli almashinuv (mbedTLS kriptografiyasi bilan). */
#include "wpa.h"

#include <mbedtls/cmac.h>
#include <mbedtls/md.h>
#include <mbedtls/nist_kw.h>
#include <mbedtls/pkcs5.h>
#include <mbedtls/platform_util.h>
#include <stdio.h>
#include <string.h>
#include <sys/random.h>

/* EAPOL-Key maydonlari */
#define KI_VER_MASK   0x0007
#define KI_PAIRWISE   0x0008
#define KI_INSTALL    0x0040
#define KI_ACK        0x0080
#define KI_MIC        0x0100
#define KI_SECURE     0x0200
#define KI_ERROR      0x0400
#define KI_ENCDATA    0x1000
#define HDR 99   /* EAPOL sarlavhasi (4) + kalit deskriptori (95) */

static uint16_t be16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }

int wpa_pmk(const char *pass, const uint8_t *ssid, int ssid_len, uint8_t pmk[32]) {
    size_t pl = strlen(pass);
    if (pl == 64) { /* tayyor PSK (hex) */
        for (int i = 0; i < 32; i++) {
            unsigned v;
            if (sscanf(pass + 2 * i, "%2x", &v) != 1) return -1;
            pmk[i] = (uint8_t)v;
        }
        return 0;
    }
    if (pl < 8 || pl > 63) return -1;
    return mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA1, (const unsigned char *)pass, pl, ssid, (size_t)ssid_len,
                                         4096, 32, pmk) == 0 ? 0 : -1;
}

static void hmac_sha1(const uint8_t *key, int kl, const uint8_t *d, int dl, uint8_t out[20]) {
    mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA1), key, (size_t)kl, d, (size_t)dl, out);
}

/* IEEE 802.11 PRF (HMAC-SHA1 asosida). */
static void prf(const uint8_t *key, int kl, const char *label, const uint8_t *data, int dl, uint8_t *out, int olen) {
    uint8_t buf[160], h[20];
    int ll = (int)strlen(label);
    memcpy(buf, label, (size_t)ll);
    buf[ll] = 0;
    memcpy(buf + ll + 1, data, (size_t)dl);
    int n = ll + 1 + dl;
    for (int i = 0, pos = 0; pos < olen; i++) {
        buf[n] = (uint8_t)i;
        hmac_sha1(key, kl, buf, n + 1, h);
        int c = olen - pos < 20 ? olen - pos : 20;
        memcpy(out + pos, h, (size_t)c);
        pos += c;
    }
}

/* IEEE 802.11 KDF (SHA-256): HMAC(K, i || label || data || L), i va L — LE16. */
static void kdf_sha256(const uint8_t *key, int kl, const char *label, const uint8_t *data, int dl, uint8_t *out, int olen) {
    uint8_t buf[160], h[32];
    int ll = (int)strlen(label), bits = olen * 8;
    memcpy(buf + 2, label, (size_t)ll);
    memcpy(buf + 2 + ll, data, (size_t)dl);
    buf[2 + ll + dl] = (uint8_t)bits;
    buf[3 + ll + dl] = (uint8_t)(bits >> 8);
    for (int i = 1, pos = 0; pos < olen; i++) {
        buf[0] = (uint8_t)i;
        buf[1] = (uint8_t)(i >> 8);
        mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), key, (size_t)kl, buf, (size_t)(4 + ll + dl), h);
        int c = olen - pos < 32 ? olen - pos : 32;
        memcpy(out + pos, h, (size_t)c);
        pos += c;
    }
}

/* EAPOL-Key MIC: PSK — HMAC-SHA1, SAE — AES-128-CMAC (16 bayt). */
static void mic_calc(const wpa_t *w, const uint8_t *d, int len, uint8_t out[20]) {
    if (w->akm == RSN_AKM_SAE)
        mbedtls_cipher_cmac(mbedtls_cipher_info_from_type(MBEDTLS_CIPHER_AES_128_ECB), w->ptk, 128, d, (size_t)len, out);
    else
        hmac_sha1(w->ptk, 16, d, len, out);
}

static int cmp(const uint8_t *a, const uint8_t *b, int n) { return memcmp(a, b, (size_t)n); }

static void derive_ptk(wpa_t *w) {
    uint8_t d[76];
    const uint8_t *a1 = cmp(w->aa, w->spa, 6) < 0 ? w->aa : w->spa, *a2 = a1 == w->aa ? w->spa : w->aa;
    const uint8_t *n1 = cmp(w->anonce, w->snonce, 32) < 0 ? w->anonce : w->snonce;
    const uint8_t *n2 = n1 == w->anonce ? w->snonce : w->anonce;
    memcpy(d, a1, 6); memcpy(d + 6, a2, 6); memcpy(d + 12, n1, 32); memcpy(d + 44, n2, 32);
    if (w->akm == RSN_AKM_SAE) kdf_sha256(w->pmk, 32, "Pairwise key expansion", d, 76, w->ptk, 48);
    else prf(w->pmk, 32, "Pairwise key expansion", d, 76, w->ptk, 48);
    w->have_ptk = 1;
}

void wpa_init(wpa_t *w, const uint8_t pmk[32], const uint8_t aa[6], const uint8_t spa[6], uint32_t group) {
    wpa_init_akm(w, pmk, aa, spa, group, RSN_AKM_PSK);
}

void wpa_init_akm(wpa_t *w, const uint8_t pmk[32], const uint8_t aa[6], const uint8_t spa[6], uint32_t group,
                  uint32_t akm) {
    memset(w, 0, sizeof(*w));
    w->akm = akm;
    memcpy(w->pmk, pmk, 32);
    memcpy(w->aa, aa, 6);
    memcpy(w->spa, spa, 6);
    uint8_t *p = w->ie;
    *p++ = 0x30; *p++ = 20;
    *p++ = 1; *p++ = 0;                                                    /* versiya 1 */
    *p++ = (uint8_t)(group >> 24); *p++ = (uint8_t)(group >> 16); *p++ = (uint8_t)(group >> 8); *p++ = (uint8_t)group;
    *p++ = 1; *p++ = 0; *p++ = 0x00; *p++ = 0x0F; *p++ = 0xAC; *p++ = 0x04; /* juft shifr: CCMP */
    *p++ = 1; *p++ = 0; *p++ = 0x00; *p++ = 0x0F; *p++ = 0xAC; *p++ = (uint8_t)akm; /* AKM: PSK (2) yoki SAE (8) */
    /* RSN imkoniyatlari: SAE (WPA3) da boshqaruv kadrlari himoyasi majburiy — MFPR | MFPC */
    *p++ = akm == RSN_AKM_SAE ? 0xC0 : 0; *p++ = 0;
    w->ie_len = (int)(p - w->ie);
}

/* Javob kadrini quradi va MIC ni hisoblaydi. */
static int build(wpa_t *w, uint8_t version, uint16_t info, const uint8_t *replay, const uint8_t *nonce,
                 const uint8_t *kd, int kdl, uint8_t *out) {
    int len = HDR + kdl;
    memset(out, 0, (size_t)len);
    out[0] = version;
    out[1] = 3; /* EAPOL-Key */
    put16(out + 2, (uint16_t)(len - 4));
    out[4] = 2; /* RSN deskriptori */
    if (w->akm == RSN_AKM_SAE) info &= (uint16_t)~KI_VER_MASK; /* deskriptor 0: AKM belgilaydi */
    put16(out + 5, info);
    put16(out + 7, 0);
    memcpy(out + 9, replay, 8);
    if (nonce) memcpy(out + 17, nonce, 32);
    put16(out + 97, (uint16_t)kdl);
    if (kdl) memcpy(out + HDR, kd, (size_t)kdl);
    uint8_t mic[20];
    mic_calc(w, out, len, mic);
    memcpy(out + 81, mic, 16);
    return len;
}

static int check_mic(const wpa_t *w, const uint8_t *f, int len) {
    uint8_t tmp[2048], mic[20];
    if (len > (int)sizeof(tmp)) return 0;
    memcpy(tmp, f, (size_t)len);
    memset(tmp + 81, 0, 16);
    mic_calc(w, tmp, len, mic);
    return memcmp(mic, f + 81, 16) == 0;
}

/* Shifrlangan kalit ma'lumotidan GTK ni oladi. */
static int take_gtk(wpa_t *w, const uint8_t *f, const uint8_t *kd, int kdl) {
    uint8_t plain[512];
    size_t pl = 0;
    if (kdl < 24 || kdl > (int)sizeof(plain) + 8) { snprintf(w->err, sizeof(w->err), "kalit ma'lumoti noto'g'ri"); return -1; }
    mbedtls_nist_kw_context kw;
    mbedtls_nist_kw_init(&kw);
    int r = mbedtls_nist_kw_setkey(&kw, MBEDTLS_CIPHER_ID_AES, w->ptk + 16, 128, 0);
    if (!r) r = mbedtls_nist_kw_unwrap(&kw, MBEDTLS_KW_MODE_KW, kd, (size_t)kdl, plain, &pl, sizeof(plain));
    mbedtls_nist_kw_free(&kw);
    if (r) { snprintf(w->err, sizeof(w->err), "kalitni ochib bo'lmadi"); return -1; }
    int got = 0;
    for (size_t i = 0; i + 2 <= pl;) {
        uint8_t t = plain[i], l = plain[i + 1];
        if (t == 0xdd && l == 0) break; /* to'ldiruvchi */
        if (i + 2 + l > pl) break;
        const uint8_t *v = plain + i + 2;
        if (t == 0xdd && l >= 6 && v[0] == 0x00 && v[1] == 0x0F && v[2] == 0xAC && v[3] == 1) {
            int gl = l - 6;
            if (gl > 32 || gl < 5) break;
            w->gtk_idx = v[4] & 3;
            memcpy(w->gtk, v + 6, (size_t)gl);
            w->gtk_len = gl;
            memcpy(w->gtk_rsc, f + 65, 8);
            got = 1;
        }
        /* IGTK KDE: KeyID (2, LE) | IPN (6) | IGTK */
        if (t == 0xdd && l >= 4 + 8 + 16 && v[0] == 0x00 && v[1] == 0x0F && v[2] == 0xAC && v[3] == 9) {
            int kl = l - 12;
            if (kl <= 32) {
                w->igtk_idx = v[4] | v[5] << 8;
                memcpy(w->igtk_pn, v + 6, 6);
                memcpy(w->igtk, v + 12, (size_t)kl);
                w->igtk_len = kl;
            }
        }
        i += 2 + l;
    }
    mbedtls_platform_zeroize(plain, sizeof(plain));
    if (got) return 0;
    snprintf(w->err, sizeof(w->err), "GTK topilmadi");
    return -1;
}

int wpa_rx(wpa_t *w, const uint8_t *f, int len, uint8_t *out, int *out_len) {
    *out_len = 0;
    if (len < HDR || f[1] != 3) return WPA_NONE;
    if (f[4] != 2) { snprintf(w->err, sizeof(w->err), "faqat WPA2 (RSN) qo'llanadi"); return -1; }
    int flen = 4 + be16(f + 2);
    if (flen > len) return WPA_NONE;
    uint16_t info = be16(f + 5);
    int kdl = be16(f + 97);
    if (HDR + kdl > flen) return WPA_NONE;
    const uint8_t *kd = f + HDR;
    if ((info & KI_VER_MASK) != (w->akm == RSN_AKM_SAE ? 0 : 2)) { snprintf(w->err, sizeof(w->err), "kalit deskriptori %d qo'llanmaydi", info & 7); return -1; }
    /* takroriy hisoblagich oshib borishi kerak */
    if (w->have_replay && memcmp(f + 9, w->replay, 8) <= 0 && (info & KI_MIC)) return WPA_NONE;

    if ((info & KI_PAIRWISE) && (info & KI_ACK) && !(info & KI_MIC)) {
        /* 1-xabar: ANonce */
        memcpy(w->anonce, f + 17, 32);
        if (getrandom(w->snonce, 32, 0) != 32) return -1;
        derive_ptk(w);
        memcpy(w->replay, f + 9, 8);
        w->have_replay = 1;
        *out_len = build(w, f[0], 2 | KI_PAIRWISE | KI_MIC, f + 9, w->snonce, w->ie, w->ie_len, out); /* 2-xabar */
        return WPA_SEND;
    }
    if ((info & KI_PAIRWISE) && (info & KI_ACK) && (info & KI_MIC)) {
        /* 3-xabar: GTK va o'rnatish */
        if (!w->have_ptk || memcmp(f + 17, w->anonce, 32)) return WPA_NONE;
        if (!check_mic(w, f, flen)) { snprintf(w->err, sizeof(w->err), "3-xabar MIC noto'g'ri"); return WPA_NONE; }
        memcpy(w->replay, f + 9, 8);
        if ((info & KI_ENCDATA) && take_gtk(w, f, kd, kdl) < 0) return -1;
        *out_len = build(w, f[0], 2 | KI_PAIRWISE | KI_MIC | KI_SECURE, f + 9, NULL, NULL, 0, out);
        w->done = 1;
        return WPA_SEND | WPA_KEYS;
    }
    if (!(info & KI_PAIRWISE) && (info & KI_ACK) && (info & KI_MIC) && w->done) {
        /* Guruh kalitini yangilash (1/2) */
        if (!check_mic(w, f, flen)) return WPA_NONE;
        memcpy(w->replay, f + 9, 8);
        if (take_gtk(w, f, kd, kdl) < 0) return -1;
        *out_len = build(w, f[0], 2 | KI_MIC | KI_SECURE, f + 9, NULL, NULL, 0, out);
        return WPA_SEND | WPA_GTK;
    }
    return WPA_NONE;
}

int rsn_parse(const uint8_t *ie, int len, uint32_t *group, int *psk, int *ccmp) {
    *group = 0; *psk = 0; *ccmp = 0;
    if (len < 8 || ie[0] != 0x30) return -1;
    const uint8_t *p = ie + 2, *end = ie + 2 + ie[1];
    if (end > ie + len) end = ie + len;
    p += 2; /* versiya */
    if (p + 4 > end) return 0;
    *group = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
    p += 4;
    if (p + 2 > end) return 0;
    int n = p[0] | p[1] << 8;
    p += 2;
    for (int i = 0; i < n && p + 4 <= end; i++, p += 4)
        if (p[0] == 0 && p[1] == 0x0F && p[2] == 0xAC && p[3] == 4) *ccmp = 1;
    if (p + 2 > end) return 0;
    n = p[0] | p[1] << 8;
    p += 2;
    for (int i = 0; i < n && p + 4 <= end; i++, p += 4)
        if (p[0] == 0 && p[1] == 0x0F && p[2] == 0xAC && p[3] == 2) *psk = 1;
    return 0;
}

int rsn_parse_sae(const uint8_t *ie, int len, int *sae) {
    *sae = 0;
    if (len < 8 || ie[0] != 0x30) return -1;
    const uint8_t *p = ie + 4, *end = ie + 2 + ie[1];
    if (end > ie + len) end = ie + len;
    p += 4; /* guruh shifri */
    if (p + 2 > end) return 0;
    int n = p[0] | p[1] << 8;
    p += 2 + 4 * n;
    if (p + 2 > end) return 0;
    n = p[0] | p[1] << 8;
    p += 2;
    for (int i = 0; i < n && p + 4 <= end; i++, p += 4)
        if (p[0] == 0 && p[1] == 0x0F && p[2] == 0xAC && p[3] == 8) *sae = 1;
    return 0;
}
