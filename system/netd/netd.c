/* Nur OS — netd: tarmoq xizmati.
 *
 *   1. lo (127.0.0.1) ni yoqadi.
 *   2. Birinchi tarmoq kartasini (eth0) yoqadi va kabel ulanishini kutadi.
 *   3. DHCP (RFC 2131) orqali IP manzil, niqob, shlyuz va DNS oladi.
 *   4. Interfeys, marshrut va /etc/resolv.conf ni sozlaydi.
 *   5. Holatni /run/net/state ga yozadi (UI shu faylni o'qiydi).
 *   6. Ijara muddatining yarmida yangilaydi; kabel uzilsa — qaytadan boshlaydi.
 */
#define _GNU_SOURCE
#include "netlib.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <net/route.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define STATE_DIR  "/run/net"
#define STATE_FILE "/run/net/state"

/* Birinchi simli tarmoq kartasi (sysfs'da "device" bog'i borlar, Wi-Fi emas). */
static int find_iface(char *out, int len) {
    DIR *d = opendir("/sys/class/net");
    if (!d) return -1;
    struct dirent *e;
    int ok = -1;
    char best[IFNAMSIZ] = "";
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.' || !strcmp(e->d_name, "lo")) continue;
        char path[300];
        snprintf(path, sizeof(path), "/sys/class/net/%s/device", e->d_name);
        if (access(path, F_OK) != 0) continue;
        if (is_wireless(e->d_name)) continue; /* Wi-Fi'ni wifid boshqaradi */
        if (strlen(e->d_name) >= IFNAMSIZ) continue;
        if (!best[0] || strcmp(e->d_name, best) < 0) memcpy(best, e->d_name, strlen(e->d_name) + 1);
        ok = 0;
    }
    closedir(d);
    if (ok == 0) snprintf(out, (size_t)len, "%s", best);
    return ok;
}


/* ---------------- Holat fayli ---------------- */

static void write_state(const char *ifn, const uint8_t mac[6], const lease_t *l, int up) {
    mkdir(STATE_DIR, 0755);
    char ip[16] = "", mask[16] = "", gw[16] = "", dns[16] = "";
    if (up) { ip_str(l->ip, ip); ip_str(l->mask, mask); ip_str(l->router, gw); ip_str(l->dns, dns); }
    FILE *f = fopen(STATE_FILE ".tmp", "w");
    if (!f) return;
    fprintf(f, "up=%d\niface=%s\nmac=%02x:%02x:%02x:%02x:%02x:%02x\nip=%s\nmask=%s\ngw=%s\ndns=%s\nlease=%u\nsince=%ld\n",
            up, ifn, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], ip, mask, gw, dns, up ? l->lease : 0,
            (long)time(NULL));
    fclose(f);
    rename(STATE_FILE ".tmp", STATE_FILE);
    if (up) write_resolv(l->dns);
}

int main(void) {
    ioc = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (ioc < 0) { perror("netd: socket"); return 1; }

    /* lo — 127.0.0.1/8 */
    if_set_addr("lo", SIOCSIFADDR, htonl(INADDR_LOOPBACK));
    if_set_addr("lo", SIOCSIFNETMASK, htonl(0xFF000000));
    if_set_flags("lo", 1);

    char ifn[IFNAMSIZ];
    for (int i = 0; find_iface(ifn, sizeof(ifn)) < 0; i++) {
        if (i == 0) logmsg("tarmoq kartasi topilmadi, kutilmoqda...");
        sleep(2);
    }
    uint8_t mac[6] = { 0 };
    if_mac(ifn, mac);
    lease_t l = { 0 };
    write_state(ifn, mac, &l, 0);
    if_set_flags(ifn, 1);
    logmsg("%s (%02x:%02x:%02x:%02x:%02x:%02x)", ifn, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

    for (;;) {
        for (int i = 0; !carrier(ifn); i++) {
            if (i == 0) { logmsg("%s: kabel ulanmagan", ifn); write_state(ifn, mac, &l, 0); }
            sleep(1);
        }
        if (dhcp(ifn, mac, &l, 5) < 0) {
            logmsg("DHCP javob bermadi, 10 soniyadan keyin qayta urinish");
            write_state(ifn, mac, &l, 0);
            sleep(10);
            continue;
        }
        configure(ifn, &l, 1);
        write_state(ifn, mac, &l, 1);
        char ip[16], gw[16], dns[16];
        ip_str(l.ip, ip); ip_str(l.router, gw); ip_str(l.dns, dns);
        logmsg("ulandi: %s, shlyuz %s, DNS %s, ijara %u s", ip, gw, dns, l.lease);

        /* Ijara yarmida yangilash; kabel uzilsa darhol qayta boshlash */
        unsigned wait = l.lease / 2 > 30 ? l.lease / 2 : 30;
        for (unsigned t = 0; t < wait && carrier(ifn); t++) sleep(1);
        if (!carrier(ifn)) { clear_addr(ifn); write_state(ifn, mac, &l, 0); continue; }
    }
}
