/* Nur OS — Web Storage. Qarang: webstore.h */
#include "webstore.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
    char *k, *v;
    size_t kl, vl;
} ent_t;

typedef struct {
    char origin[160];
    int sid;
    ent_t *e;
    int n, cap;
    size_t bytes;
} store_t;

static store_t *stores[WS_MAX_STORES];
static int nstores;
static char dir_path[512];

static uint64_t fnv(const char *s) {
    uint64_t h = 1469598103934665603ULL;
    for (; *s; s++) { h ^= (unsigned char)*s; h *= 1099511628211ULL; }
    return h;
}

static int persistent(const store_t *st) { return st->sid == 0 && dir_path[0] && strcmp(st->origin, "null"); }

static void file_of(const char *origin, char *out, size_t n) {
    snprintf(out, n, "%s/%016llx.ls", dir_path, (unsigned long long)fnv(origin));
}

static void free_store(store_t *st) {
    for (int i = 0; i < st->n; i++) { free(st->e[i].k); free(st->e[i].v); }
    free(st->e);
    free(st);
}

static int put(store_t *st, const char *k, size_t kl, const char *v, size_t vl) {
    for (int i = 0; i < st->n; i++) {
        ent_t *e = &st->e[i];
        if (e->kl == kl && !memcmp(e->k, k, kl)) {
            if (st->bytes - e->vl + vl > WS_QUOTA) return -1;
            char *nv = malloc(vl + 1);
            if (!nv) return -1;
            memcpy(nv, v, vl);
            nv[vl] = 0;
            st->bytes = st->bytes - e->vl + vl;
            free(e->v);
            e->v = nv;
            e->vl = vl;
            return 0;
        }
    }
    if (st->bytes + kl + vl > WS_QUOTA) return -1;
    if (st->n == st->cap) {
        int nc = st->cap ? st->cap * 2 : 8;
        ent_t *ne = realloc(st->e, sizeof(ent_t) * (size_t)nc);
        if (!ne) return -1;
        st->e = ne;
        st->cap = nc;
    }
    ent_t *e = &st->e[st->n];
    e->k = malloc(kl + 1);
    e->v = malloc(vl + 1);
    if (!e->k || !e->v) { free(e->k); free(e->v); return -1; }
    memcpy(e->k, k, kl); e->k[kl] = 0;
    memcpy(e->v, v, vl); e->v[vl] = 0;
    e->kl = kl;
    e->vl = vl;
    st->n++;
    st->bytes += kl + vl;
    return 0;
}

/* Fayl: "NURLS1\n<origin>\n" so'ng har yozuv: "<klen> <vlen>\n<kalit><qiymat>\n" */
static void load(store_t *st) {
    char path[600];
    file_of(st->origin, path, sizeof(path));
    FILE *f = fopen(path, "rb");
    if (!f) return;
    char line[256];
    if (!fgets(line, sizeof(line), f) || strcmp(line, "NURLS1\n")) { fclose(f); return; }
    if (!fgets(line, sizeof(line), f)) { fclose(f); return; }
    line[strcspn(line, "\n")] = 0;
    if (strcmp(line, st->origin)) { fclose(f); return; } /* xesh to'qnashuvi */
    for (;;) {
        unsigned long kl, vl;
        if (!fgets(line, sizeof(line), f) || sscanf(line, "%lu %lu", &kl, &vl) != 2) break;
        if (kl + vl > WS_QUOTA) break;
        char *buf = malloc(kl + vl + 1);
        if (!buf) break;
        if (fread(buf, 1, kl + vl + 1, f) != kl + vl + 1 || buf[kl + vl] != '\n') { free(buf); break; }
        int r = put(st, buf, kl, buf + kl, vl);
        free(buf);
        if (r) break;
    }
    fclose(f);
}

static void save(store_t *st) {
    if (!persistent(st)) return;
    char path[600], tmp[620];
    file_of(st->origin, path, sizeof(path));
    if (!st->n) { unlink(path); return; }
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return;
    FILE *f = fdopen(fd, "wb");
    if (!f) { close(fd); return; }
    fprintf(f, "NURLS1\n%s\n", st->origin);
    for (int i = 0; i < st->n; i++) {
        fprintf(f, "%lu %lu\n", (unsigned long)st->e[i].kl, (unsigned long)st->e[i].vl);
        fwrite(st->e[i].k, 1, st->e[i].kl, f);
        fwrite(st->e[i].v, 1, st->e[i].vl, f);
        fputc('\n', f);
    }
    int bad = fflush(f) != 0 || ferror(f);
    if (!bad) fsync(fileno(f));
    fclose(f);
    if (bad || rename(tmp, path)) unlink(tmp);
}

