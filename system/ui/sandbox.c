/* Nur OS — ilova jarayonlarini cheklash (sandbox).
 *
 * shell har bir ilovani fork() qilgandan keyin, exec'dan oldin shu funksiyani chaqiradi:
 *   1. Ilovaning shaxsiy papkasi: /data/app/<id> (egasi — ilova, 0700).
 *   2. "internet" ruxsati bo'lmasa — bo'sh tarmoq nom fazosi (faqat lo, tashqariga chiqib bo'lmaydi).
 *   3. Resurs cheklovlari (jarayonlar soni, core fayl yo'q).
 *   4. Root huquqlaridan voz kechish: alohida uid/gid (10000 + tartib raqami).
 *   5. no_new_privs + seccomp: xavfli tizim chaqiruvlari (mount, reboot, ptrace,
 *      modul yuklash, ...) EPERM bilan rad etiladi.
 */
#define _GNU_SOURCE
#include "sandbox.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sched.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "prefs.h"

#if defined(__x86_64__)
#define NUR_AUDIT_ARCH AUDIT_ARCH_X86_64
#elif defined(__aarch64__)
#define NUR_AUDIT_ARCH AUDIT_ARCH_AARCH64
#else
#error "seccomp: bu arxitektura qo'llab-quvvatlanmaydi"
#endif

#define DENY(nr)                                              \
    BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (nr), 0, 1),          \
    BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | (EPERM & SECCOMP_RET_DATA))

static int install_seccomp(void) {
    struct sock_filter f[] = {
        /* Faqat o'z arxitekturamizdagi chaqiruvlar (boshqa ABI orqali aylanib o'tishga yo'l yo'q). */
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, NUR_AUDIT_ARCH, 1, 0),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
#if defined(__x86_64__)
        BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, 0x40000000, 0, 1), /* x32 ABI */
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
        DENY(SYS_iopl), DENY(SYS_ioperm),
#endif
        DENY(SYS_mount), DENY(SYS_umount2), DENY(SYS_pivot_root), DENY(SYS_chroot),
        DENY(SYS_reboot), DENY(SYS_kexec_load), DENY(SYS_kexec_file_load),
        DENY(SYS_init_module), DENY(SYS_finit_module), DENY(SYS_delete_module),
        DENY(SYS_ptrace), DENY(SYS_process_vm_readv), DENY(SYS_process_vm_writev),
        DENY(SYS_swapon), DENY(SYS_swapoff), DENY(SYS_acct), DENY(SYS_quotactl),
        DENY(SYS_setns), DENY(SYS_unshare), DENY(SYS_bpf), DENY(SYS_perf_event_open),
        DENY(SYS_keyctl), DENY(SYS_add_key), DENY(SYS_request_key),
        DENY(SYS_settimeofday), DENY(SYS_clock_settime), DENY(SYS_clock_adjtime), DENY(SYS_adjtimex),
        DENY(SYS_sethostname), DENY(SYS_setdomainname), DENY(SYS_open_by_handle_at),
        DENY(SYS_userfaultfd), DENY(SYS_fanotify_init), DENY(SYS_syslog),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    };
    struct sock_fprog prog = { .len = (unsigned short)(sizeof(f) / sizeof(f[0])), .filter = f };
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) < 0) return -1;
    return prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &prog);
}

int sandbox_uid(int app_index) { return SANDBOX_UID_BASE + app_index; }

void sandbox_app_dir(const char *app_id, char *buf, int len) {
    snprintf(buf, (size_t)len, "%s/app/%s", data_dir(), app_id);
}

/* Eski joylashuvdan ko'chirish: /data/notes → /data/app/notes (v0.3 dan oldingi ma'lumotlar). */
void sandbox_migrate(void) {
    char old[512], dst[512], parent[512];
    snprintf(old, sizeof(old), "%s/notes", data_dir());
    sandbox_app_dir("notes", dst, sizeof(dst));
    snprintf(parent, sizeof(parent), "%s/app", data_dir());
    struct stat st;
    if (stat(old, &st) == 0 && S_ISDIR(st.st_mode) && stat(dst, &st) < 0) {
        mkdirs(parent);
        if (rename(old, dst) == 0) fprintf(stderr, "shell: %s → %s ko'chirildi\n", old, dst);
    }
}

