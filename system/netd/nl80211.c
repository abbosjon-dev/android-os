/* Nur OS — generic netlink / nl80211 mijozi (libnl'siz). */
#include "nl80211.h"

#include <errno.h>
#include <linux/genetlink.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define ALIGN4(x) (((x) + 3) & ~3)

void nl_parse(struct nlattr **tb, int max, const void *data, int len) {
    memset(tb, 0, sizeof(*tb) * (size_t)(max + 1));
    const struct nlattr *a = data;
    while (len >= (int)sizeof(*a) && a->nla_len >= sizeof(*a) && a->nla_len <= len) {
        int t = a->nla_type & NLA_TYPE_MASK;
        if (t <= max) tb[t] = (struct nlattr *)a;
        int step = ALIGN4(a->nla_len);
        len -= step;
        a = (const struct nlattr *)((const char *)a + step);
    }
}

static void msg_hdr(nlmsg_t *m, int type, int flags, uint32_t seq, int cmd) {
    memset(m->buf, 0, NLMSG_HDRLEN + GENL_HDRLEN);
    struct nlmsghdr *h = (struct nlmsghdr *)m->buf;
    h->nlmsg_type = (uint16_t)type;
    h->nlmsg_flags = (uint16_t)(NLM_F_REQUEST | NLM_F_ACK | flags);
    h->nlmsg_seq = seq;
    struct genlmsghdr *g = (struct genlmsghdr *)(m->buf + NLMSG_HDRLEN);
    g->cmd = (uint8_t)cmd;
    g->version = 1;
    m->len = NLMSG_HDRLEN + GENL_HDRLEN;
    m->nnest = 0;
}

void nl_msg(nlmsg_t *m, const nl_t *nl, int cmd, int flags) { msg_hdr(m, nl->family, flags, 0, cmd); }

void nl_put(nlmsg_t *m, int type, const void *data, int len) {
    int total = NLA_HDRLEN + len;
    if (m->len + ALIGN4(total) > (int)sizeof(m->buf)) return;
    struct nlattr *a = (struct nlattr *)(m->buf + m->len);
    a->nla_type = (uint16_t)type;
    a->nla_len = (uint16_t)total;
    if (len) memcpy(NLA_DATA(a), data, (size_t)len);
    memset(m->buf + m->len + total, 0, (size_t)(ALIGN4(total) - total));
    m->len += ALIGN4(total);
}
void nl_put_u32(nlmsg_t *m, int type, uint32_t v) { nl_put(m, type, &v, 4); }
void nl_put_u16(nlmsg_t *m, int type, uint16_t v) { nl_put(m, type, &v, 2); }
void nl_put_flag(nlmsg_t *m, int type) { nl_put(m, type, NULL, 0); }
void nl_nest_start(nlmsg_t *m, int type) {
    if (m->nnest >= 4) return;
    m->nest[m->nnest++] = m->len;
    nl_put(m, type | NLA_F_NESTED, NULL, 0);
}
void nl_nest_end(nlmsg_t *m) {
    if (!m->nnest) return;
    int at = m->nest[--m->nnest];
    ((struct nlattr *)(m->buf + at))->nla_len = (uint16_t)(m->len - at);
}

static int sock_open(void) {
    int fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_GENERIC);
    if (fd < 0) return -1;
    struct sockaddr_nl sa = { .nl_family = AF_NETLINK };
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) { close(fd); return -1; }
    int one = 1;
    setsockopt(fd, SOL_NETLINK, NETLINK_EXT_ACK, &one, sizeof(one));
    int big = 1 << 20;
    setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &big, sizeof(big));
    return fd;
}

/* Bitta so'rovni yuborib javoblarni o'qish (umumiy). */
static int transact(int fd, uint32_t seq, nlmsg_t *m, nl_cb cb, void *arg, int family_reply) {
    struct nlmsghdr *h = (struct nlmsghdr *)m->buf;
    h->nlmsg_len = (uint32_t)m->len;
    h->nlmsg_seq = seq;
    struct sockaddr_nl to = { .nl_family = AF_NETLINK };
    if (sendto(fd, m->buf, (size_t)m->len, 0, (struct sockaddr *)&to, sizeof(to)) < 0) return -errno;
    static char rb[65536];
    for (;;) {
        struct pollfd p = { .fd = fd, .events = POLLIN };
        if (poll(&p, 1, 5000) <= 0) return -ETIMEDOUT;
        ssize_t n = recv(fd, rb, sizeof(rb), 0);
        if (n < 0) { if (errno == EINTR || errno == ENOBUFS) continue; return -errno; }
        for (struct nlmsghdr *r = (struct nlmsghdr *)rb; NLMSG_OK(r, (unsigned)n); r = NLMSG_NEXT(r, n)) {
            if (r->nlmsg_seq != seq) continue;
            if (r->nlmsg_type == NLMSG_ERROR) {
                struct nlmsgerr *e = NLMSG_DATA(r);
                return e->error; /* 0 — ACK */
            }
            if (r->nlmsg_type == NLMSG_DONE) return 0;
            if (r->nlmsg_type == family_reply || family_reply < 0) {
                struct genlmsghdr *g = NLMSG_DATA(r);
                struct nlattr *tb[NL80211_ATTR_MAX + 1];
                nl_parse(tb, NL80211_ATTR_MAX, (char *)g + GENL_HDRLEN, (int)(r->nlmsg_len - NLMSG_HDRLEN - GENL_HDRLEN));
                if (cb) cb(arg, g->cmd, tb);
            }
        }
    }
}

