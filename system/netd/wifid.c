/* Nur OS — wifid: Wi-Fi xizmati.
 *
 *   - nl80211 orqali tarmoqlarni qidiradi (scan) va /run/net/wifi_scan ga yozadi.
 *   - Ochiq, WPA2-PSK va WPA3-SAE (CCMP) tarmoqlarga ulanadi: 4 bosqichli kalit almashinuvini o'zi bajaradi.
 *     WPA3: SAE (sae.c) auth kadrlari NL80211_CMD_AUTHENTICATE orqali, so'ng CMD_ASSOCIATE (PMF majburiy).
 *   - Ulangach DHCP orqali IP oladi (netlib, netd bilan umumiy).
 *   - Saqlangan tarmoqlar: /data/system/wifi.conf (faqat root). WPA2 uchun parol o'rniga PMK saqlanadi;
 *     WPA3 (SAE) har ulanishda parolning o'zini talab qiladi — u ham shu faylda saqlanadi.
 *   - Holat: /run/net/wifi. Boshqaruv: /run/wifid.sock (datagramma):
 *       scan | connect\t<ssid hex>\t<parol> | forget\t<ssid hex> | enable\t0|1 | disconnect
 */
#define _GNU_SOURCE
#include "netlib.h"
#include "nl80211.h"
#include "sae.h"
#include "wpa.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/if_ether.h>
#include <linux/if_packet.h>
#include <net/if.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define CONF_FILE   "/data/system/wifi.conf"
#define STATUS_FILE "/run/net/wifi"
#define SCAN_FILE   "/run/net/wifi_scan"
#define CTRL_SOCK   "/run/wifid.sock"
#define MAX_BSS     48
#define MAX_SAVED   16

typedef struct {
    uint8_t bssid[6];
    uint8_t ssid[32];
    int ssid_len;
    int freq, mbm;
    int sec;         /* 0 ochiq, 1 WPA2-PSK, 2 qo'llanmaydi (WEP/WPA1/Enterprise), 3 WPA3-SAE (yoki WPA2/3 aralash) */
    int psk_ok, sae_ok;
    uint32_t group;
    int assoc;
} bss_t;

typedef struct {
    uint8_t ssid[32];
    int ssid_len;
    uint8_t pmk[32];
    int has_pmk;
    char pass[64];   /* faqat SAE tarmoqlari uchun */
    int open;
    int hidden;      /* yashirin tarmoq: qidiruvda nomi bilan so'raladi (probe) */
} saved_t;

enum { ST_DISABLED, ST_NOIFACE, ST_IDLE, ST_CONNECTING, ST_AUTH, ST_DHCP, ST_CONNECTED };
static const char *st_name[] = { "disabled", "noiface", "idle", "connecting", "auth", "dhcp", "connected" };

static nl_t nl;
static char ifn[IFNAMSIZ];
static int ifidx, eap = -1, ctl = -1;
static uint8_t mymac[6];
static int state = ST_NOIFACE, enabled = 1;
static bss_t bss[MAX_BSS], nbss[MAX_BSS];
static int nb, nnb;
static saved_t saved[MAX_SAVED];
static int nsaved;
static bss_t cur;          /* ulanilayotgan/ulangan tarmoq */
static saved_t cur_key;
static wpa_t wpa;
static sae_t sae;
static int use_sae;        /* joriy ulanish WPA3-SAE */
static int sae_phase;      /* 1 commit yuborildi, 2 confirm yuborildi, 3 assotsiatsiya */
static uint8_t sae_token[64];
static int sae_token_len;
static int hs_started;     /* 1-xabar keldi */
static lease_t lease;
static time_t t_state, t_scan, t_renew, t_retry;
static int scanning, want_scan, user_pick;
/* Qo'lda qo'shilgan yashirin tarmoq: nomi bilan qidirib topilgach ulanadi */
static saved_t pend;
static int pend_on;
static time_t pend_until;
static char err[96];

/* ---------------- Yordamchilar ---------------- */

static void hex(const uint8_t *d, int n, char *out) {
    for (int i = 0; i < n; i++) sprintf(out + 2 * i, "%02x", d[i]);
    out[2 * n] = 0;
}

static int unhex(const char *s, uint8_t *out, int max) {
    int n = 0;
    while (s[0] && s[1] && n < max) {
        unsigned v;
        if (sscanf(s, "%2x", &v) != 1) return -1;
        out[n++] = (uint8_t)v;
        s += 2;
    }
    return *s && n >= max ? -1 : n;
}

static void write_status(void) {
    mkdir("/run/net", 0755);
    char ss[65] = "", bs[18] = "", ip[16] = "";
    if (state >= ST_CONNECTING) {
        hex(cur.ssid, cur.ssid_len, ss);
        snprintf(bs, sizeof(bs), "%02x:%02x:%02x:%02x:%02x:%02x", cur.bssid[0], cur.bssid[1], cur.bssid[2],
                 cur.bssid[3], cur.bssid[4], cur.bssid[5]);
    }
    if (state == ST_CONNECTED) ip_str(lease.ip, ip);
    FILE *f = fopen(STATUS_FILE ".tmp", "w");
    if (!f) return;
    fprintf(f, "enabled=%d\nstate=%s\niface=%s\nssid=%s\nbssid=%s\nsignal=%d\nip=%s\nerror=%s\nsince=%ld\n", enabled,
            st_name[state], ifn, ss, bs, state >= ST_CONNECTING ? cur.mbm / 100 : 0, ip, err, (long)t_state);
    fclose(f);
    chmod(STATUS_FILE ".tmp", 0644);
    rename(STATUS_FILE ".tmp", STATUS_FILE);
}

static void set_state(int s) {
    if (s != state) { state = s; t_state = time(NULL); }
    write_status();
}

static saved_t *find_saved(const uint8_t *ssid, int len) {
    for (int i = 0; i < nsaved; i++)
        if (saved[i].ssid_len == len && !memcmp(saved[i].ssid, ssid, (size_t)len)) return &saved[i];
    return NULL;
}

