/* Nur OS — WPA3 SAE (sae.h ga qarang). Kriptografiya: mbedTLS (bignum, ECP, HMAC-SHA256). */
#define MBEDTLS_ALLOW_PRIVATE_ACCESS
#include "sae.h"

#include <mbedtls/bignum.h>
#include <mbedtls/ecp.h>
#include <mbedtls/md.h>
#include <mbedtls/platform_util.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>

#define PLEN 32 /* P-256: tub son va tartib uzunligi */
#define HNP_ROUNDS 40

struct sae_ctx {
    mbedtls_ecp_group grp;
    mbedtls_ecp_point pwe, elem, peer_elem;
    mbedtls_mpi rand, scalar, peer_scalar;
    uint8_t kck[32];
    uint16_t send_confirm;
    int have_keys;
};

#define FAIL(...) (snprintf(s->err, sizeof(s->err), __VA_ARGS__), -1)

static int rng(void *ctx, unsigned char *out, size_t len) {
    (void)ctx;
    size_t got = 0;
    while (got < len) {
        ssize_t n = getrandom(out + got, len - got, 0);
        if (n <= 0) return MBEDTLS_ERR_MPI_FILE_IO_ERROR;
        got += (size_t)n;
    }
    return 0;
}

static void hmac256_v(const uint8_t *key, size_t kl, const uint8_t *const *d, const size_t *dl, int n, uint8_t out[32]) {
    mbedtls_md_context_t m;
    mbedtls_md_init(&m);
    mbedtls_md_setup(&m, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), 1);
    mbedtls_md_hmac_starts(&m, key, kl);
    for (int i = 0; i < n; i++) mbedtls_md_hmac_update(&m, d[i], dl[i]);
    mbedtls_md_hmac_finish(&m, out);
    mbedtls_md_free(&m);
}

/* IEEE 802.11 KDF-Hash-Length (SHA-256): HMAC(K, i || label || context || L), i va L — LE16. */
static void kdf256(const uint8_t *key, size_t kl, const char *label, const uint8_t *ctx, size_t cl, uint8_t *out,
                   size_t olen) {
    uint8_t ctr[2], len[2] = { (uint8_t)(olen * 8), (uint8_t)((olen * 8) >> 8) }, h[32];
    for (uint16_t i = 1, pos = 0; pos < olen; i++) {
        ctr[0] = (uint8_t)i;
        ctr[1] = (uint8_t)(i >> 8);
        const uint8_t *d[4] = { ctr, (const uint8_t *)label, ctx, len };
        size_t dl[4] = { 2, strlen(label), cl, 2 };
        hmac256_v(key, kl, d, dl, 4, h);
        size_t c = olen - pos < 32 ? olen - pos : 32;
        memcpy(out + pos, h, c);
        pos = (uint16_t)(pos + c);
    }
}

/* y^2 = x^3 + a*x + b (mod p). P-256 da a = -3 (mbedTLS A ni bo'sh qoldiradi). */
static int curve_rhs(const mbedtls_ecp_group *g, const mbedtls_mpi *x, mbedtls_mpi *out) {
    mbedtls_mpi t;
    mbedtls_mpi_init(&t);
    int r = mbedtls_mpi_mul_mpi(&t, x, x);
    if (!r) r = mbedtls_mpi_mod_mpi(&t, &t, &g->P);
    if (!r) r = mbedtls_mpi_mul_mpi(out, &t, x);                 /* x^3 */
    if (!r) {
        if (g->A.p == NULL) {
            mbedtls_mpi ax;
            mbedtls_mpi_init(&ax);
            r = mbedtls_mpi_mul_int(&ax, x, 3);
            if (!r) r = mbedtls_mpi_sub_mpi(out, out, &ax);
            mbedtls_mpi_free(&ax);
        } else {
            mbedtls_mpi ax;
            mbedtls_mpi_init(&ax);
            r = mbedtls_mpi_mul_mpi(&ax, &g->A, x);
            if (!r) r = mbedtls_mpi_add_mpi(out, out, &ax);
            mbedtls_mpi_free(&ax);
        }
    }
    if (!r) r = mbedtls_mpi_add_mpi(out, out, &g->B);
    if (!r) r = mbedtls_mpi_mod_mpi(out, out, &g->P);
    mbedtls_mpi_free(&t);
    return r;
}

/* Legendre belgisi: 1 — kvadratik qoldiq. */
static int is_qr(const mbedtls_ecp_group *g, const mbedtls_mpi *v) {
    mbedtls_mpi e, r;
    mbedtls_mpi_init(&e);
    mbedtls_mpi_init(&r);
    int ok = !mbedtls_mpi_sub_int(&e, &g->P, 1) && !mbedtls_mpi_shift_r(&e, 1) &&
             !mbedtls_mpi_exp_mod(&r, v, &e, &g->P, NULL) && mbedtls_mpi_cmp_int(&r, 1) == 0;
    mbedtls_mpi_free(&e);
    mbedtls_mpi_free(&r);
    return ok;
}