void sandbox_media_init(void) {
    static const char *const sub[] = { "Yuklanmalar", "Hujjatlar", "Rasmlar" };
    char m[512], p[600];
    media_dir(m, sizeof(m));
    mkdirs(m);
    int root = geteuid() == 0;
    if (root) { if (chown(m, 0, MEDIA_GID) < 0) perror("sandbox: media chown"); chmod(m, 02770); }
    for (int i = 0; i < 3; i++) {
        snprintf(p, sizeof(p), "%s/%s", m, sub[i]);
        if (mkdir(p, 02770) == 0 && root) {
            if (chown(p, 0, MEDIA_GID) < 0) perror("sandbox: media chown");
            chmod(p, 02770);
        }
    }
}

/* Papka va undagi fayllarni (bir daraja) ilovaga berish. */
static void chown_tree(const char *dir, uid_t uid) {
    if (chown(dir, uid, uid) < 0) return;
    chmod(dir, 0700);
    /* Ilovalar hozircha ichki papka yaratmaydi — bir daraja yetarli. */
    int dfd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dfd < 0) return;
    DIR *d = fdopendir(dfd);
    if (!d) { close(dfd); return; }
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.' && (!e->d_name[1] || (e->d_name[1] == '.' && !e->d_name[2]))) continue;
        if (fchownat(dfd, e->d_name, uid, uid, AT_SYMLINK_NOFOLLOW) < 0) perror("sandbox: chown");
    }
    closedir(d);
}

int sandbox_enter(const char *app_id, int app_uid, unsigned perms) {
    if (geteuid() != 0) return 0; /* kompyuterda (root emas) — cheklovsiz */
    if (app_uid < SANDBOX_UID_BASE) return -1;
    uid_t uid = (uid_t)app_uid;

    /* 1. Shaxsiy papka */
    char dir[512], parent[512];
    snprintf(parent, sizeof(parent), "%s/app", data_dir());
    mkdirs(parent);
    chmod(parent, 0711); /* ichiga kirish mumkin, ro'yxatni ko'rib bo'lmaydi */
    sandbox_app_dir(app_id, dir, sizeof(dir));
    mkdir(dir, 0700);
    struct stat st;
    if (stat(dir, &st) == 0 && st.st_uid != uid) chown_tree(dir, uid);
    setenv("NUR_APP_DATA", dir, 1);
    setenv("HOME", dir, 1);
    if (chdir(dir) < 0) { /* muhim emas */ }

    /* 2. Tarmoq ruxsati */
    if (!(perms & PERM_INTERNET) && unshare(CLONE_NEWNET) < 0) {
        perror("sandbox: unshare(NET)");
        return -1;
    }

    /* 3. Resurslar */
    struct rlimit nproc = { 64, 64 }, core = { 0, 0 };
    setrlimit(RLIMIT_NPROC, &nproc);
    setrlimit(RLIMIT_CORE, &core);

    /* 4. Root'dan voz kechish (qaytib bo'lmaydi); umumiy xotira — qo'shimcha guruh orqali */
    gid_t media = MEDIA_GID;
    if (perms & PERM_STORAGE) {
        char m[512];
        media_dir(m, sizeof(m));
        setenv("NUR_MEDIA", m, 1);
        umask(007); /* guruhdagi boshqa ilovalar ham o'qiy/yoza olsin */
    }
    if (setgroups((perms & PERM_STORAGE) ? 1 : 0, &media) < 0 || setresgid(uid, uid, uid) < 0 || setresuid(uid, uid, uid) < 0) {
        perror("sandbox: setuid");
        return -1;
    }
    if (setuid(0) == 0) { fprintf(stderr, "sandbox: root qaytdi!\n"); return -1; }

    /* 5. seccomp */
    if (install_seccomp() < 0) {
        perror("sandbox: seccomp");
        return -1;
    }
    return 0;
}