static void write_scan(void) {
    FILE *f = fopen(SCAN_FILE ".tmp", "w");
    if (!f) return;
    for (int i = 0; i < nb; i++) {
        char ss[65];
        hex(bss[i].ssid, bss[i].ssid_len, ss);
        int connected = state >= ST_CONNECTING && !memcmp(bss[i].bssid, cur.bssid, 6);
        fprintf(f, "%s\t%02x:%02x:%02x:%02x:%02x:%02x\t%d\t%d\t%d\t%d\t%d\n", ss, bss[i].bssid[0], bss[i].bssid[1],
                bss[i].bssid[2], bss[i].bssid[3], bss[i].bssid[4], bss[i].bssid[5], bss[i].mbm / 100, bss[i].sec,
                bss[i].freq, find_saved(bss[i].ssid, bss[i].ssid_len) != NULL, connected);
    }
    fclose(f);
    chmod(SCAN_FILE ".tmp", 0644);
    rename(SCAN_FILE ".tmp", SCAN_FILE);
}

/* ---------------- Saqlangan tarmoqlar ---------------- */

static void load_conf(void) {
    FILE *f = fopen(CONF_FILE, "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof(line), f) && nsaved < MAX_SAVED) {
        line[strcspn(line, "\r\n")] = 0;
        if (!strncmp(line, "enabled=", 8)) { enabled = atoi(line + 8) != 0; continue; }
        /* "<ssid hex> <pmk hex | - (ochiq) | * (PMK yo'q)> [SAE paroli hex] [H — yashirin]" */
        char *tok[4];
        int nt = 0;
        for (char *t = strtok(line, " "); t && nt < 4; t = strtok(NULL, " ")) tok[nt++] = t;
        if (nt < 2) continue;
        saved_t s = { 0 };
        s.ssid_len = unhex(tok[0], s.ssid, 32);
        if (s.ssid_len <= 0) continue;
        if (!strcmp(tok[1], "-")) s.open = 1;
        else if (!strcmp(tok[1], "*")) s.has_pmk = 0;
        else if (unhex(tok[1], s.pmk, 32) != 32) continue;
        else s.has_pmk = 1;
        for (int k = 2; k < nt; k++) {
            if (!strcmp(tok[k], "H")) { s.hidden = 1; continue; }
            int pl = unhex(tok[k], (uint8_t *)s.pass, 63);
            s.pass[pl > 0 ? pl : 0] = 0;
        }
        if (!s.open && !s.has_pmk && !s.pass[0]) continue;
        saved[nsaved++] = s;
    }
    fclose(f);
}

static void save_conf(void) {
    mkdir("/data/system", 0755);
    int fd = open(CONF_FILE ".tmp", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) return;
    FILE *f = fdopen(fd, "w");
    fprintf(f, "enabled=%d\n", enabled);
    for (int i = 0; i < nsaved; i++) {
        char ss[65], pk[65], pw[129];
        hex(saved[i].ssid, saved[i].ssid_len, ss);
        hex(saved[i].pmk, 32, pk);
        hex((const uint8_t *)saved[i].pass, (int)strlen(saved[i].pass), pw);
        fprintf(f, "%s %s%s%s%s\n", ss, saved[i].open ? "-" : saved[i].has_pmk ? pk : "*", saved[i].pass[0] ? " " : "",
                saved[i].pass[0] ? pw : "", saved[i].hidden ? " H" : "");
    }
    fflush(f);
    fsync(fd);
    fclose(f);
    rename(CONF_FILE ".tmp", CONF_FILE);
}

static void remember(const saved_t *s) {
    saved_t *o = find_saved(s->ssid, s->ssid_len);
    if (o) { *o = *s; save_conf(); return; }
    if (nsaved == MAX_SAVED) { memmove(saved, saved + 1, sizeof(saved_t) * (MAX_SAVED - 1)); nsaved--; }
    saved[nsaved++] = *s;
    save_conf();
}

static void forget(const uint8_t *ssid, int len) {
    saved_t *o = find_saved(ssid, len);
    if (!o) return;
    int i = (int)(o - saved);
    memmove(saved + i, saved + i + 1, sizeof(saved_t) * (size_t)(nsaved - i - 1));
    nsaved--;
    save_conf();
}

/* ---------------- Interfeys ---------------- */

static int find_wifi(void) {
    DIR *d = opendir("/sys/class/net");
    if (!d) return -1;
    struct dirent *e;
    char best[IFNAMSIZ] = "";
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.' || strlen(e->d_name) >= IFNAMSIZ) continue;
        if (!is_wireless(e->d_name)) continue;
        if (!best[0] || strcmp(e->d_name, best) < 0) snprintf(best, sizeof(best), "%s", e->d_name);
    }
    closedir(d);
    if (!best[0]) return -1;
    snprintf(ifn, sizeof(ifn), "%s", best);
    ifidx = (int)if_nametoindex(ifn);
    return ifidx > 0 ? 0 : -1;
}

static int open_eapol(void) {
    int s = socket(AF_PACKET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, htons(ETH_P_PAE));
    if (s < 0) return -1;
    struct sockaddr_ll sa = { .sll_family = AF_PACKET, .sll_protocol = htons(ETH_P_PAE), .sll_ifindex = ifidx };
    if (bind(s, (struct sockaddr *)&sa, sizeof(sa)) < 0) { close(s); return -1; }
    return s;
}

/* ---------------- Qidiruv ---------------- */

static void parse_ies(bss_t *b, const uint8_t *ie, int len) {
    int rsn = 0, wpa1 = 0, privacy_hint = 0;
    for (int i = 0; i + 2 <= len;) {
        int t = ie[i], l = ie[i + 1];
        if (i + 2 + l > len) break;
        const uint8_t *v = ie + i + 2;
        if (t == 0 && l <= 32) { memcpy(b->ssid, v, (size_t)l); b->ssid_len = l; }
        if (t == 48) {
            int psk, ccmp, sae_;
            rsn_parse(ie + i, l + 2, &b->group, &psk, &ccmp);
            rsn_parse_sae(ie + i, l + 2, &sae_);
            int ok = ccmp && b->group == RSN_CIPHER_CCMP;
            b->psk_ok = ok && psk;
            b->sae_ok = ok && sae_;
            rsn = b->sae_ok ? 3 : b->psk_ok ? 1 : 2;
        }
        if (t == 221 && l >= 4 && v[0] == 0x00 && v[1] == 0x50 && v[2] == 0xF2 && v[3] == 1) wpa1 = 1;
        i += 2 + l;
    }
    (void)privacy_hint;
    b->sec = rsn ? rsn : wpa1 ? 2 : b->sec;
}

