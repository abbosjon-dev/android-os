/* Nur OS — paket menejeri (qurilmada, root sifatida ishlaydi).
 *
 *   pkg install <fayl.nurpkg>   — tekshirib o'rnatish yoki yangilash
 *   pkg remove <id>             — ilovani va uning ma'lumotlarini o'chirish
 *   pkg list                    — o'rnatilgan ilovalar
 *   pkg info <fayl.nurpkg>      — paket haqida (o'rnatmasdan)
 *
 * O'rnatilgan ilovalar: /data/pkg/<id>/{manifest, app, cert.der, uid, res/}.
 * Muallif kaliti /system/etc/pkg/trusted ro'yxatida bo'lishi kerak; bo'lmasa faqat
 * Sozlamalarda "Noma'lum mualliflar" yoqilgan bo'lsa o'rnatiladi (sec_unknown_sources).
 * Oxirgi chiqqan qator — foydalanuvchiga ko'rsatiladigan natija (shell bildirishnomasi).
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../ui/perms.h"
#include "../ui/prefs.h"
#include "../ui/sandbox.h"
#include "pkgfmt.h"

static char err[160];

static void pkg_dir(char *buf, int len, const char *sub) {
    if (sub) snprintf(buf, (size_t)len, "%s/pkg/%s", data_dir(), sub);
    else snprintf(buf, (size_t)len, "%s/pkg", data_dir());
}

static int rm_cb(const char *path, const struct stat *st, int flag, struct FTW *ftw) {
    (void)st; (void)flag; (void)ftw;
    return remove(path);
}

static void rm_rf(const char *path) {
    struct stat st;
    if (lstat(path, &st) == 0) nftw(path, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
}

static int write_all(const char *path, const void *data, size_t len, mode_t mode) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, mode);
    if (fd < 0) return -1;
    size_t off = 0;
    while (off < len) {
        ssize_t n = write(fd, (const char *)data + off, len - off);
        if (n <= 0) { close(fd); return -1; }
        off += (size_t)n;
    }
    fchmod(fd, mode);
    int rc = fsync(fd);
    close(fd);
    return rc;
}

static long read_file(const char *path, char *buf, size_t len) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    size_t n = fread(buf, 1, len - 1, f);
    fclose(f);
    buf[n] = 0;
    return (long)n;
}

static void fsync_dir(const char *path) {
    int fd = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd >= 0) { fsync(fd); close(fd); }
}

/* Resurslarni <dir>/res/ ga yozish. Nomlar pkg_read'da tekshirilgan; baribir yangi fayl
 * (O_EXCL, havolaga ergashmasdan) sifatida yaratiladi. */
static int extract_res(const char *dir, const pkgfile_t *p) {
    if (!p->res_len) return 0;
    char base[700], path[900];
    snprintf(base, sizeof(base), "%s/res", dir);
    if (mkdir(base, 0755) < 0) return -1;
    size_t off = 0, dl;
    const char *name;
    int nl, r;
    const unsigned char *data;
    while ((r = pkg_res_next(p->res, p->res_len, &off, &name, &nl, &data, &dl)) == 1) {
        if (!pkg_res_name_ok(name, nl)) return -1;
        int bl = snprintf(path, sizeof(path), "%s/%.*s", base, nl, name);
        for (int i = (int)strlen(base) + 1; i < bl; i++) /* oraliq papkalar */
            if (path[i] == '/') {
                path[i] = 0;
                if (mkdir(path, 0755) < 0 && errno != EEXIST) return -1;
                path[i] = '/';
            }
        int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
        if (fd < 0) return -1;
        size_t o = 0;
        while (o < dl) {
            ssize_t n = write(fd, data + o, dl - o);
            if (n <= 0) { close(fd); return -1; }
            o += (size_t)n;
        }
        fchmod(fd, 0644);
        if (fsync(fd) < 0) { close(fd); return -1; }
        close(fd);
    }
    return r < 0 ? -1 : 0;
}