static store_t *find(const char *origin, int sid, int create) {
    if (!origin || strlen(origin) >= sizeof(stores[0]->origin)) return NULL;
    for (int i = 0; i < nstores; i++)
        if (stores[i]->sid == sid && !strcmp(stores[i]->origin, origin)) return stores[i];
    if (nstores >= WS_MAX_STORES) {
        /* faqat diskdagi (qayta yuklanadigan) omborni bo'shatish mumkin */
        int victim = -1;
        for (int i = 0; i < nstores && victim < 0; i++)
            if (persistent(stores[i])) victim = i;
        if (victim < 0) return NULL;
        free_store(stores[victim]);
        stores[victim] = stores[--nstores];
    }
    store_t *st = calloc(1, sizeof(*st));
    if (!st) return NULL;
    snprintf(st->origin, sizeof(st->origin), "%s", origin);
    st->sid = sid;
    if (persistent(st)) load(st);
    (void)create;
    stores[nstores++] = st;
    return st;
}

void ws_init(const char *dir) {
    for (int i = 0; i < nstores; i++) free_store(stores[i]);
    nstores = 0;
    dir_path[0] = 0;
    if (!dir || strlen(dir) >= sizeof(dir_path)) return;
    if (mkdir(dir, 0700) && errno != EEXIST) return;
    snprintf(dir_path, sizeof(dir_path), "%s", dir);
}

int ws_length(const char *origin, int sid) {
    store_t *st = find(origin, sid, 0);
    return st ? st->n : 0;
}

const char *ws_key(const char *origin, int sid, int i, size_t *klen) {
    store_t *st = find(origin, sid, 0);
    if (!st || i < 0 || i >= st->n) return NULL;
    if (klen) *klen = st->e[i].kl;
    return st->e[i].k;
}

const char *ws_get(const char *origin, int sid, const char *key, size_t klen, size_t *vlen) {
    store_t *st = find(origin, sid, 0);
    if (!st) return NULL;
    for (int i = 0; i < st->n; i++)
        if (st->e[i].kl == klen && !memcmp(st->e[i].k, key, klen)) {
            if (vlen) *vlen = st->e[i].vl;
            return st->e[i].v;
        }
    return NULL;
}

int ws_set(const char *origin, int sid, const char *key, size_t klen, const char *val, size_t vlen) {
    store_t *st = find(origin, sid, 1);
    if (!st) return -1;
    size_t ol;
    const char *old = ws_get(origin, sid, key, klen, &ol);
    if (old && ol == vlen && !memcmp(old, val, vlen)) return 0;
    if (put(st, key, klen, val, vlen)) return -1;
    save(st);
    return 0;
}

void ws_remove(const char *origin, int sid, const char *key, size_t klen) {
    store_t *st = find(origin, sid, 0);
    if (!st) return;
    for (int i = 0; i < st->n; i++)
        if (st->e[i].kl == klen && !memcmp(st->e[i].k, key, klen)) {
            st->bytes -= st->e[i].kl + st->e[i].vl;
            free(st->e[i].k);
            free(st->e[i].v);
            memmove(&st->e[i], &st->e[i + 1], sizeof(ent_t) * (size_t)(st->n - i - 1));
            st->n--;
            save(st);
            return;
        }
}

void ws_clear(const char *origin, int sid) {
    store_t *st = find(origin, sid, 0);
    if (!st || !st->n) return;
    for (int i = 0; i < st->n; i++) { free(st->e[i].k); free(st->e[i].v); }
    st->n = 0;
    st->bytes = 0;
    save(st);
}

void ws_drop_session(int sid) {
    if (sid <= 0) return;
    for (int i = 0; i < nstores;)
        if (stores[i]->sid == sid) { free_store(stores[i]); stores[i] = stores[--nstores]; }
        else i++;
}

int ws_count_origins(void) {
    if (!dir_path[0]) return 0;
    DIR *d = opendir(dir_path);
    if (!d) return 0;
    int n = 0;
    struct dirent *de;
    while ((de = readdir(d))) {
        size_t l = strlen(de->d_name);
        if (l > 3 && !strcmp(de->d_name + l - 3, ".ls")) n++;
    }
    closedir(d);
    return n;
}

void ws_clear_all(void) {
    for (int i = 0; i < nstores;)
        if (stores[i]->sid == 0) { free_store(stores[i]); stores[i] = stores[--nstores]; }
        else i++;
    if (!dir_path[0]) return;
    DIR *d = opendir(dir_path);
    if (!d) return;
    struct dirent *de;
    char path[800];
    while ((de = readdir(d))) {
        size_t l = strlen(de->d_name);
        if ((l > 3 && !strcmp(de->d_name + l - 3, ".ls")) || (l > 7 && !strcmp(de->d_name + l - 7, ".ls.tmp"))) {
            snprintf(path, sizeof(path), "%s/%s", dir_path, de->d_name);
            unlink(path);
        }
    }
    closedir(d);
}