static void scan_cb(void *arg, int cmd, struct nlattr **tb) {
    (void)arg; (void)cmd;
    if (!tb[NL80211_ATTR_BSS] || nnb >= MAX_BSS) return;
    struct nlattr *bt[NL80211_BSS_MAX + 1];
    nl_parse(bt, NL80211_BSS_MAX, NLA_DATA(tb[NL80211_ATTR_BSS]), NLA_LEN(tb[NL80211_ATTR_BSS]));
    if (!bt[NL80211_BSS_BSSID]) return;
    bss_t b = { 0 };
    memcpy(b.bssid, NLA_DATA(bt[NL80211_BSS_BSSID]), 6);
    if (bt[NL80211_BSS_FREQUENCY]) b.freq = (int)nla_u32(bt[NL80211_BSS_FREQUENCY]);
    b.mbm = bt[NL80211_BSS_SIGNAL_MBM] ? (int)nla_u32(bt[NL80211_BSS_SIGNAL_MBM]) : -9000;
    if (bt[NL80211_BSS_CAPABILITY] && (*(uint16_t *)NLA_DATA(bt[NL80211_BSS_CAPABILITY]) & 0x10)) b.sec = 2;
    struct nlattr *ies = bt[NL80211_BSS_INFORMATION_ELEMENTS] ? bt[NL80211_BSS_INFORMATION_ELEMENTS] : bt[NL80211_BSS_BEACON_IES];
    if (ies) parse_ies(&b, NLA_DATA(ies), NLA_LEN(ies));
    if (bt[NL80211_BSS_STATUS]) b.assoc = 1;
    if (!b.ssid_len || !b.ssid[0]) return; /* yashirin tarmoqlar ko'rsatilmaydi */
    /* bir xil nomli tarmoqlardan eng kuchlisi qoladi */
    for (int i = 0; i < nnb; i++)
        if (nbss[i].ssid_len == b.ssid_len && !memcmp(nbss[i].ssid, b.ssid, (size_t)b.ssid_len)) {
            if (b.mbm > nbss[i].mbm || b.assoc) nbss[i] = b;
            return;
        }
    nbss[nnb++] = b;
}

static int by_signal(const void *a, const void *b) {
    const bss_t *x = a, *y = b;
    if (x->mbm != y->mbm) return y->mbm - x->mbm;
    int n = x->ssid_len < y->ssid_len ? x->ssid_len : y->ssid_len, c = memcmp(x->ssid, y->ssid, (size_t)n);
    return c ? c : x->ssid_len - y->ssid_len;
}

static void scan_trigger(void) {
    nlmsg_t m;
    nl_msg(&m, &nl, NL80211_CMD_TRIGGER_SCAN, 0);
    nl_put_u32(&m, NL80211_ATTR_IFINDEX, (uint32_t)ifidx);
    nl_nest_start(&m, NL80211_ATTR_SCAN_SSIDS);
    nl_put(&m, 1, "", 0); /* keng qidiruv */
    /* yashirin tarmoqlar o'z nomi bilan so'raladi (ko'pchilik qurilmalar kamida 4 tasini qo'llaydi) */
    int k = 2;
    if (pend_on) nl_put(&m, (uint16_t)k++, pend.ssid, (size_t)pend.ssid_len);
    for (int i = 0; i < nsaved && k <= 5; i++)
        if (saved[i].hidden && !(pend_on && saved[i].ssid_len == pend.ssid_len &&
                                 !memcmp(saved[i].ssid, pend.ssid, (size_t)pend.ssid_len)))
            nl_put(&m, (uint16_t)k++, saved[i].ssid, (size_t)saved[i].ssid_len);
    nl_nest_end(&m);
    int r = nl_request(&nl, &m, NULL, NULL);
    t_scan = time(NULL);
    if (r == 0 || r == -EBUSY) scanning = 1;
    else logmsg("scan: %s", strerror(-r));
}

static void scan_results(void) {
    nlmsg_t m;
    nl_msg(&m, &nl, NL80211_CMD_GET_SCAN, NLM_F_DUMP);
    nl_put_u32(&m, NL80211_ATTR_IFINDEX, (uint32_t)ifidx);
    nnb = 0;
    if (nl_request(&nl, &m, scan_cb, NULL) < 0) return;
    qsort(nbss, (size_t)nnb, sizeof(bss_t), by_signal);
    memcpy(bss, nbss, sizeof(bss_t) * (size_t)nnb);
    nb = nnb;
    for (int i = 0; i < nb; i++)
        if (state >= ST_CONNECTING && !memcmp(bss[i].bssid, cur.bssid, 6)) cur.mbm = bss[i].mbm;
    write_scan();
}

/* ---------------- Ulanish ---------------- */

static time_t self_disc; /* o'zimiz uzdik — kernel hodisasi kechikib keladi (MAC'siz) */

static void disconnect(void) {
    nlmsg_t m;
    self_disc = time(NULL) + 3;
    nl_msg(&m, &nl, NL80211_CMD_DISCONNECT, 0);
    nl_put_u32(&m, NL80211_ATTR_IFINDEX, (uint32_t)ifidx);
    nl_put_u16(&m, NL80211_ATTR_REASON_CODE, 3);
    int r = nl_request(&nl, &m, NULL, NULL);
    if (use_sae && r < 0) {
        /* SAE: faqat autentifikatsiya qilingan (hali assotsiatsiya yo'q) — deauth */
        nl_msg(&m, &nl, NL80211_CMD_DEAUTHENTICATE, 0);
        nl_put_u32(&m, NL80211_ATTR_IFINDEX, (uint32_t)ifidx);
        nl_put(&m, NL80211_ATTR_MAC, cur.bssid, 6);
        nl_put_u16(&m, NL80211_ATTR_REASON_CODE, 3);
        nl_request(&nl, &m, NULL, NULL);
    }
    if (use_sae) { sae_free(&sae); sae_phase = 0; }
    clear_addr(ifn);
}

