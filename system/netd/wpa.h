/* Nur OS — WPA2-PSK (IEEE 802.11i) mijoz tomoni: PMK, 4 bosqichli va guruh kalit almashinuvi. */
#ifndef NUR_WPA_H
#define NUR_WPA_H

#include <stdint.h>

#define RSN_CIPHER_CCMP 0x000FAC04u
#define RSN_CIPHER_TKIP 0x000FAC02u
#define RSN_AKM_PSK     0x000FAC02u

typedef struct {
    uint8_t pmk[32], aa[6], spa[6];
    uint8_t anonce[32], snonce[32];
    uint8_t ptk[48];               /* KCK 0..15, KEK 16..31, TK 32..47 */
    uint8_t replay[8];
    int have_replay, have_ptk;
    uint8_t ie[32];                /* bizning RSN IE */
    int ie_len;
    uint8_t gtk[32], gtk_rsc[8];
    int gtk_len, gtk_idx;
    int done;                      /* 4 bosqich tugadi */
    char err[96];
} wpa_t;

/* PMK = PBKDF2-HMAC-SHA1(parol, SSID, 4096, 32). 0 — muvaffaqiyat. */
int wpa_pmk(const char *pass, const uint8_t *ssid, int ssid_len, uint8_t pmk[32]);
void wpa_init(wpa_t *w, const uint8_t pmk[32], const uint8_t aa[6], const uint8_t spa[6], uint32_t group_cipher);

enum { WPA_NONE = 0, WPA_SEND = 1, WPA_KEYS = 2, WPA_GTK = 4 };
/* Kelgan EAPOL kadrini ishlaydi. out ga javob yozilsa WPA_SEND; PTK+GTK tayyor bo'lsa WPA_KEYS;
 * yangi guruh kaliti kelsa WPA_GTK. Xato bo'lsa <0 (w->err). */
int wpa_rx(wpa_t *w, const uint8_t *frame, int len, uint8_t *out, int *out_len);

/* Beacon/probe IE'laridan RSN ma'lumoti: guruh shifri, PSK va CCMP qo'llanadimi. */
int rsn_parse(const uint8_t *ie, int len, uint32_t *group, int *psk, int *ccmp);

#endif
