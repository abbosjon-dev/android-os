/* Nur OS — init (PID 1).
 *
 * Kernel ishga tushgach birinchi bajariladigan dastur:
 *   1. Asosiy fayl tizimlarini ulaydi (/proc, /sys, /dev, /tmp ...).
 *   2. Xizmatlarni ishga tushiradi (grafik qobiq, debug konsol).
 *   3. Xizmat to'xtab qolsa — qayta ishga tushiradi.
 *   4. Signallar orqali qayta yuklash / o'chirishni bajaradi:
 *        SIGUSR1 — qayta yuklash, SIGUSR2 yoki SIGTERM — o'chirish.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    const char *name;
    const char *argv[4];
    const char *tty;        /* stdin/stdout/stderr uchun qurilma */
    int optional;           /* fayl bo'lmasa — o'tkazib yuboriladi */
    pid_t pid;
    time_t started;
    int fails;
} service_t;

static service_t services[] = {
    { "netd",    { "/system/bin/netd", NULL },  "/dev/console", 1, 0, 0, 0 },
    { "wifid",   { "/system/bin/wifid", NULL }, "/dev/console", 1, 0, 0, 0 },
    { "testap",  { "/test/wifi-ap.sh", NULL },  "/dev/console", 1, 0, 0, 0 }, /* faqat NUR_TEST_WIFI=1 tasvirida */
    { "shell",   { "/system/bin/shell", NULL }, "/dev/console", 0, 0, 0, 0 },
    { "console", { "/bin/sh", NULL },           NULL,           1, 0, 0, 0 }, /* tty — console_tty() */
};
#define NSERVICES ((int)(sizeof(services) / sizeof(services[0])))

/* Seriya konsol qurilmasi: x86'da ttyS0, arm64 (virt) da ttyAMA0.
 * Kernel uni /sys/class/tty/console/active da ko'rsatadi (oxirgi so'z). */
static char console_dev[64] = "/dev/ttyS0";
static void console_tty(void) {
    FILE *f = fopen("/sys/class/tty/console/active", "r");
    char buf[128];
    if (!f) return;
    if (fgets(buf, sizeof(buf), f)) {
        buf[strcspn(buf, "\n")] = 0;
        char *last = strrchr(buf, ' ');
        last = last ? last + 1 : buf;
        if (*last && strncmp(last, "tty0", 4) != 0) snprintf(console_dev, sizeof(console_dev), "/dev/%.50s", last);
    }
    fclose(f);
}

static volatile sig_atomic_t pending_action; /* 0, 'r' (reboot), 'p' (poweroff) */

static void klog(const char *fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    int n = snprintf(buf, sizeof(buf), "<6>init: ");
    vsnprintf(buf + n, sizeof(buf) - (size_t)n, fmt, ap);
    va_end(ap);
    int fd = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
    if (fd >= 0) {
        (void)!write(fd, buf, strlen(buf));
        close(fd);
    } else {
        fprintf(stderr, "%s\n", buf + 3);
    }
}

static void do_mount(const char *src, const char *dst, const char *type, unsigned long flags, const char *data) {
    mkdir(dst, 0755);
    if (mount(src, dst, type, flags, data) < 0 && errno != EBUSY)
        klog("%s ulanmadi: %s", dst, strerror(errno));
}