static void fail(const char *why) {
    snprintf(err, sizeof(err), "%s", why);
    logmsg("%s", why);
    if (state >= ST_CONNECTING) disconnect();
    if (use_sae) { sae_free(&sae); sae_phase = 0; }
    hs_started = 0;
    t_retry = time(NULL) + 15;
    set_state(ST_IDLE);
    write_scan();
}

/* SAE auth kadri: tartib raqami, holat va tana (commit yoki confirm). */
static int sae_send(int trans, const uint8_t *body, int bl) {
    uint8_t data[300];
    if (bl + 4 > (int)sizeof(data)) return -1;
    data[0] = (uint8_t)trans; data[1] = 0;
    data[2] = 0; data[3] = 0;
    memcpy(data + 4, body, (size_t)bl);
    nlmsg_t m;
    nl_msg(&m, &nl, NL80211_CMD_AUTHENTICATE, 0);
    nl_put_u32(&m, NL80211_ATTR_IFINDEX, (uint32_t)ifidx);
    nl_put(&m, NL80211_ATTR_MAC, cur.bssid, 6);
    nl_put(&m, NL80211_ATTR_SSID, cur.ssid, cur.ssid_len);
    nl_put_u32(&m, NL80211_ATTR_WIPHY_FREQ, (uint32_t)cur.freq);
    nl_put_u32(&m, NL80211_ATTR_AUTH_TYPE, NL80211_AUTHTYPE_SAE);
    nl_put(&m, NL80211_ATTR_AUTH_DATA, data, bl + 4);
    int r = nl_request(&nl, &m, NULL, NULL);
    if (r == -EALREADY) { /* eski holat qolgan — tozalab qayta */
        nlmsg_t d;
        nl_msg(&d, &nl, NL80211_CMD_DEAUTHENTICATE, 0);
        nl_put_u32(&d, NL80211_ATTR_IFINDEX, (uint32_t)ifidx);
        nl_put(&d, NL80211_ATTR_MAC, cur.bssid, 6);
        nl_put_u16(&d, NL80211_ATTR_REASON_CODE, 3);
        nl_request(&nl, &d, NULL, NULL);
        r = nl_request(&nl, &m, NULL, NULL);
    }
    if (r < 0) logmsg("SAE auth kadri yuborilmadi: %s", strerror(-r));
    return r;
}

static int sae_send_commit(void) {
    uint8_t body[256];
    int bl = sae_write_commit(&sae, sae_token, sae_token_len, body, sizeof(body));
    if (bl < 0 || sae_send(1, body, bl) < 0) return -1;
    sae_phase = 1;
    return 0;
}

/* SAE tugagach: assotsiatsiya (RSN IE: AKM 8, MFPR). Natija NL80211_CMD_CONNECT hodisasi bilan keladi. */
static int sae_associate(void) {
    wpa_init_akm(&wpa, sae.pmk, cur.bssid, mymac, cur.group, RSN_AKM_SAE);
    nlmsg_t m;
    nl_msg(&m, &nl, NL80211_CMD_ASSOCIATE, 0);
    nl_put_u32(&m, NL80211_ATTR_IFINDEX, (uint32_t)ifidx);
    nl_put(&m, NL80211_ATTR_MAC, cur.bssid, 6);
    nl_put(&m, NL80211_ATTR_SSID, cur.ssid, cur.ssid_len);
    nl_put_u32(&m, NL80211_ATTR_WIPHY_FREQ, (uint32_t)cur.freq);
    nl_put(&m, NL80211_ATTR_IE, wpa.ie, wpa.ie_len);
    nl_put_u32(&m, NL80211_ATTR_USE_MFP, NL80211_MFP_REQUIRED);
    nl_put_flag(&m, NL80211_ATTR_CONTROL_PORT);
    nl_put_u32(&m, NL80211_ATTR_CIPHER_SUITES_PAIRWISE, RSN_CIPHER_CCMP);
    nl_put_u32(&m, NL80211_ATTR_CIPHER_SUITE_GROUP, cur.group);
    nl_put_u32(&m, NL80211_ATTR_AKM_SUITES, RSN_AKM_SAE);
    nl_put_u32(&m, NL80211_ATTR_WPA_VERSIONS, NL80211_WPA_VERSION_3);
    int r = nl_request(&nl, &m, NULL, NULL);
    if (r < 0) logmsg("assotsiatsiya so'rovi rad etildi: %s", strerror(-r));
    sae_phase = 3;
    return r;
}

/* Kelgan auth kadri (SAE): 24 bayt sarlavha, so'ng algoritm, tartib raqami, holat, tana. */
static void on_auth_frame(const uint8_t *f, int len) {
    if (!use_sae || sae_phase == 0 || sae_phase == 3 || len < 30) return;
    if (memcmp(f + 16, cur.bssid, 6)) return;
    int alg = f[24] | f[25] << 8, trans = f[26] | f[27] << 8, status = f[28] | f[29] << 8;
    const uint8_t *body = f + 30;
    int bl = len - 30;
    if (alg != 3) return;
    if (trans == 1) {
        if (status == SAE_STATUS_ANTI_CLOGGING && bl > 2 && bl - 2 <= (int)sizeof(sae_token)) {
            /* AP band: token bilan commit'ni qayta yuboramiz */
            sae_token_len = bl - 2;
            memcpy(sae_token, body + 2, (size_t)sae_token_len);
            if (sae_send_commit() < 0) fail("Ulanib boʻlmadi");
            return;
        }
        if (status != 0) {
            char why[64];
            snprintf(why, sizeof(why), status == SAE_STATUS_UNSUPPORTED_GROUP ? "WPA3 guruhi qoʻllanmaydi"
                                                                               : "Tarmoq rad etdi (SAE kod %d)", status);
            fail(why);
            return;
        }
        if (sae_phase != 1) return; /* takroriy commit */
        if (sae_process_commit(&sae, body, bl) < 0) { fail(sae.err); return; }
        uint8_t cf[64];
        int cl = sae_write_confirm(&sae, cf, sizeof(cf));
        if (cl < 0 || sae_send(2, cf, cl) < 0) { fail("Ulanib boʻlmadi"); return; }
        sae_phase = 2;
        set_state(ST_AUTH);
        hs_started = 1; /* bu yerdan keyingi uzilish — odatda parol noto'g'ri */
    } else if (trans == 2) {
        if (sae_phase != 2) return;
        if (status != 0 || sae_check_confirm(&sae, body, bl) < 0) { fail("Parol notoʻgʻri"); return; }
        logmsg("SAE tasdiqlandi (WPA3)");
        hs_started = 0; /* parol to'g'ri: keyingi uzilish boshqa sababdan */
        if (sae_associate() < 0) fail("Ulanib boʻlmadi");
    }
}