/* Parol elementi (PWE), "hunting and pecking". */
static int derive_pwe(sae_t *s, const char *pw, const uint8_t own[6], const uint8_t peer[6]) {
    sae_ctx *c = s->c;
    uint8_t addrs[12], prime[PLEN], seed[32], save[32], val[PLEN];
    const uint8_t *a1 = memcmp(own, peer, 6) > 0 ? own : peer, *a2 = a1 == own ? peer : own;
    memcpy(addrs, a1, 6);
    memcpy(addrs + 6, a2, 6);
    mbedtls_mpi_write_binary(&c->grp.P, prime, PLEN);
    mbedtls_mpi x, cand, rhs;
    mbedtls_mpi_init(&x);
    mbedtls_mpi_init(&cand);
    mbedtls_mpi_init(&rhs);
    int found = 0, r = 0;
    for (int counter = 1; counter <= HNP_ROUNDS || !found; counter++) {
        if (counter > 200) break;
        uint8_t ctr = (uint8_t)counter;
        const uint8_t *d[2] = { (const uint8_t *)pw, &ctr };
        size_t dl[2] = { strlen(pw), 1 };
        hmac256_v(addrs, sizeof(addrs), d, dl, 2, seed);
        kdf256(seed, 32, "SAE Hunting and Pecking", prime, PLEN, val, PLEN);
        if ((r = mbedtls_mpi_read_binary(&cand, val, PLEN))) break;
        if (mbedtls_mpi_cmp_mpi(&cand, &c->grp.P) >= 0) continue;
        if ((r = curve_rhs(&c->grp, &cand, &rhs))) break;
        /* barcha raundlar bajariladi (vaqt bo'yicha parol haqida kamroq ma'lumot chiqsin) */
        if (is_qr(&c->grp, &rhs) && !found) {
            found = 1;
            mbedtls_mpi_copy(&x, &cand);
            memcpy(save, seed, 32);
        }
    }
    mbedtls_platform_zeroize(seed, sizeof(seed));
    if (r || !found) {
        mbedtls_mpi_free(&x); mbedtls_mpi_free(&cand); mbedtls_mpi_free(&rhs);
        return FAIL("parol elementi topilmadi");
    }
    /* y = sqrt(rhs) = rhs^((p+1)/4) (p ≡ 3 mod 4); juftligi pwd-seed oxirgi bitiga mos */
    mbedtls_mpi e, y;
    mbedtls_mpi_init(&e);
    mbedtls_mpi_init(&y);
    r = curve_rhs(&c->grp, &x, &rhs);
    if (!r) r = mbedtls_mpi_add_int(&e, &c->grp.P, 1);
    if (!r) r = mbedtls_mpi_shift_r(&e, 2);
    if (!r) r = mbedtls_mpi_exp_mod(&y, &rhs, &e, &c->grp.P, NULL);
    if (!r && (int)mbedtls_mpi_get_bit(&y, 0) != (save[31] & 1)) r = mbedtls_mpi_sub_mpi(&y, &c->grp.P, &y);
    if (!r) r = mbedtls_mpi_copy(&c->pwe.X, &x);
    if (!r) r = mbedtls_mpi_copy(&c->pwe.Y, &y);
    if (!r) r = mbedtls_mpi_lset(&c->pwe.Z, 1);
    if (!r && mbedtls_ecp_check_pubkey(&c->grp, &c->pwe)) r = -1;
    mbedtls_mpi_free(&e); mbedtls_mpi_free(&y);
    mbedtls_mpi_free(&x); mbedtls_mpi_free(&cand); mbedtls_mpi_free(&rhs);
    mbedtls_platform_zeroize(save, sizeof(save));
    return r ? FAIL("parol elementi noto'g'ri") : 0;
}

/* [2, n-1] oralig'ida tasodifiy son */
static int rand_scalar(const mbedtls_ecp_group *g, mbedtls_mpi *v) {
    for (int i = 0; i < 64; i++) {
        if (mbedtls_mpi_fill_random(v, PLEN, rng, NULL)) return -1;
        if (mbedtls_mpi_cmp_int(v, 1) > 0 && mbedtls_mpi_cmp_mpi(v, &g->N) < 0) return 0;
    }
    return -1;
}

static void point_neg(const mbedtls_ecp_group *g, mbedtls_ecp_point *p) {
    if (mbedtls_mpi_cmp_int(&p->Y, 0) != 0) mbedtls_mpi_sub_mpi(&p->Y, &g->P, &p->Y);
}