static void mount_filesystems(void) {
    do_mount("proc", "/proc", "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL);
    do_mount("sysfs", "/sys", "sysfs", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL);
    do_mount("devtmpfs", "/dev", "devtmpfs", MS_NOSUID, "mode=0755");
    do_mount("devpts", "/dev/pts", "devpts", MS_NOSUID | MS_NOEXEC, "gid=5,mode=620");
    do_mount("tmpfs", "/dev/shm", "tmpfs", MS_NOSUID | MS_NODEV, "mode=1777");
    do_mount("tmpfs", "/tmp", "tmpfs", MS_NOSUID | MS_NODEV, "mode=1777");
    do_mount("tmpfs", "/run", "tmpfs", MS_NOSUID | MS_NODEV, "mode=0755");
    /* Android binder IPC (kelajakdagi tizim xizmatlari uchun). */
    do_mount("binder", "/dev/binderfs", "binder", 0, NULL);
}

/* /data — foydalanuvchi ma'lumotlari. Birinchi virtio diskda (ext4) saqlanadi;
 * disk bo'lmasa xotiradagi tmpfs ishlatiladi (qayta yuklashda o'chadi). */
#define DATA_DEV "/dev/vda"

static void mount_data(void) {
    mkdir("/data", 0771);
    for (int i = 0; i < 30 && access(DATA_DEV, F_OK) != 0; i++) usleep(100000);
    if (mount(DATA_DEV, "/data", "ext4", MS_NOSUID | MS_NODEV | MS_NOATIME, NULL) == 0) {
        klog("/data: %s (ext4) ulandi", DATA_DEV);
    } else {
        klog("/data: disk topilmadi (%s) — vaqtinchalik xotira ishlatiladi", strerror(errno));
        do_mount("tmpfs", "/data", "tmpfs", MS_NOSUID | MS_NODEV, "mode=0771");
    }
    mkdir("/data/system", 0755);
    mkdir("/data/app", 0711);  /* ilovalarning shaxsiy papkalari (shell yaratadi) */
}

static void on_signal(int sig) {
    if (sig == SIGUSR1 || sig == SIGINT) pending_action = 'r';
    else if (sig == SIGUSR2 || sig == SIGTERM) pending_action = 'p';
}

static void start(service_t *s) {
    if (access(s->argv[0], X_OK) != 0) {
        if (!s->optional) klog("%s: %s topilmadi", s->name, s->argv[0]);
        s->pid = -1;
        return;
    }
    pid_t pid = fork();
    if (pid < 0) {
        klog("%s: fork xatosi", s->name);
        return;
    }
    if (pid == 0) {
        sigset_t set;
        sigemptyset(&set);
        sigprocmask(SIG_SETMASK, &set, NULL);
        signal(SIGINT, SIG_DFL);
        signal(SIGTERM, SIG_DFL);
        signal(SIGUSR1, SIG_DFL);
        signal(SIGUSR2, SIG_DFL);
        setsid();
        int fd = open(s->tty, O_RDWR);
        if (fd < 0) fd = open("/dev/null", O_RDWR);
        if (fd >= 0) {
            dup2(fd, 0); dup2(fd, 1); dup2(fd, 2);
            if (fd > 2) close(fd);
        }
        /* Konsol uchun boshqaruvchi terminal (Ctrl-C ishlashi uchun). */
        if (!strncmp(s->tty, "/dev/tty", 8)) (void)!ioctl(0, TIOCSCTTY, 1);
        execv(s->argv[0], (char *const *)s->argv);
        _exit(127);
    }
    s->pid = pid;
    s->started = time(NULL);
    klog("%s ishga tushdi (pid %d)", s->name, pid);
}

static void shutdown_system(int action) {
    klog(action == 'r' ? "qayta yuklanmoqda..." : "o'chirilmoqda...");
    kill(-1, SIGTERM);
    for (int i = 0; i < 20; i++) {
        while (waitpid(-1, NULL, WNOHANG) > 0) {}
        usleep(50000);
    }
    kill(-1, SIGKILL);
    sync();
    if (umount("/data") < 0) umount2("/data", MNT_DETACH);
    sync();
    reboot(action == 'r' ? RB_AUTOBOOT : RB_POWER_OFF);
    for (;;) pause();
}

int main(void) {
    if (getpid() != 1) {
        fprintf(stderr, "init: faqat PID 1 sifatida ishlaydi\n");
        return 1;
    }
    umask(022);
    mount_filesystems();
    mount_data();

    setenv("PATH", "/system/bin:/bin:/sbin:/usr/bin", 1);
    setenv("HOME", "/data", 1);
    setenv("TZ", "<+05>-5", 1); /* Toshkent vaqti (UTC+5) */
    setenv("TERM", "linux", 1);
    (void)!sethostname("nur", 3);

    int fd = open("/dev/console", O_RDWR);
    if (fd >= 0) { dup2(fd, 0); dup2(fd, 1); dup2(fd, 2); if (fd > 2) close(fd); }

    klog("Nur OS ishga tushmoqda");

    /* Ctrl-Alt-Del kernel'da emas, bizda SIGINT bo'lib kelsin. */
    reboot(RB_DISABLE_CAD);
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigaction(SIGUSR1, &sa, NULL);
    sigaction(SIGUSR2, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);

    console_tty();
    for (int i = 0; i < NSERVICES; i++)
        if (!services[i].tty) services[i].tty = console_dev;
    for (int i = 0; i < NSERVICES; i++) start(&services[i]);

    for (;;) {
        if (pending_action) shutdown_system(pending_action);
        int status;
        pid_t pid = waitpid(-1, &status, 0);
        if (pid < 0) {
            if (errno == ECHILD) sleep(1);
            continue;
        }
        for (int i = 0; i < NSERVICES; i++) {
            service_t *s = &services[i];
            if (s->pid != pid) continue;
            klog("%s to'xtadi (holat %d)", s->name, status);
            /* Tez-tez yiqilayotgan xizmatni sekinlashtiramiz. */
            if (time(NULL) - s->started < 5) s->fails++;
            else s->fails = 0;
            if (s->fails > 3) sleep(s->fails > 10 ? 10 : (unsigned)s->fails);
            if (!pending_action) start(s);
        }
    }
}
