/* Nur OS — o'rnatilgan ilovalar ro'yxati. */
#include "pkgdb.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "../pkg/pkgfmt.h"
#include "image.h"
#include "prefs.h"

static int read_small(const char *path, char *buf, size_t len) {
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    size_t n = fread(buf, 1, len - 1, f);
    fclose(f);
    buf[n] = 0;
    return (int)n;
}

/* Paket ikonkalari (res/icon.png) — har yuklashda qayta dekodlamaslik uchun kesh.
 * Ikonka o'zgarganda (yangilanish) eskisi bo'shatilmaydi: boshqa ro'yxat nusxalari unga
 * ko'rsatkich saqlagan bo'lishi mumkin (yangilanishlar kam, hajmi kichik). */
#define ICON_MAX 256
static struct { char id[64]; long long mt; uint32_t *px; int w, h; } icons[PKGDB_MAX * 2];

static void load_icon(const char *root, const char *id, pkg_app_t *p) {
    char path[700];
    snprintf(path, sizeof(path), "%s/%s/res/icon.png", root, id);
    struct stat st;
    if (stat(path, &st) < 0 || !S_ISREG(st.st_mode) || st.st_size > (1 << 20)) return;
    long long mt = (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec;
    int slot = -1, n = (int)(sizeof(icons) / sizeof(icons[0]));
    for (int i = 0; i < n; i++) {
        if (!strcmp(icons[i].id, id)) {
            if (icons[i].mt == mt) {
                p->app.icon_px = icons[i].px;
                p->app.icon_w = icons[i].w;
                p->app.icon_h = icons[i].h;
                return;
            }
            slot = i;
            break;
        }
        if (slot < 0 && !icons[i].id[0]) slot = i;
    }
    if (slot < 0) return;
    FILE *f = fopen(path, "rb");
    if (!f) return;
    unsigned char *data = malloc((size_t)st.st_size + 1);
    size_t len = data ? fread(data, 1, (size_t)st.st_size, f) : 0;
    fclose(f);
    int w = 0, h = 0, ow, oh;
    uint32_t *px = len ? image_decode(data, len, ICON_MAX, ICON_MAX * ICON_MAX, &w, &h, &ow, &oh) : NULL;
    free(data);
    snprintf(icons[slot].id, sizeof(icons[slot].id), "%s", id);
    icons[slot].mt = mt;
    icons[slot].px = px;
    icons[slot].w = w;
    icons[slot].h = h;
    p->app.icon_px = px;
    p->app.icon_w = w;
    p->app.icon_h = h;
}

static int load_one(const char *root, const char *id, pkg_app_t *p) {
    char path[600], buf[8192], err[128];
    snprintf(path, sizeof(path), "%s/%s/manifest", root, id);
    int n = read_small(path, buf, sizeof(buf));
    manifest_t m;
    if (n <= 0 || manifest_parse(buf, (size_t)n, &m, err, sizeof(err)) < 0 || strcmp(m.id, id) != 0) return -1;
    memset(p, 0, sizeof(*p));
    snprintf(p->id, sizeof(p->id), "%s", m.id);
    snprintf(p->name, sizeof(p->name), "%s", m.name);
    snprintf(p->version, sizeof(p->version), "%s", m.version);
    snprintf(p->icon_text, sizeof(p->icon_text), "%s", m.icon_text[0] ? m.icon_text : "?");
    snprintf(p->description, sizeof(p->description), "%s", m.description);
    snprintf(p->exec, sizeof(p->exec), "%s/%s/app", root, id);
    p->version_code = m.version_code;
    snprintf(path, sizeof(path), "%s/%s/uid", root, id);
    char ub[32];
    if (read_small(path, ub, sizeof(ub)) <= 0 || atoi(ub) < 10000) return -1;
    p->app.uid = atoi(ub);
    p->app.perms = m.perms & 1u; /* paketlar faqat "internet" so'rashi mumkin */
    p->app.c1 = m.c1;
    p->app.c2 = m.c2;
    load_icon(root, id, p);
    return 0;
}

static void link_strings(pkg_app_t *p) {
    p->app.id = p->id;
    p->app.title = p->name;
    p->app.icon_text = p->icon_text;
    p->app.exec = p->exec;
    p->app.version = p->version;
}

static int cmp_pkg(const void *a, const void *b) {
    return strcmp(((const pkg_app_t *)a)->name, ((const pkg_app_t *)b)->name);
}

int pkgdb_load(pkg_app_t *out, int max) {
    char root[512];
    snprintf(root, sizeof(root), "%s/pkg", data_dir());
    DIR *d = opendir(root);
    if (!d) return 0;
    int n = 0;
    struct dirent *e;
    while (n < max && (e = readdir(d)))
        if (e->d_name[0] != '.' && load_one(root, e->d_name, &out[n]) == 0) n++;
    closedir(d);
    qsort(out, (size_t)n, sizeof(out[0]), cmp_pkg);
    for (int i = 0; i < n; i++) link_strings(&out[i]); /* qsort'dan keyin ko'rsatkichlar */
    return n;
}

int pkgdb_version(const char *id) {
    char root[512];
    snprintf(root, sizeof(root), "%s/pkg", data_dir());
    static pkg_app_t p;
    if (strchr(id, '/') || id[0] == '.' || load_one(root, id, &p) < 0) return -1;
    return p.version_code;
}

long long pkgdb_stamp(void) {
    char root[512];
    snprintf(root, sizeof(root), "%s/pkg", data_dir());
    struct stat st;
    if (stat(root, &st) < 0) return 0;
    return (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec;
}