static int connect_bss(const bss_t *b, const saved_t *key) {
    cur = *b;
    cur_key = *key;
    err[0] = 0;
    hs_started = 0;
    if (use_sae) sae_free(&sae);
    use_sae = b->sae_ok && key->pass[0] && !key->open;
    if (use_sae) {
        char name[33];
        memcpy(name, b->ssid, (size_t)b->ssid_len);
        name[b->ssid_len] = 0;
        logmsg("ulanilmoqda (WPA3-SAE): \"%s\" (%d MHz, %d dBm)", name, b->freq, b->mbm / 100);
        sae_token_len = 0;
        if (sae_init(&sae, key->pass, mymac, b->bssid) < 0) { fail(sae.err); return -1; }
        set_state(ST_CONNECTING);
        if (sae_send_commit() < 0) { fail("Ulanib boʻlmadi"); return -1; }
        return 0;
    }
    if (b->sec == 3 && !b->psk_ok) { fail("WPA3 tarmoq uchun parol kerak"); return -1; }
    nlmsg_t m;
    nl_msg(&m, &nl, NL80211_CMD_CONNECT, 0);
    nl_put_u32(&m, NL80211_ATTR_IFINDEX, (uint32_t)ifidx);
    nl_put(&m, NL80211_ATTR_SSID, b->ssid, b->ssid_len);
    nl_put(&m, NL80211_ATTR_MAC, b->bssid, 6);
    nl_put_u32(&m, NL80211_ATTR_WIPHY_FREQ, (uint32_t)b->freq);
    nl_put_u32(&m, NL80211_ATTR_AUTH_TYPE, NL80211_AUTHTYPE_OPEN_SYSTEM);
    if (b->sec == 1 || b->sec == 3) { /* WPA2 (yoki WPA2/3 aralash tarmoqda PSK) */
        wpa_init(&wpa, key->pmk, b->bssid, mymac, b->group);
        nl_put(&m, NL80211_ATTR_IE, wpa.ie, wpa.ie_len);
        nl_put_flag(&m, NL80211_ATTR_PRIVACY);
        nl_put_u32(&m, NL80211_ATTR_CIPHER_SUITES_PAIRWISE, RSN_CIPHER_CCMP);
        nl_put_u32(&m, NL80211_ATTR_CIPHER_SUITE_GROUP, b->group);
        nl_put_u32(&m, NL80211_ATTR_AKM_SUITES, RSN_AKM_PSK);
        nl_put_u32(&m, NL80211_ATTR_WPA_VERSIONS, NL80211_WPA_VERSION_2);
        nl_put_flag(&m, NL80211_ATTR_CONTROL_PORT);
    }
    char name[33];
    memcpy(name, b->ssid, (size_t)b->ssid_len);
    name[b->ssid_len] = 0;
    logmsg("ulanilmoqda: \"%s\" (%d MHz, %d dBm)", name, b->freq, b->mbm / 100);
    int r = nl_request(&nl, &m, NULL, NULL);
    if (r == -EALREADY) { disconnect(); r = nl_request(&nl, &m, NULL, NULL); }
    if (r < 0) { fail("Ulanib boʻlmadi"); return -1; }
    set_state(ST_CONNECTING);
    return 0;
}

static int install_key(const uint8_t *key, int klen, int idx, uint32_t cipher, const uint8_t *mac, const uint8_t *seq) {
    nlmsg_t m;
    nl_msg(&m, &nl, NL80211_CMD_NEW_KEY, 0);
    nl_put_u32(&m, NL80211_ATTR_IFINDEX, (uint32_t)ifidx);
    nl_put(&m, NL80211_ATTR_KEY_DATA, key, klen);
    uint8_t i8 = (uint8_t)idx;
    nl_put(&m, NL80211_ATTR_KEY_IDX, &i8, 1);
    nl_put_u32(&m, NL80211_ATTR_KEY_CIPHER, cipher);
    if (mac) {
        nl_put(&m, NL80211_ATTR_MAC, mac, 6);
        nl_put_u32(&m, NL80211_ATTR_KEY_TYPE, NL80211_KEYTYPE_PAIRWISE);
    } else {
        nl_put(&m, NL80211_ATTR_KEY_SEQ, seq, 6); /* RSC / IGTK uchun IPN */
        nl_put_u32(&m, NL80211_ATTR_KEY_TYPE, NL80211_KEYTYPE_GROUP);
    }
    int r = nl_request(&nl, &m, NULL, NULL);
    if (r < 0) logmsg("kalit o'rnatilmadi: %s", strerror(-r));
    if (r == 0 && !mac) {
        /* guruh kaliti — standart qabul kaliti */
        nl_msg(&m, &nl, NL80211_CMD_SET_KEY, 0);
        nl_put_u32(&m, NL80211_ATTR_IFINDEX, (uint32_t)ifidx);
        nl_put(&m, NL80211_ATTR_KEY_IDX, &i8, 1);
        nl_put_flag(&m, cipher == RSN_CIPHER_BIP ? NL80211_ATTR_KEY_DEFAULT_MGMT : NL80211_ATTR_KEY_DEFAULT);
        nl_request(&nl, &m, NULL, NULL); /* ba'zi drayverlar rad etadi — muhim emas */
    }
    return r;
}

