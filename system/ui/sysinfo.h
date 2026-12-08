/* Nur OS — tizim ma'lumotlari (/proc va /sys orqali). */
#ifndef NUR_SYSINFO_H
#define NUR_SYSINFO_H

#include <stddef.h>

typedef struct {
    long total_kb, available_kb;
} meminfo_t;

int sys_meminfo(meminfo_t *m);
double sys_uptime(void);
int sys_cpu_count(void);
void sys_cpu_model(char *buf, size_t len);
/* CPU yuklanishi 0..1; oldingi chaqiruvdan beri o'rtacha. */
float sys_cpu_usage(void);
int sys_process_count(void);
void sys_kernel(char *release, size_t rlen, char *machine, size_t mlen);
/* Batareya foizi yoki -1 (batareya yo'q). */
int sys_battery_percent(void);
void format_duration(double seconds, char *buf, size_t len);

#endif
