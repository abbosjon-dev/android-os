/* Nur OS — netd va wifid uchun umumiy tarmoq funksiyalari. */
#ifndef NUR_NETLIB_H
#define NUR_NETLIB_H

#include <stdint.h>

extern int ioc;             /* ioctl uchun AF_INET soket (main ochadi) */
extern const char *log_tag; /* jurnal prefiksi */

typedef struct {
    int type;
    uint32_t ip, mask, router, dns, server;
    uint32_t lease;
} lease_t;

enum { DHCPDISCOVER = 1, DHCPOFFER, DHCPREQUEST, DHCPDECLINE, DHCPACK, DHCPNAK };

void logmsg(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
int if_set_flags(const char *ifn, int up);
int if_set_addr(const char *ifn, unsigned long req, uint32_t addr);
int if_mac(const char *ifn, uint8_t mac[6]);
int add_default_route(const char *ifn, uint32_t gw);
int carrier(const char *ifn);
int is_wireless(const char *ifn);
void clear_addr(const char *ifn);
void ip_str(uint32_t a, char *out);
/* DHCP: DISCOVER → OFFER → REQUEST → ACK. 0 — muvaffaqiyat. */
int dhcp(const char *ifn, const uint8_t mac[6], lease_t *l, int attempts);
/* IP, niqob va (route bo'lsa) standart marshrutni o'rnatadi. */
void configure(const char *ifn, const lease_t *l, int route);
void write_resolv(uint32_t dns);

#endif