static int authorize(void) {
    nlmsg_t m;
    nl_msg(&m, &nl, NL80211_CMD_SET_STATION, 0);
    nl_put_u32(&m, NL80211_ATTR_IFINDEX, (uint32_t)ifidx);
    nl_put(&m, NL80211_ATTR_MAC, cur.bssid, 6);
    struct nl80211_sta_flag_update u = { .mask = 1u << NL80211_STA_FLAG_AUTHORIZED, .set = 1u << NL80211_STA_FLAG_AUTHORIZED };
    nl_put(&m, NL80211_ATTR_STA_FLAGS2, &u, sizeof(u));
    return nl_request(&nl, &m, NULL, NULL);
}

static int wired_up(void) {
    FILE *f = fopen("/run/net/state", "r");
    if (!f) return 0;
    char line[64];
    int up = 0;
    while (fgets(line, sizeof(line), f))
        if (!strncmp(line, "up=", 3)) up = atoi(line + 3);
    fclose(f);
    return up;
}

static void run_dhcp(void) {
    set_state(ST_DHCP);
    if (dhcp(ifn, mymac, &lease, 3) < 0) { fail("IP manzil olinmadi (DHCP javob bermadi)"); return; }
    int route = !wired_up();
    configure(ifn, &lease, route);
    if (route) write_resolv(lease.dns);
    char ip[16];
    ip_str(lease.ip, ip);
    logmsg("ulandi: %s%s", ip, route ? "" : " (simli tarmoq asosiy)");
    unsigned half = lease.lease / 2 > 30 ? lease.lease / 2 : 30;
    t_renew = time(NULL) + half;
    set_state(ST_CONNECTED);
    write_scan();
    /* saqlash — faqat muvaffaqiyatli ulanishdan keyin */
    saved_t s = cur_key;
    memcpy(s.ssid, cur.ssid, (size_t)cur.ssid_len);
    s.ssid_len = cur.ssid_len;
    s.open = cur.sec == 0;
    remember(&s);
    write_scan();
}

static void on_eapol(void) {
    uint8_t f[2048], out[512];
    struct sockaddr_ll from;
    socklen_t fl = sizeof(from);
    ssize_t n;
    while ((n = recvfrom(eap, f, sizeof(f), 0, (struct sockaddr *)&from, &fl)) > 0) {
        if (state < ST_CONNECTING || (cur.sec != 1 && cur.sec != 3)) continue;
        if (memcmp(from.sll_addr, cur.bssid, 6)) continue;
        int ol = 0;
        int r = wpa_rx(&wpa, f, (int)n, out, &ol);
        if (r < 0) { fail(wpa.err); return; }
        if (r == WPA_NONE) continue;
        if (!hs_started) { hs_started = 1; set_state(ST_AUTH); }
        if (r & WPA_SEND) {
            struct sockaddr_ll to = { .sll_family = AF_PACKET, .sll_protocol = htons(ETH_P_PAE), .sll_ifindex = ifidx, .sll_halen = 6 };
            memcpy(to.sll_addr, cur.bssid, 6);
            if (sendto(eap, out, (size_t)ol, 0, (struct sockaddr *)&to, sizeof(to)) < 0) logmsg("EAPOL yuborilmadi: %s", strerror(errno));
        }
        if (r & WPA_KEYS) {
            uint8_t zero[6] = { 0 };
            usleep(20000); /* 4-xabar shifrsiz ketsin */
            if (install_key(wpa.ptk + 32, 16, 0, RSN_CIPHER_CCMP, cur.bssid, zero) < 0 ||
                install_key(wpa.gtk, wpa.gtk_len, wpa.gtk_idx, cur.group, NULL, wpa.gtk_rsc) < 0) {
                fail("Shifrlash kalitlari oʻrnatilmadi");
                return;
            }
            if (wpa.igtk_len && (wpa.igtk_idx == 4 || wpa.igtk_idx == 5))
                install_key(wpa.igtk, wpa.igtk_len, wpa.igtk_idx, RSN_CIPHER_BIP, NULL, wpa.igtk_pn);
            if (authorize() < 0) logmsg("port avtorizatsiyasi rad etildi");
            logmsg("%s kalit almashinuvi tugadi", use_sae ? "WPA3" : "WPA2");
            run_dhcp();
        } else if (r & WPA_GTK) {
            install_key(wpa.gtk, wpa.gtk_len, wpa.gtk_idx, cur.group, NULL, wpa.gtk_rsc);
            if (wpa.igtk_len && (wpa.igtk_idx == 4 || wpa.igtk_idx == 5))
                install_key(wpa.igtk, wpa.igtk_len, wpa.igtk_idx, RSN_CIPHER_BIP, NULL, wpa.igtk_pn);
        }
    }
}

static void pending_check(void);