int sae_init(sae_t *s, const char *password, const uint8_t own[6], const uint8_t peer[6]) {
    memset(s, 0, sizeof(*s));
    sae_ctx *c = s->c = calloc(1, sizeof(sae_ctx));
    if (!c) return FAIL("xotira yetmadi");
    mbedtls_ecp_group_init(&c->grp);
    mbedtls_ecp_point_init(&c->pwe);
    mbedtls_ecp_point_init(&c->elem);
    mbedtls_ecp_point_init(&c->peer_elem);
    mbedtls_mpi_init(&c->rand);
    mbedtls_mpi_init(&c->scalar);
    mbedtls_mpi_init(&c->peer_scalar);
    if (mbedtls_ecp_group_load(&c->grp, MBEDTLS_ECP_DP_SECP256R1)) return FAIL("P-256 yuklanmadi");
    if (!password[0] || strlen(password) > 128) return FAIL("parol noto'g'ri");
    if (derive_pwe(s, password, own, peer) < 0) return -1;
    /* commit: scalar = (rand + mask) mod n, element = -(mask * PWE) */
    mbedtls_mpi mask;
    mbedtls_mpi_init(&mask);
    int r = -1;
    for (int tries = 0; tries < 8 && r; tries++) {
        if (rand_scalar(&c->grp, &c->rand) || rand_scalar(&c->grp, &mask)) break;
        if (mbedtls_mpi_add_mpi(&c->scalar, &c->rand, &mask) ||
            mbedtls_mpi_mod_mpi(&c->scalar, &c->scalar, &c->grp.N))
            break;
        if (mbedtls_mpi_cmp_int(&c->scalar, 1) <= 0) continue;
        if (mbedtls_ecp_mul(&c->grp, &c->elem, &mask, &c->pwe, rng, NULL)) break;
        point_neg(&c->grp, &c->elem);
        r = 0;
    }
    mbedtls_mpi_free(&mask);
    return r ? FAIL("commit hisoblanmadi") : 0;
}

void sae_free(sae_t *s) {
    sae_ctx *c = s->c;
    if (c) {
        mbedtls_ecp_group_free(&c->grp);
        mbedtls_ecp_point_free(&c->pwe);
        mbedtls_ecp_point_free(&c->elem);
        mbedtls_ecp_point_free(&c->peer_elem);
        mbedtls_mpi_free(&c->rand);
        mbedtls_mpi_free(&c->scalar);
        mbedtls_mpi_free(&c->peer_scalar);
        mbedtls_platform_zeroize(c, sizeof(*c));
        free(c);
    }
    mbedtls_platform_zeroize(s, sizeof(*s));
}

static void put_point(const mbedtls_ecp_point *p, uint8_t out[2 * PLEN]) {
    mbedtls_mpi_write_binary(&p->X, out, PLEN);
    mbedtls_mpi_write_binary(&p->Y, out + PLEN, PLEN);
}

int sae_write_commit(sae_t *s, const uint8_t *token, int tl, uint8_t *out, int max) {
    sae_ctx *c = s->c;
    int n = 2 + tl + 3 * PLEN;
    if (!c || n > max || tl < 0) return FAIL("commit sig'madi");
    out[0] = SAE_GROUP;
    out[1] = 0;
    if (tl) memcpy(out + 2, token, (size_t)tl);
    mbedtls_mpi_write_binary(&c->scalar, out + 2 + tl, PLEN);
    put_point(&c->elem, out + 2 + tl + PLEN);
    return n;
}

