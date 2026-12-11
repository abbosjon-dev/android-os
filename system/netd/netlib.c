/* Nur OS — netd va wifid uchun umumiy tarmoq funksiyalari (interfeys, DHCP mijozi). */
#define _GNU_SOURCE
#include "netlib.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <net/route.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

int ioc = -1; /* ioctl uchun soket */
const char *log_tag = "netd";

typedef struct __attribute__((packed)) {
    uint8_t op, htype, hlen, hops;
    uint32_t xid;
    uint16_t secs, flags;
    uint32_t ciaddr, yiaddr, siaddr, giaddr;
    uint8_t chaddr[16];
    char sname[64];
    char file[128];
    uint32_t magic;
    uint8_t options[312];
} dhcp_t;


void logmsg(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "%s: ", log_tag);
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
}

/* ---------------- Interfeys ---------------- */

int if_set_flags(const char *ifn, int up) {
    struct ifreq r = { 0 };
    snprintf(r.ifr_name, IFNAMSIZ, "%s", ifn);
    if (ioctl(ioc, SIOCGIFFLAGS, &r) < 0) return -1;
    if (up) r.ifr_flags |= IFF_UP | IFF_RUNNING;
    else r.ifr_flags &= ~IFF_UP;
    return ioctl(ioc, SIOCSIFFLAGS, &r);
}

int if_set_addr(const char *ifn, unsigned long req, uint32_t addr) {
    struct ifreq r = { 0 };
    snprintf(r.ifr_name, IFNAMSIZ, "%s", ifn);
    struct sockaddr_in *sa = (struct sockaddr_in *)&r.ifr_addr;
    sa->sin_family = AF_INET;
    sa->sin_addr.s_addr = addr;
    return ioctl(ioc, req, &r);
}

int if_mac(const char *ifn, uint8_t mac[6]) {
    struct ifreq r = { 0 };
    snprintf(r.ifr_name, IFNAMSIZ, "%s", ifn);
    if (ioctl(ioc, SIOCGIFHWADDR, &r) < 0) return -1;
    memcpy(mac, r.ifr_hwaddr.sa_data, 6);
    return 0;
}

int add_default_route(const char *ifn, uint32_t gw) {
    struct rtentry rt;
    memset(&rt, 0, sizeof(rt));
    struct sockaddr_in *dst = (struct sockaddr_in *)&rt.rt_dst, *g = (struct sockaddr_in *)&rt.rt_gateway,
                       *m = (struct sockaddr_in *)&rt.rt_genmask;
    dst->sin_family = g->sin_family = m->sin_family = AF_INET;
    g->sin_addr.s_addr = gw;
    rt.rt_flags = RTF_UP | RTF_GATEWAY;
    rt.rt_dev = (char *)ifn;
    if (ioctl(ioc, SIOCADDRT, &rt) < 0 && errno != EEXIST) return -1;
    return 0;
}

int carrier(const char *ifn) {
    char path[128], v = '0';
    snprintf(path, sizeof(path), "/sys/class/net/%s/carrier", ifn);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    if (read(fd, &v, 1) != 1) v = '0';
    close(fd);
    return v == '1';
}

/* ---------------- Holat fayli ---------------- */

void ip_str(uint32_t a, char *out) { inet_ntop(AF_INET, &a, out, 16); }

/* ---------------- DHCP ---------------- */

static int build(dhcp_t *p, int type, uint32_t xid, const uint8_t mac[6], uint32_t req_ip, uint32_t server) {
    memset(p, 0, sizeof(*p));
    p->op = 1;
    p->htype = 1;
    p->hlen = 6;
    p->xid = xid;
    p->flags = htons(0x8000); /* javobni broadcast qilib yuboring (bizda hali IP yo'q) */
    memcpy(p->chaddr, mac, 6);
    p->magic = htonl(0x63825363);
    uint8_t *o = p->options;
    *o++ = 53; *o++ = 1; *o++ = (uint8_t)type;
    if (req_ip) { *o++ = 50; *o++ = 4; memcpy(o, &req_ip, 4); o += 4; }
    if (server) { *o++ = 54; *o++ = 4; memcpy(o, &server, 4); o += 4; }
    *o++ = 55; *o++ = 5; *o++ = 1; *o++ = 3; *o++ = 6; *o++ = 51; *o++ = 54; /* so'raladigan parametrlar */
    *o++ = 12; *o++ = 3; memcpy(o, "nur", 3); o += 3;                         /* qurilma nomi */
    *o++ = 255;
    return (int)(o - (uint8_t *)p);
}

static int parse(const dhcp_t *p, int len, uint32_t xid, lease_t *l) {
    if (len < 240 || p->op != 2 || p->xid != xid || p->magic != htonl(0x63825363)) return -1;
    memset(l, 0, sizeof(*l));
    l->ip = p->yiaddr;
    const uint8_t *o = p->options, *end = (const uint8_t *)p + len;
    while (o < end && *o != 255) {
        if (*o == 0) { o++; continue; }
        if (o + 2 > end) break;
        uint8_t code = o[0], ol = o[1];
        const uint8_t *v = o + 2;
        if (v + ol > end) break;
        switch (code) {
        case 53: if (ol >= 1) l->type = v[0]; break;
        case 1: if (ol >= 4) memcpy(&l->mask, v, 4); break;
        case 3: if (ol >= 4) memcpy(&l->router, v, 4); break;
        case 6: if (ol >= 4) memcpy(&l->dns, v, 4); break;
        case 54: if (ol >= 4) memcpy(&l->server, v, 4); break;
        case 51: if (ol >= 4) { uint32_t t; memcpy(&t, v, 4); l->lease = ntohl(t); } break;
        }
        o = v + ol;
    }
    return l->type ? 0 : -1;
}