static void ev_cb(void *arg, int cmd, struct nlattr **tb) {
    (void)arg;
    if (tb[NL80211_ATTR_IFINDEX] && (int)nla_u32(tb[NL80211_ATTR_IFINDEX]) != ifidx) return;
    switch (cmd) {
    case NL80211_CMD_NEW_SCAN_RESULTS:
        scanning = 0;
        scan_results();
        pending_check();
        break;
    case NL80211_CMD_SCAN_ABORTED:
        scanning = 0;
        break;
    case NL80211_CMD_AUTHENTICATE:
        if (state < ST_CONNECTING || !use_sae) break;
        if (tb[NL80211_ATTR_TIMED_OUT]) { fail(sae_phase == 2 ? "Parol notoʻgʻri" : "Tarmoq javob bermadi"); break; }
        if (tb[NL80211_ATTR_FRAME]) on_auth_frame(NLA_DATA(tb[NL80211_ATTR_FRAME]), NLA_LEN(tb[NL80211_ATTR_FRAME]));
        break;
    case NL80211_CMD_ASSOCIATE:
        if (state < ST_CONNECTING || !use_sae) break;
        if (tb[NL80211_ATTR_TIMED_OUT]) { fail("Tarmoq javob bermadi"); break; }
        if (tb[NL80211_ATTR_FRAME] && NLA_LEN(tb[NL80211_ATTR_FRAME]) >= 28) {
            const uint8_t *f = NLA_DATA(tb[NL80211_ATTR_FRAME]);
            int status = f[26] | f[27] << 8;
            if (status) {
                char why[64];
                snprintf(why, sizeof(why), "Tarmoq rad etdi (kod %d)", status);
                fail(why);
            }
        }
        break;
    case NL80211_CMD_CONNECT: {
        if (state != ST_CONNECTING && !(use_sae && state == ST_AUTH && sae_phase == 3)) break;
        int status = tb[NL80211_ATTR_STATUS_CODE] ? (int)(*(uint16_t *)NLA_DATA(tb[NL80211_ATTR_STATUS_CODE])) : 1;
        if (tb[NL80211_ATTR_TIMED_OUT]) status = -1;
        if (status != 0) {
            char why[64];
            snprintf(why, sizeof(why), status < 0 ? "Tarmoq javob bermadi" : "Tarmoq rad etdi (kod %d)", status);
            fail(why);
            break;
        }
        logmsg("assotsiatsiya bo'ldi");
        if (cur.sec == 0) run_dhcp();
        else set_state(ST_AUTH);
        break;
    }
    case NL80211_CMD_DISCONNECT:
        if (state < ST_CONNECTING) { self_disc = 0; break; }
        /* oldingi tarmoqdan kechikib kelgan hodisa — joriy ulanishga tegishli emas */
        if (tb[NL80211_ATTR_MAC] && memcmp(NLA_DATA(tb[NL80211_ATTR_MAC]), cur.bssid, 6)) break;
        if (self_disc && time(NULL) <= self_disc && !tb[NL80211_ATTR_DISCONNECTED_BY_AP]) { self_disc = 0; break; }
        if (use_sae && (sae_phase == 1 || sae_phase == 2)) break; /* SAE paytida assotsiatsiya yo'q */
        if (state == ST_AUTH) {
            /* kalit almashinuvi tugamay uzildi — odatda parol noto'g'ri */
            saved_t *s = find_saved(cur.ssid, cur.ssid_len);
            if (s && user_pick == 0) forget(cur.ssid, cur.ssid_len);
            fail(hs_started ? "Parol notoʻgʻri" : "Tarmoq ulanishni uzdi");
        } else {
            fail("Aloqa uzildi");
        }
        break;
    }
}

/* Avtomatik ulanish: saqlangan tarmoqlardan eng kuchlisi. */
static void autoconnect(void) {
    if (state != ST_IDLE || time(NULL) < t_retry) return;
    for (int i = 0; i < nb; i++) {
        saved_t *s = find_saved(bss[i].ssid, bss[i].ssid_len);
        if (!s || bss[i].sec == 2 || (bss[i].sec == 0) != s->open) continue;
        if (!s->open && !((bss[i].sae_ok && s->pass[0]) || (bss[i].psk_ok && s->has_pmk))) continue;
        user_pick = 0;
        connect_bss(&bss[i], s);
        return;
    }
}

/* ---------------- Boshqaruv ---------------- */

/* Foydalanuvchi tanlagan tarmoqqa ulanish. pass — yangi parol (NULL/bo'sh — saqlangani). 0 — boshlandi. */
static int user_connect(const bss_t *t, const char *pass, int hidden) {
    if (t->sec == 2) { snprintf(err, sizeof(err), "Bu himoya turi qoʻllanmaydi"); write_status(); return -1; }
    saved_t k = { 0 };
    k.hidden = hidden;
    if (t->sec == 1 || t->sec == 3) {
        saved_t *s = find_saved(t->ssid, t->ssid_len);
        if (pass && *pass) {
            if (t->psk_ok) {
                if (wpa_pmk(pass, t->ssid, t->ssid_len, k.pmk) < 0) {
                    snprintf(err, sizeof(err), "Parol 8–63 belgidan iborat boʻlishi kerak");
                    write_status();
                    return -1;
                }
                k.has_pmk = 1;
            }
            if (t->sae_ok) {
                if (strlen(pass) > 63) { snprintf(err, sizeof(err), "Parol juda uzun"); write_status(); return -1; }
                snprintf(k.pass, sizeof(k.pass), "%s", pass);
            }
        } else if (s && !s->open && ((t->sae_ok && s->pass[0]) || (t->psk_ok && s->has_pmk))) {
            k = *s;
            k.hidden |= hidden;
        } else { snprintf(err, sizeof(err), "Parol kerak"); write_status(); return -1; }
    } else k.open = 1;
    if (state >= ST_CONNECTING) disconnect();
    state = ST_IDLE;
    user_pick = 1;
    bss_t copy = *t;
    connect_bss(&copy, &k);
    return 0;
}

/* Qidiruv natijalaridan keyin: qo'shilayotgan yashirin tarmoq topildimi. */
static void pending_check(void) {
    if (!pend_on) return;
    for (int i = 0; i < nb; i++)
        if (bss[i].ssid_len == pend.ssid_len && !memcmp(bss[i].ssid, pend.ssid, (size_t)pend.ssid_len)) {
            pend_on = 0;
            logmsg("yashirin tarmoq topildi");
            user_connect(&bss[i], pend.pass, 1);
            memset(&pend, 0, sizeof(pend));
            return;
        }
    if (time(NULL) >= pend_until) {
        pend_on = 0;
        memset(&pend, 0, sizeof(pend));
        snprintf(err, sizeof(err), "Yashirin tarmoq topilmadi");
        write_status();
    } else {
        want_scan = 1; /* yana so'raymiz */
    }
}