/* Yangi ilova uchun bo'sh uid (10100 dan boshlab). */
static int alloc_uid(void) {
    char root[512];
    pkg_dir(root, sizeof(root), NULL);
    int max = INSTALLED_UID_BASE - 1;
    DIR *d = opendir(root);
    struct dirent *e;
    while (d && (e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        char p[800], buf[32];
        snprintf(p, sizeof(p), "%s/%s/uid", root, e->d_name);
        if (read_file(p, buf, sizeof(buf)) > 0 && atoi(buf) > max) max = atoi(buf);
    }
    if (d) closedir(d);
    return max + 1;
}

static int check_elf(const pkgfile_t *p) {
    if (p->app_len < 64 || memcmp(p->app, "\177ELF", 4) != 0) return -1;
    unsigned machine = p->app[18] | p->app[19] << 8;
#if defined(__x86_64__)
    return machine == 62 ? 0 : -1;
#elif defined(__aarch64__)
    return machine == 183 ? 0 : -1;
#else
    return -1;
#endif
}

static int cmd_install(const char *file) {
    pkgfile_t p;
    manifest_t m;
    if (pkg_read(file, &p, err, sizeof(err)) < 0) goto fail;
    if (pkg_verify(&p, err, sizeof(err)) < 0) goto fail_free;
    if (manifest_parse(p.manifest, p.manifest_len, &m, err, sizeof(err)) < 0) goto fail_free;
    if (strcmp(m.arch, pkg_host_arch()) != 0) {
        snprintf(err, sizeof(err), "paket %s uchun, bu qurilma esa %s", m.arch, pkg_host_arch());
        goto fail_free;
    }
    if (check_elf(&p) < 0) { snprintf(err, sizeof(err), "ilova fayli bu protsessor uchun emas"); goto fail_free; }
    char dev[96] = "";
    int trusted = pkg_trusted(p.pub, p.pub_len, dev, sizeof(dev));
    if (!trusted && !prefs_get_int(PREF_UNKNOWN_SOURCES, 0)) {
        snprintf(err, sizeof(err), "muallif nomaʼlum (Sozlamalar → Ilovalar)");
        goto fail_free;
    }

    char root[512], dir[640], tmp[640], old[640], path[800], buf[8192];
    pkg_dir(root, sizeof(root), NULL);
    mkdirs(root);
    chmod(root, 0755);
    snprintf(dir, sizeof(dir), "%s/%s", root, m.id);
    snprintf(tmp, sizeof(tmp), "%s/.tmp-%s", root, m.id);
    snprintf(old, sizeof(old), "%s/.old-%s", root, m.id);

    int uid = 0, update = 0;
    struct stat st;
    if (stat(dir, &st) == 0) {
        update = 1;
        /* Yangilash: muallif kaliti bir xil va versiya eski emasligi shart */
        snprintf(path, sizeof(path), "%s/cert.der", dir);
        long n = read_file(path, buf, sizeof(buf));
        if (n != (long)p.pub_len || memcmp(buf, p.pub, p.pub_len) != 0) {
            snprintf(err, sizeof(err), "imzo mos kelmadi: yangi versiya boshqa kalit bilan imzolangan");
            goto fail_free;
        }
        manifest_t cur;
        char e2[64];
        snprintf(path, sizeof(path), "%s/manifest", dir);
        n = read_file(path, buf, sizeof(buf));
        if (n > 0 && manifest_parse(buf, (size_t)n, &cur, e2, sizeof(e2)) == 0 && m.version_code < cur.version_code) {
            snprintf(err, sizeof(err), "eski versiyani o'rnatib bo'lmaydi (%s < %s)", m.version, cur.version);
            goto fail_free;
        }
        snprintf(path, sizeof(path), "%s/uid", dir);
        if (read_file(path, buf, 32) > 0) uid = atoi(buf);
    }
    if (uid < INSTALLED_UID_BASE) uid = alloc_uid();

    rm_rf(tmp);
    if (mkdir(tmp, 0755) < 0) { snprintf(err, sizeof(err), "papka yaratilmadi: %s", strerror(errno)); goto fail_free; }
    int ok = 1;
    snprintf(path, sizeof(path), "%s/manifest", tmp);
    ok &= write_all(path, p.manifest, p.manifest_len, 0644) == 0;
    snprintf(path, sizeof(path), "%s/app", tmp);
    ok &= write_all(path, p.app, p.app_len, 0755) == 0;
    snprintf(path, sizeof(path), "%s/cert.der", tmp);
    ok &= write_all(path, p.pub, p.pub_len, 0644) == 0;
    snprintf(path, sizeof(path), "%s/uid", tmp);
    int ul = snprintf(buf, sizeof(buf), "%d\n", uid);
    ok &= write_all(path, buf, (size_t)ul, 0644) == 0;
    ok &= extract_res(tmp, &p) == 0;
    fsync_dir(tmp);
    if (!ok) { rm_rf(tmp); snprintf(err, sizeof(err), "fayllarni yozib bo'lmadi (disk to'lganmi?)"); goto fail_free; }

    rm_rf(old);
    if (update && rename(dir, old) < 0) { rm_rf(tmp); snprintf(err, sizeof(err), "yangilab bo'lmadi"); goto fail_free; }
    if (rename(tmp, dir) < 0) {
        if (update) rename(old, dir);
        rm_rf(tmp);
        snprintf(err, sizeof(err), "o'rnatib bo'lmadi: %s", strerror(errno));
        goto fail_free;
    }
    rm_rf(old);
    fsync_dir(root);
    char fp[40];
    pkg_fingerprint(p.pub, p.pub_len, fp, sizeof(fp));
    fprintf(stderr, "pkg: %s %s (uid %d, kalit %s, %s)\n", m.id, m.version, uid, fp, trusted ? dev : "nomaʼlum muallif");
    printf("%s %s %s\n", m.name, m.version, update ? "versiyasiga yangilandi" : "oʻrnatildi");
    pkg_free(&p);
    return 0;

fail_free:
    pkg_free(&p);
fail:
    printf("Oʻrnatilmadi: %s\n", err);
    return 1;
}

static int cmd_remove(const char *id) {
    if (!strchr(id, '.') || strchr(id, '/') || id[0] == '.') {
        printf("Tizim ilovasini oʻchirib boʻlmaydi\n");
        return 1;
    }
    char dir[640], data[640], buf[8192], name[64];
    pkg_dir(dir, sizeof(dir), id);
    struct stat st;
    if (stat(dir, &st) < 0) { printf("Ilova topilmadi: %s\n", id); return 1; }
    snprintf(name, sizeof(name), "%s", id);
    char path[800];
    snprintf(path, sizeof(path), "%s/manifest", dir);
    long n = read_file(path, buf, sizeof(buf));
    manifest_t m;
    if (n > 0 && manifest_parse(buf, (size_t)n, &m, err, sizeof(err)) == 0) snprintf(name, sizeof(name), "%s", m.name);
    rm_rf(dir);
    sandbox_app_dir(id, data, sizeof(data));
    rm_rf(data);
    perm_forget(id);
    char root[512];
    pkg_dir(root, sizeof(root), NULL);
    fsync_dir(root);
    printf("%s oʻchirildi\n", name);
    return 0;
}

static int cmd_list(void) {
    char root[512];
    pkg_dir(root, sizeof(root), NULL);
    DIR *d = opendir(root);
    struct dirent *e;
    int count = 0;
    while (d && (e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        char path[800], buf[8192], ubuf[32] = "?";
        snprintf(path, sizeof(path), "%s/%s/manifest", root, e->d_name);
        long n = read_file(path, buf, sizeof(buf));
        manifest_t m;
        if (n <= 0 || manifest_parse(buf, (size_t)n, &m, err, sizeof(err)) < 0) continue;
        snprintf(path, sizeof(path), "%s/%s/uid", root, e->d_name);
        read_file(path, ubuf, sizeof(ubuf));
        ubuf[strcspn(ubuf, "\n")] = 0;
        printf("%-28s %-16s %-8s uid %s%s\n", m.id, m.name, m.version, ubuf, m.perms ? "  [internet]" : "");
        count++;
    }
    if (d) closedir(d);
    if (!count) printf("O'rnatilgan ilova yo'q\n");
    return 0;
}

static int cmd_info(const char *file) {
    pkgfile_t p;
    manifest_t m;
    if (pkg_read(file, &p, err, sizeof(err)) < 0 || pkg_verify(&p, err, sizeof(err)) < 0 ||
        manifest_parse(p.manifest, p.manifest_len, &m, err, sizeof(err)) < 0) {
        printf("Xato: %s\n", err);
        pkg_free(&p);
        return 1;
    }
    char fp[40];
    pkg_fingerprint(p.pub, p.pub_len, fp, sizeof(fp));
    printf("%.*s", (int)p.manifest_len, p.manifest);
    char dev[96];
    int t = pkg_trusted(p.pub, p.pub_len, dev, sizeof(dev));
    printf("-- ilova: %zu bayt, imzo: to'g'ri, kalit: %s, muallif: %s\n", p.app_len, fp, t ? dev : "noma'lum (ishonchli ro'yxatda yo'q)");
    pkg_free(&p);
    return 0;
}

int main(int argc, char **argv) {
    umask(022);
    prefs_load();
    if (argc == 3 && !strcmp(argv[1], "install")) return cmd_install(argv[2]);
    if (argc == 3 && !strcmp(argv[1], "remove")) return cmd_remove(argv[2]);
    if (argc == 2 && !strcmp(argv[1], "list")) return cmd_list();
    if (argc == 3 && !strcmp(argv[1], "info")) return cmd_info(argv[2]);
    fprintf(stderr, "foydalanish:\n  pkg install <fayl.nurpkg>\n  pkg remove <id>\n  pkg list\n  pkg info <fayl.nurpkg>\n");
    return 2;
}
