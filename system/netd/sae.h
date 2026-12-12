/* Nur OS — WPA3-Personal: SAE (Simultaneous Authentication of Equals, IEEE 802.11-2020 12.4).
 *
 * Guruh 19 (NIST P-256), parol elementi "hunting and pecking" usulida (hostapd'ning sae_pwe=0
 * standart rejimi). Natija — PMK (keyin odatdagi 4 bosqichli almashinuv, AKM 8) va PMKID.
 *
 * Auth kadrlari tanasi (auth algoritmi/tartib raqami/holatdan keyingi qism):
 *   commit:  guruh (2, LE) | [anti-clogging token] | skalyar (32) | element x||y (64)
 *   confirm: send-confirm (2, LE) | confirm (32)
 */
#ifndef NUR_SAE_H
#define NUR_SAE_H

#include <stdint.h>

#define SAE_GROUP 19
#define SAE_STATUS_ANTI_CLOGGING 76
#define SAE_STATUS_UNSUPPORTED_GROUP 77

typedef struct sae_ctx sae_ctx;

typedef struct {
    sae_ctx *c;
    uint8_t pmk[32], pmkid[16];
    char err[96];
} sae_t;

/* Parol elementini hisoblaydi va o'z commit qiymatlarini tanlaydi. 0 — muvaffaqiyat. */
int sae_init(sae_t *s, const char *password, const uint8_t own[6], const uint8_t peer[6]);
void sae_free(sae_t *s);
/* commit tanasi (token — AP so'ragan bo'lsa). Uzunlik yoki <0. */
int sae_write_commit(sae_t *s, const uint8_t *token, int token_len, uint8_t *out, int max);
/* AP commit'ini tekshiradi va KCK/PMK ni chiqaradi. 0 — muvaffaqiyat. */
int sae_process_commit(sae_t *s, const uint8_t *body, int len);
/* confirm tanasi. Uzunlik yoki <0. */
int sae_write_confirm(sae_t *s, uint8_t *out, int max);
/* AP confirm'ini tekshiradi (parol to'g'riligining isboti). 0 — to'g'ri. */
int sae_check_confirm(sae_t *s, const uint8_t *body, int len);

#endif
