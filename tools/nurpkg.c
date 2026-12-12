/* Nur OS — ilova paketlarini yasash vositasi (kompyuterda ishlaydi).
 *
 *   nurpkg keygen <kalit.pem>                                  — muallif kaliti (ECDSA P-256)
 *   nurpkg build <manifest> <ilova> <kalit.pem> <chiqish.nurpkg> [arch] [res_papka]
 *   nurpkg info <fayl.nurpkg>
 *   nurpkg index <papka> [ombor_kaliti.pem] [kun]              — do'kon uchun index.txt (+ index.txt.sig)
 *   nurpkg fingerprint <kalit.pem | fayl.nurpkg>               — to'liq barmoq izi (ishonchli ro'yxat uchun)
 *
 * Kalitni yo'qotmang: ilovaning keyingi versiyalari ham shu kalit bilan imzolanishi kerak.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "../system/pkg/pkgfmt.h"

static char *slurp(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); return NULL; }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = malloc((size_t)n + 1);
    if (!buf || fread(buf, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(buf); return NULL; }
    fclose(f);
    buf[n] = 0;
    *len = (size_t)n;
    return buf;
}

static int cmp_str(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static int do_index(const char *dir, const char *repo_key, int days) {
    DIR *d = opendir(dir);
    if (!d) { perror(dir); return 1; }
    char *names[256];
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) && n < 256) {
        size_t l = strlen(e->d_name);
        if (l > 7 && !strcmp(e->d_name + l - 7, ".nurpkg")) names[n++] = strdup(e->d_name);
    }
    closedir(d);
    qsort(names, (size_t)n, sizeof(names[0]), cmp_str);
    char out_path[1024];
    snprintf(out_path, sizeof(out_path), "%s/index.txt", dir);
    FILE *out = fopen(out_path, "w");
    if (!out) { perror(out_path); return 1; }
    fprintf(out, "# Nur OS ilovalar ombori: id|nomi|versiya|versiya_kodi|fayl|hajm|ruxsatlar|rang1|rang2|belgi|tavsif|sha256|muallif_kaliti\n");
    fprintf(out, "#expires=%lld\n", (long long)time(NULL) + (long long)days * 86400);
    for (int i = 0; i < n; i++) {
        char path[1024], err[160];
        snprintf(path, sizeof(path), "%s/%s", dir, names[i]);
        pkgfile_t p;
        manifest_t m;
        if (pkg_read(path, &p, err, sizeof(err)) < 0 || pkg_verify(&p, err, sizeof(err)) < 0 ||
            manifest_parse(p.manifest, p.manifest_len, &m, err, sizeof(err)) < 0) {
            fprintf(stderr, "!! %s: %s\n", names[i], err);
            pkg_free(&p);
            continue;
        }
        for (char *c = m.description; *c; c++) if (*c == '|' || *c == '\n') *c = ' ';
        char sha[65], fp[65];
        pkg_file_sha256(path, sha);
        pkg_fingerprint_full(p.pub, p.pub_len, fp);
        fprintf(out, "%s|%s|%s|%d|%s|%zu|%s|#%06x|#%06x|%s|%s|%s|%s\n", m.id, m.name, m.version, m.version_code, names[i],
                p.len, (m.perms & 1u) ? "internet" : "", m.c1 & 0xFFFFFF, m.c2 & 0xFFFFFF, m.icon_text, m.description,
                sha, fp);
        printf("  %s %s (%s)\n", m.id, m.version, names[i]);
        pkg_free(&p);
        free(names[i]);
    }
    fclose(out);
    if (repo_key) {
        char err[160];
        if (pkg_index_sign(out_path, repo_key, err, sizeof(err)) < 0) { fprintf(stderr, "nurpkg: %s\n", err); return 1; }
        printf("  imzo: %s.sig (%d kun amal qiladi)\n", out_path, days);
    }
    return 0;
}

int main(int argc, char **argv) {
    char err[160];
    if (argc == 3 && !strcmp(argv[1], "keygen")) {
        if (pkg_keygen(argv[2], err, sizeof(err)) < 0) { fprintf(stderr, "nurpkg: %s\n", err); return 1; }
        printf("Kalit yaratildi: %s (uni maxfiy saqlang)\n", argv[2]);
        return 0;
    }
    if (argc >= 6 && argc <= 8 && !strcmp(argv[1], "build")) {
        size_t ml, al;
        char *man = slurp(argv[2], &ml), *app = slurp(argv[3], &al);
        if (!man || !app) return 1;
        if (argc >= 7 && argv[6][0]) { /* arxitekturani manifestga qo'shamiz */
            char *m2 = malloc(ml + 64);
            ml = (size_t)sprintf(m2, "%s%sarch=%s\n", man, (ml && man[ml - 1] != '\n') ? "\n" : "", argv[6]);
            free(man);
            man = m2;
        }
        unsigned char *res = NULL;
        size_t rl = 0;
        if (argc == 8 && pkg_res_build(argv[7], &res, &rl, err, sizeof(err)) < 0) {
            fprintf(stderr, "nurpkg: %s\n", err);
            return 1;
        }
        if (pkg_write(argv[5], man, ml, (unsigned char *)app, al, res, rl, argv[4], err, sizeof(err)) < 0) {
            fprintf(stderr, "nurpkg: %s\n", err);
            return 1;
        }
        if (rl) printf("Paket tayyor: %s (resurslar: %d ta fayl, %zu bayt)\n", argv[5], (int)(res[4] | res[5] << 8), rl);
        else printf("Paket tayyor: %s\n", argv[5]);
        free(res);
        return 0;
    }
    if (argc == 3 && !strcmp(argv[1], "info")) {
        pkgfile_t p;
        manifest_t m;
        if (pkg_read(argv[2], &p, err, sizeof(err)) < 0 || pkg_verify(&p, err, sizeof(err)) < 0 ||
            manifest_parse(p.manifest, p.manifest_len, &m, err, sizeof(err)) < 0) {
            fprintf(stderr, "nurpkg: %s\n", err);
            return 1;
        }
        char fp[40];
        pkg_fingerprint(p.pub, p.pub_len, fp, sizeof(fp));
        printf("%.*s-- ilova: %zu bayt, imzo to'g'ri, kalit: %s\n", (int)p.manifest_len, p.manifest, p.app_len, fp);
        size_t off = 0, dl;
        const char *nm;
        int nl;
        const unsigned char *data;
        while (p.res_len && pkg_res_next(p.res, p.res_len, &off, &nm, &nl, &data, &dl) == 1)
            printf("   res/%.*s  %zu bayt\n", nl, nm, dl);
        pkg_free(&p);
        return 0;
    }
    if (argc >= 3 && argc <= 5 && !strcmp(argv[1], "index"))
        return do_index(argv[2], argc >= 4 ? argv[3] : NULL, argc == 5 ? atoi(argv[4]) : 90);
    if (argc == 3 && !strcmp(argv[1], "fingerprint")) {
        size_t l = strlen(argv[2]);
        char fp[65];
        if (l > 7 && !strcmp(argv[2] + l - 7, ".nurpkg")) {
            pkgfile_t p;
            if (pkg_read(argv[2], &p, err, sizeof(err)) < 0) { fprintf(stderr, "nurpkg: %s\n", err); return 1; }
            pkg_fingerprint_full(p.pub, p.pub_len, fp);
            pkg_free(&p);
        } else if (pkg_pubkey_fingerprint(argv[2], fp, err, sizeof(err)) < 0) {
            fprintf(stderr, "nurpkg: %s\n", err);
            return 1;
        }
        printf("%s\n", fp);
        return 0;
    }
    fprintf(stderr,
            "foydalanish:\n"
            "  nurpkg keygen <kalit.pem>\n"
            "  nurpkg build <manifest> <ilova> <kalit.pem> <chiqish.nurpkg> [arch] [res_papka]\n"
            "  nurpkg info <fayl.nurpkg>\n"
            "  nurpkg index <papka> [ombor_kaliti.pem] [kun]\n"
            "  nurpkg fingerprint <kalit.pem | fayl.nurpkg>\n");
    return 2;
}
