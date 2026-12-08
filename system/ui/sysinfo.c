/* Nur OS — tizim ma'lumotlari. */
#include "sysinfo.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <sys/utsname.h>
#include <unistd.h>

int sys_meminfo(meminfo_t *m) {
    FILE *f = fopen("/proc/meminfo", "r");
    if (!f) return -1;
    char line[256];
    m->total_kb = m->available_kb = 0;
    while (fgets(line, sizeof(line), f)) {
        sscanf(line, "MemTotal: %ld kB", &m->total_kb);
        sscanf(line, "MemAvailable: %ld kB", &m->available_kb);
    }
    fclose(f);
    return 0;
}

double sys_uptime(void) {
    FILE *f = fopen("/proc/uptime", "r");
    double up = 0;
    if (f) {
        if (fscanf(f, "%lf", &up) != 1) up = 0;
        fclose(f);
    }
    return up;
}

int sys_cpu_count(void) {
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    return n > 0 ? (int)n : 1;
}

void sys_cpu_model(char *buf, size_t len) {
    snprintf(buf, len, "Noma'lum");
    FILE *f = fopen("/proc/cpuinfo", "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "model name", 10) == 0 || strncmp(line, "Hardware", 8) == 0) {
            char *p = strchr(line, ':');
            if (!p) continue;
            p++;
            while (*p == ' ' || *p == '\t') p++;
            p[strcspn(p, "\n")] = 0;
            snprintf(buf, len, "%s", p);
            break;
        }
    }
    fclose(f);
}

float sys_cpu_usage(void) {
    static unsigned long long prev_total, prev_idle;
    FILE *f = fopen("/proc/stat", "r");
    if (!f) return 0;
    unsigned long long v[10] = { 0 };
    int n = fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu",
                   &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7], &v[8], &v[9]);
    fclose(f);
    if (n < 4) return 0;
    unsigned long long total = 0, idle = v[3] + v[4];
    for (int i = 0; i < 8; i++) total += v[i];
    float usage = 0;
    if (prev_total && total > prev_total)
        usage = 1.0f - (float)(idle - prev_idle) / (float)(total - prev_total);
    prev_total = total;
    prev_idle = idle;
    return usage < 0 ? 0 : (usage > 1 ? 1 : usage);
}

int sys_process_count(void) {
    DIR *d = opendir("/proc");
    if (!d) return 0;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)))
        if (isdigit((unsigned char)e->d_name[0])) n++;
    closedir(d);
    return n;
}

void sys_kernel(char *rel, size_t rlen, char *mach, size_t mlen) {
    struct utsname u;
    if (uname(&u) == 0) {
        snprintf(rel, rlen, "%s", u.release);
        snprintf(mach, mlen, "%s", u.machine);
    } else {
        snprintf(rel, rlen, "?");
        snprintf(mach, mlen, "?");
    }
}

int sys_battery_percent(void) {
    DIR *d = opendir("/sys/class/power_supply");
    if (!d) return -1;
    int pct = -1;
    struct dirent *e;
    while ((e = readdir(d)) && pct < 0) {
        if (e->d_name[0] == '.') continue;
        char path[512];
        snprintf(path, sizeof(path), "/sys/class/power_supply/%s/capacity", e->d_name);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        if (fscanf(f, "%d", &pct) != 1) pct = -1;
        fclose(f);
    }
    closedir(d);
    return pct;
}

void format_duration(double sec, char *buf, size_t len) {
    long s = (long)sec;
    long d = s / 86400, h = (s / 3600) % 24, m = (s / 60) % 60;
    if (d > 0) snprintf(buf, len, "%ld kun %ld soat", d, h);
    else if (h > 0) snprintf(buf, len, "%ld soat %ld daqiqa", h, m);
    else if (m > 0) snprintf(buf, len, "%ld daqiqa %ld soniya", m, s % 60);
    else snprintf(buf, len, "%ld soniya", s % 60);
}
