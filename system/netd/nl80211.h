/* Nur OS — nl80211 (Linux Wi-Fi boshqaruvi) uchun kichik generic netlink mijozi. */
#ifndef NUR_NL80211_H
#define NUR_NL80211_H

#include <linux/netlink.h>
#include <linux/nl80211.h>
#include <stdint.h>

typedef struct {
    int fd;          /* buyruqlar */
    int ev;          /* hodisalar (scan, mlme guruhlari) */
    int family;
    uint32_t seq;
} nl_t;

typedef struct {
    char buf[4096];
    int len;
    int nest[4], nnest;
} nlmsg_t;

int nl_open(nl_t *nl);
void nl_msg(nlmsg_t *m, const nl_t *nl, int cmd, int flags);
void nl_put(nlmsg_t *m, int type, const void *data, int len);
void nl_put_u32(nlmsg_t *m, int type, uint32_t v);
void nl_put_u16(nlmsg_t *m, int type, uint16_t v);
void nl_put_flag(nlmsg_t *m, int type);
void nl_nest_start(nlmsg_t *m, int type);
void nl_nest_end(nlmsg_t *m);

/* Javob/dump qismlari uchun chaqiriladi (genl sarlavhasidan keyingi atributlar). */
typedef void (*nl_cb)(void *arg, int cmd, struct nlattr **tb);
/* So'rov yuborib, ACK yoki dump oxirini kutadi. 0 yoki -errno. */
int nl_request(nl_t *nl, nlmsg_t *m, nl_cb cb, void *arg);
/* Hodisalar soketidan bitta xabarni o'qiydi (bloklanmaydi). Xabar bo'lsa 1. */
int nl_event(nl_t *nl, nl_cb cb, void *arg);
/* Ichma-ich atributlarni ajratish. */
void nl_parse(struct nlattr **tb, int max, const void *data, int len);

#define NLA_DATA(a) ((void *)((char *)(a) + NLA_HDRLEN))
#define NLA_LEN(a)  ((int)(a)->nla_len - NLA_HDRLEN)
static inline uint32_t nla_u32(const struct nlattr *a) { return *(const uint32_t *)NLA_DATA(a); }

#endif