typedef struct { int family; int scan, mlme; } fam_t;

static void fam_cb(void *arg, int cmd, struct nlattr **tb) {
    (void)cmd;
    fam_t *f = arg;
    /* CTRL_ATTR_* raqamlari kichik: tb ni ctrl atributlari sifatida o'qiymiz */
    if (tb[CTRL_ATTR_FAMILY_ID]) f->family = *(uint16_t *)NLA_DATA(tb[CTRL_ATTR_FAMILY_ID]);
    if (tb[CTRL_ATTR_MCAST_GROUPS]) {
        struct nlattr *g = NLA_DATA(tb[CTRL_ATTR_MCAST_GROUPS]);
        int len = NLA_LEN(tb[CTRL_ATTR_MCAST_GROUPS]);
        while (len >= (int)sizeof(*g) && g->nla_len >= sizeof(*g) && g->nla_len <= len) {
            struct nlattr *gt[CTRL_ATTR_MCAST_GRP_MAX + 1];
            nl_parse(gt, CTRL_ATTR_MCAST_GRP_MAX, NLA_DATA(g), NLA_LEN(g));
            if (gt[CTRL_ATTR_MCAST_GRP_NAME] && gt[CTRL_ATTR_MCAST_GRP_ID]) {
                const char *name = NLA_DATA(gt[CTRL_ATTR_MCAST_GRP_NAME]);
                uint32_t id = nla_u32(gt[CTRL_ATTR_MCAST_GRP_ID]);
                if (!strcmp(name, "scan")) f->scan = (int)id;
                if (!strcmp(name, "mlme")) f->mlme = (int)id;
            }
            int step = ALIGN4(g->nla_len);
            len -= step;
            g = (struct nlattr *)((char *)g + step);
        }
    }
}

int nl_open(nl_t *nl) {
    memset(nl, 0, sizeof(*nl));
    nl->fd = sock_open();
    nl->ev = sock_open();
    if (nl->fd < 0 || nl->ev < 0) return -1;
    nlmsg_t m;
    msg_hdr(&m, GENL_ID_CTRL, 0, 0, CTRL_CMD_GETFAMILY);
    nl_put(&m, CTRL_ATTR_FAMILY_NAME, "nl80211", 8);
    fam_t f = { 0 };
    int r = transact(nl->fd, ++nl->seq, &m, fam_cb, &f, GENL_ID_CTRL);
    if (r < 0 || !f.family) return -1;
    nl->family = f.family;
    if (f.scan) setsockopt(nl->ev, SOL_NETLINK, NETLINK_ADD_MEMBERSHIP, &f.scan, sizeof(f.scan));
    if (f.mlme) setsockopt(nl->ev, SOL_NETLINK, NETLINK_ADD_MEMBERSHIP, &f.mlme, sizeof(f.mlme));
    return 0;
}

int nl_request(nl_t *nl, nlmsg_t *m, nl_cb cb, void *arg) {
    return transact(nl->fd, ++nl->seq, m, cb, arg, nl->family);
}

int nl_event(nl_t *nl, nl_cb cb, void *arg) {
    static char rb[65536];
    ssize_t n = recv(nl->ev, rb, sizeof(rb), MSG_DONTWAIT);
    if (n <= 0) return 0;
    for (struct nlmsghdr *r = (struct nlmsghdr *)rb; NLMSG_OK(r, (unsigned)n); r = NLMSG_NEXT(r, n)) {
        if (r->nlmsg_type != nl->family) continue;
        struct genlmsghdr *g = NLMSG_DATA(r);
        struct nlattr *tb[NL80211_ATTR_MAX + 1];
        nl_parse(tb, NL80211_ATTR_MAX, (char *)g + GENL_HDRLEN, (int)(r->nlmsg_len - NLMSG_HDRLEN - GENL_HDRLEN));
        cb(arg, g->cmd, tb);
    }
    return 1;
}