static void on_ctl(void) {
    char b[512];
    ssize_t n;
    while ((n = recv(ctl, b, sizeof(b) - 1, MSG_DONTWAIT)) > 0) {
        b[n] = 0;
        char *a1 = strchr(b, '\t'), *a2 = NULL;
        if (a1) { *a1++ = 0; a2 = strchr(a1, '\t'); if (a2) *a2++ = 0; }
        if (!strcmp(b, "scan")) want_scan = 1;
        else if (!strcmp(b, "enable") && a1) {
            int on = atoi(a1) != 0;
            if (on == enabled) continue;
            enabled = on;
            save_conf();
            if (!on) {
                if (state >= ST_CONNECTING) disconnect();
                if_set_flags(ifn, 0);
                nb = 0;
                write_scan();
                set_state(ST_DISABLED);
            } else {
                if_set_flags(ifn, 1);
                err[0] = 0;
                t_retry = 0;
                set_state(ST_IDLE);
                want_scan = 1;
            }
        } else if (!strcmp(b, "forget") && a1) {
            uint8_t ss[32];
            int l = unhex(a1, ss, 32);
            if (l <= 0) continue;
            forget(ss, l);
            if (state >= ST_CONNECTING && l == cur.ssid_len && !memcmp(ss, cur.ssid, (size_t)l)) {
                disconnect();
                t_retry = time(NULL) + 5;
                set_state(ST_IDLE);
            }
            write_scan();
        } else if (!strcmp(b, "disconnect")) {
            if (state >= ST_CONNECTING) disconnect();
            t_retry = time(NULL) + 3600; /* foydalanuvchi uzdi: avtomatik qayta ulanmaymiz */
            set_state(ST_IDLE);
            write_scan();
        } else if (!strcmp(b, "connect") && a1 && enabled) {
            uint8_t ss[32];
            int l = unhex(a1, ss, 32);
            if (l <= 0) continue;
            bss_t *t = NULL;
            for (int i = 0; i < nb; i++)
                if (bss[i].ssid_len == l && !memcmp(bss[i].ssid, ss, (size_t)l)) { t = &bss[i]; break; }
            if (!t) { snprintf(err, sizeof(err), "Tarmoq topilmadi"); write_status(); continue; }
            saved_t *sv = find_saved(ss, l);
            user_connect(t, a2, sv ? sv->hidden : 0);
        } else if (!strcmp(b, "hidden") && a1 && enabled) {
            /* yashirin tarmoq: nomi bilan qidirib, topilsa ulanamiz */
            memset(&pend, 0, sizeof(pend));
            pend.ssid_len = unhex(a1, pend.ssid, 32);
            if (pend.ssid_len <= 0) { snprintf(err, sizeof(err), "Tarmoq nomi notoʻgʻri"); write_status(); continue; }
            if (a2 && *a2) {
                size_t pl = strlen(a2);
                if (pl < 8 || pl > 63) { snprintf(err, sizeof(err), "Parol 8–63 belgidan iborat boʻlishi kerak"); write_status(); continue; }
                snprintf(pend.pass, sizeof(pend.pass), "%s", a2);
            }
            pend.hidden = 1;
            pend_on = 1;
            pend_until = time(NULL) + 25;
            err[0] = 0;
            write_status();
            want_scan = 1;
            logmsg("yashirin tarmoq qidirilmoqda");
        }
    }
}

static int open_ctl(void) {
    int s = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (s < 0) return -1;
    struct sockaddr_un sa = { .sun_family = AF_UNIX };
    snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", CTRL_SOCK);
    unlink(CTRL_SOCK);
    if (bind(s, (struct sockaddr *)&sa, sizeof(sa)) < 0) { close(s); return -1; }
    chmod(CTRL_SOCK, 0600); /* faqat root (shell) */
    return s;
}

/* Debug konsoldan: wifid scan | wifid connect <ssid hex> <parol> ... */
static int client(int argc, char **argv) {
    char b[512] = "";
    for (int i = 1; i < argc; i++) {
        if (i > 1) strncat(b, "\t", sizeof(b) - strlen(b) - 1);
        strncat(b, argv[i], sizeof(b) - strlen(b) - 1);
    }
    int s = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    struct sockaddr_un sa = { .sun_family = AF_UNIX };
    snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", CTRL_SOCK);
    if (sendto(s, b, strlen(b), 0, (struct sockaddr *)&sa, sizeof(sa)) < 0) { perror("wifid"); return 1; }
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1) return client(argc, argv);
    log_tag = "wifid";
    ioc = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    load_conf();
    /* Wi-Fi qurilmasi bir necha soniyada paydo bo'lishi mumkin */
    for (int i = 0; find_wifi() < 0; i++) {
        if (i == 0) set_state(ST_NOIFACE);
        if (i == 10) logmsg("Wi-Fi qurilmasi yo'q, kutilmoqda");
        sleep(i < 10 ? 1 : 30); /* chiqib ketsak init qayta-qayta ishga tushiradi */
    }
    if (nl_open(&nl) < 0) { logmsg("nl80211 ochilmadi"); return 1; }
    if_mac(ifn, mymac);
    eap = open_eapol();
    ctl = open_ctl();
    logmsg("%s (%02x:%02x:%02x:%02x:%02x:%02x), saqlangan tarmoqlar: %d", ifn, mymac[0], mymac[1], mymac[2], mymac[3],
           mymac[4], mymac[5], nsaved);
    if (enabled) {
        if_set_flags(ifn, 1);
        set_state(ST_IDLE);
        want_scan = 1;
    } else {
        if_set_flags(ifn, 0);
        set_state(ST_DISABLED);
    }
    write_scan();

    for (;;) {
        struct pollfd p[3] = { { nl.ev, POLLIN, 0 }, { eap, POLLIN, 0 }, { ctl, POLLIN, 0 } };
        poll(p, 3, 1000);
        if (p[0].revents) while (nl_event(&nl, ev_cb, NULL) > 0) {}
        if (p[1].revents) on_eapol();
        if (p[2].revents) on_ctl();
        if (!enabled) continue;
        time_t now = time(NULL);
        /* qidiruv: ulanmagan bo'lsa har 15 s, ulangan bo'lsa har 60 s (signal uchun) */
        int period = state == ST_CONNECTED ? 60 : 15;
        if (scanning && now - t_scan > 15) scanning = 0;
        if (!scanning && (want_scan || now - t_scan >= period) && (state == ST_IDLE || state == ST_CONNECTED)) {
            want_scan = 0;
            scan_trigger();
        }
        if ((state == ST_CONNECTING || state == ST_AUTH) && now - t_state > 12)
            fail(state == ST_AUTH && hs_started ? "Parol notoʻgʻri" : "Tarmoq javob bermadi");
        if (state == ST_CONNECTED && now >= t_renew) {
            lease_t l = lease;
            if (dhcp(ifn, mymac, &l, 3) == 0) {
                lease = l;
                configure(ifn, &lease, !wired_up());
                t_renew = now + (lease.lease / 2 > 30 ? lease.lease / 2 : 30);
            } else t_renew = now + 30;
        }
        autoconnect();
    }
}