static int open_dhcp_socket(const char *ifn) {
    int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (s < 0) return -1;
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, &one, sizeof(one));
    setsockopt(s, SOL_SOCKET, SO_BINDTODEVICE, ifn, (socklen_t)strlen(ifn) + 1);
    struct sockaddr_in sa = { .sin_family = AF_INET, .sin_port = htons(68), .sin_addr.s_addr = INADDR_ANY };
    if (bind(s, (struct sockaddr *)&sa, sizeof(sa)) < 0) { close(s); return -1; }
    return s;
}

/* Xabar yuborib, kerakli turdagi javobni kutadi. */
static int exchange(int s, dhcp_t *out, int out_len, uint32_t xid, int want, lease_t *l, int timeout_ms) {
    struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = htons(67), .sin_addr.s_addr = INADDR_BROADCAST };
    if (sendto(s, out, (size_t)out_len, 0, (struct sockaddr *)&to, sizeof(to)) < 0) return -1;
    struct timespec t0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (;;) {
        struct timespec t;
        clock_gettime(CLOCK_MONOTONIC, &t);
        int left = timeout_ms - (int)((t.tv_sec - t0.tv_sec) * 1000 + (t.tv_nsec - t0.tv_nsec) / 1000000);
        if (left <= 0) return -1;
        struct pollfd pf = { .fd = s, .events = POLLIN };
        if (poll(&pf, 1, left) <= 0) return -1;
        dhcp_t in;
        ssize_t n = recv(s, &in, sizeof(in), 0);
        if (n <= 0) continue;
        if (parse(&in, (int)n, xid, l) == 0 && (l->type == want || l->type == DHCPNAK)) return l->type;
    }
}

int dhcp(const char *ifn, const uint8_t mac[6], lease_t *l, int attempts) {
    int s = open_dhcp_socket(ifn);
    if (s < 0) { logmsg("DHCP soketi ochilmadi: %s", strerror(errno)); return -1; }
    uint32_t xid = (uint32_t)time(NULL) ^ ((uint32_t)mac[5] << 24) ^ (uint32_t)getpid();
    dhcp_t p;
    int ok = -1;
    for (int attempt = 0; attempt < attempts && ok < 0; attempt++) {
        int len = build(&p, DHCPDISCOVER, xid, mac, 0, 0);
        lease_t offer;
        if (exchange(s, &p, len, xid, DHCPOFFER, &offer, 2000 << (attempt < 3 ? attempt : 3)) != DHCPOFFER) continue;
        char ip[16];
        ip_str(offer.ip, ip);
        logmsg("taklif: %s", ip);
        len = build(&p, DHCPREQUEST, xid, mac, offer.ip, offer.server);
        int r = exchange(s, &p, len, xid, DHCPACK, l, 3000);
        if (r == DHCPACK) {
            if (!l->ip) l->ip = offer.ip;
            if (!l->mask) l->mask = offer.mask ? offer.mask : htonl(0xFFFFFF00);
            if (!l->router) l->router = offer.router;
            if (!l->dns) l->dns = offer.dns;
            if (!l->lease) l->lease = offer.lease ? offer.lease : 3600;
            ok = 0;
        } else if (r == DHCPNAK) {
            logmsg("server rad etdi (NAK), qaytadan");
        }
    }
    close(s);
    return ok;
}

void configure(const char *ifn, const lease_t *l, int route) {
    if_set_addr(ifn, SIOCSIFADDR, l->ip);
    if_set_addr(ifn, SIOCSIFNETMASK, l->mask);
    if_set_addr(ifn, SIOCSIFBRDADDR, (l->ip & l->mask) | ~l->mask);
    if (route && l->router && add_default_route(ifn, l->router) < 0) logmsg("marshrut qo'shilmadi: %s", strerror(errno));
}

void write_resolv(uint32_t dns) {
    if (!dns) return;
    char d[16];
    ip_str(dns, d);
    FILE *f = fopen("/etc/resolv.conf.tmp", "w");
    if (!f) return;
    fprintf(f, "nameserver %s\n", d);
    fclose(f);
    rename("/etc/resolv.conf.tmp", "/etc/resolv.conf");
}

/* Interfeysdagi IPv4 manzilni olib tashlaydi (0.0.0.0). */
void clear_addr(const char *ifn) { if_set_addr(ifn, SIOCSIFADDR, 0); }

int is_wireless(const char *ifn) {
    char path[300];
    snprintf(path, sizeof(path), "/sys/class/net/%s/phy80211", ifn);
    return access(path, F_OK) == 0;
}