int sae_process_commit(sae_t *s, const uint8_t *b, int len) {
    sae_ctx *c = s->c;
    if (!c) return -1;
    if (len < 2 + 3 * PLEN) return FAIL("AP commit qisqa");
    if ((b[0] | b[1] << 8) != SAE_GROUP) return FAIL("AP boshqa guruh tanladi");
    /* token bo'lsa ham skalyar va element oxirida */
    const uint8_t *p = b + len - 3 * PLEN;
    uint8_t pt[1 + 2 * PLEN];
    pt[0] = 0x04;
    memcpy(pt + 1, p + PLEN, 2 * PLEN);
    if (mbedtls_mpi_read_binary(&c->peer_scalar, p, PLEN) || mbedtls_mpi_cmp_int(&c->peer_scalar, 1) <= 0 ||
        mbedtls_mpi_cmp_mpi(&c->peer_scalar, &c->grp.N) >= 0)
        return FAIL("AP skalyari noto'g'ri");
    if (mbedtls_ecp_point_read_binary(&c->grp, &c->peer_elem, pt, sizeof(pt)) ||
        mbedtls_ecp_check_pubkey(&c->grp, &c->peer_elem))
        return FAIL("AP elementi egri chiziqda emas");
    /* aks ettirish hujumi: o'zimizning qiymatlarimiz qaytarilmasin */
    if (mbedtls_mpi_cmp_mpi(&c->peer_scalar, &c->scalar) == 0 && mbedtls_ecp_point_cmp(&c->peer_elem, &c->elem) == 0)
        return FAIL("AP commit'i bizniki bilan bir xil");
    /* K = rand * (peer_scalar * PWE + peer_element) */
    mbedtls_ecp_point t, k;
    mbedtls_mpi one, sum;
    mbedtls_ecp_point_init(&t);
    mbedtls_ecp_point_init(&k);
    mbedtls_mpi_init(&one);
    mbedtls_mpi_init(&sum);
    uint8_t kx[PLEN], keyseed[32], zero[32] = { 0 }, val[PLEN], keys[64];
    int r = mbedtls_mpi_lset(&one, 1);
    if (!r) r = mbedtls_ecp_muladd(&c->grp, &t, &c->peer_scalar, &c->pwe, &one, &c->peer_elem);
    if (!r) r = mbedtls_ecp_mul(&c->grp, &k, &c->rand, &t, rng, NULL);
    if (!r && mbedtls_ecp_is_zero(&k)) r = -1;
    if (!r) r = mbedtls_mpi_write_binary(&k.X, kx, PLEN);
    if (!r) {
        const uint8_t *d[1] = { kx };
        size_t dl[1] = { PLEN };
        hmac256_v(zero, 32, d, dl, 1, keyseed);
        r = mbedtls_mpi_add_mpi(&sum, &c->scalar, &c->peer_scalar);
        if (!r) r = mbedtls_mpi_mod_mpi(&sum, &sum, &c->grp.N);
        if (!r) r = mbedtls_mpi_write_binary(&sum, val, PLEN);
    }
    if (!r) {
        kdf256(keyseed, 32, "SAE KCK and PMK", val, PLEN, keys, 64);
        memcpy(c->kck, keys, 32);
        memcpy(s->pmk, keys + 32, 32);
        memcpy(s->pmkid, val, 16);
        c->have_keys = 1;
    }
    mbedtls_platform_zeroize(kx, sizeof(kx));
    mbedtls_platform_zeroize(keyseed, sizeof(keyseed));
    mbedtls_platform_zeroize(keys, sizeof(keys));
    mbedtls_ecp_point_free(&t);
    mbedtls_ecp_point_free(&k);
    mbedtls_mpi_free(&one);
    mbedtls_mpi_free(&sum);
    return r ? FAIL("umumiy kalit hisoblanmadi") : 0;
}

/* confirm = HMAC(KCK, sc || scalar1 || element1 || scalar2 || element2) */
static void confirm_hash(sae_ctx *c, uint16_t sc, const mbedtls_mpi *s1, const mbedtls_ecp_point *e1,
                         const mbedtls_mpi *s2, const mbedtls_ecp_point *e2, uint8_t out[32]) {
    uint8_t scb[2] = { (uint8_t)sc, (uint8_t)(sc >> 8) }, a[PLEN], ea[2 * PLEN], b[PLEN], eb[2 * PLEN];
    mbedtls_mpi_write_binary(s1, a, PLEN);
    put_point(e1, ea);
    mbedtls_mpi_write_binary(s2, b, PLEN);
    put_point(e2, eb);
    const uint8_t *d[5] = { scb, a, ea, b, eb };
    size_t dl[5] = { 2, PLEN, 2 * PLEN, PLEN, 2 * PLEN };
    hmac256_v(c->kck, 32, d, dl, 5, out);
}

int sae_write_confirm(sae_t *s, uint8_t *out, int max) {
    sae_ctx *c = s->c;
    if (!c || !c->have_keys || max < 34) return FAIL("confirm tayyor emas");
    if (c->send_confirm < 0xffff) c->send_confirm++;
    out[0] = (uint8_t)c->send_confirm;
    out[1] = (uint8_t)(c->send_confirm >> 8);
    confirm_hash(c, c->send_confirm, &c->scalar, &c->elem, &c->peer_scalar, &c->peer_elem, out + 2);
    return 34;
}

int sae_check_confirm(sae_t *s, const uint8_t *b, int len) {
    sae_ctx *c = s->c;
    if (!c || !c->have_keys) return -1;
    if (len < 34) return FAIL("AP confirm qisqa");
    uint8_t h[32];
    confirm_hash(c, (uint16_t)(b[0] | b[1] << 8), &c->peer_scalar, &c->peer_elem, &c->scalar, &c->elem, h);
    uint8_t diff = 0;
    for (int i = 0; i < 32; i++) diff |= h[i] ^ b[2 + i];
    return diff ? FAIL("Parol notoʻgʻri") : 0;
}
