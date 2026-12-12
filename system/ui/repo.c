/* Nur OS — ilovalar ombori indeksi. */
#include "repo.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../pkg/pkgfmt.h"
#include "pkgdb.h"
#include "prefs.h"

void repo_url(char *out, int len) {
    char path[512];
    data_path(path, sizeof(path), "system/store_url");
    FILE *f = fopen(path, "r");
    if (!f) f = fopen("/system/etc/store_url", "r");
    out[0] = 0;
    if (f) {
        if (fgets(out, len, f)) out[strcspn(out, "\r\n")] = 0;
        fclose(f);
    }
    if (!out[0]) snprintf(out, (size_t)len, "https://repo.nur.test:8765");
    size_t n = strlen(out);
    if (n && out[n - 1] == '/') out[n - 1] = 0;
}

void repo_file_url(const char *name, char *out, int len) {
    char base[256];
    repo_url(base, sizeof(base));
    snprintf(out, (size_t)len, "%s/%s/%s", base, pkg_host_arch(), name);
}

static uint32_t color(const char *v, uint32_t def) {
    unsigned r, g, b;
    return sscanf(v, "#%02x%02x%02x", &r, &g, &b) == 3 ? (0xFF000000u | r << 16 | g << 8 | b) : def;
}

int repo_parse(const char *body, repo_item_t *items, int max) {
    int n = 0;
    const char *p = body;
    while (*p && n < max) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        char line[800];
        snprintf(line, sizeof(line), "%.*s", (int)(len < sizeof(line) - 1 ? len : sizeof(line) - 1), p);
        p = eol ? eol + 1 : p + len;
        if (!line[0] || line[0] == '#') continue;
        char *f[13] = { 0 };
        int nf = 0;
        for (char *q = line; nf < 13;) {
            f[nf++] = q;
            char *bar = strchr(q, '|');
            if (!bar) break;
            *bar = 0;
            q = bar + 1;
        }
        if (nf < 6) continue;
        repo_item_t *it = &items[n];
        memset(it, 0, sizeof(*it));
        snprintf(it->id, sizeof(it->id), "%s", f[0]);
        snprintf(it->name, sizeof(it->name), "%s", f[1]);
        snprintf(it->version, sizeof(it->version), "%s", f[2]);
        it->vcode = atoi(f[3]);
        snprintf(it->file, sizeof(it->file), "%s", f[4]);
        it->size = atol(f[5]);
        if (nf > 6) snprintf(it->perms, sizeof(it->perms), "%s", f[6]);
        it->c1 = nf > 7 ? color(f[7], 0xFF5A8CFF) : 0xFF5A8CFF;
        it->c2 = nf > 8 ? color(f[8], 0xFF3A5CD0) : 0xFF3A5CD0;
        if (nf > 9) snprintf(it->icon_text, sizeof(it->icon_text), "%s", f[9]);
        if (nf > 10) snprintf(it->desc, sizeof(it->desc), "%s", f[10]);
        if (nf > 11 && strlen(f[11]) == 64) snprintf(it->sha256, sizeof(it->sha256), "%s", f[11]);
        if (nf > 12 && strlen(f[12]) == 64) {
            snprintf(it->signer, sizeof(it->signer), "%s", f[12]);
            if (!pkg_trusted_hex(it->signer, it->developer, sizeof(it->developer))) it->developer[0] = 0;
        }
        /* fayl nomi faqat oddiy nom bo'lishi kerak */
        if (strchr(it->file, '/') || it->file[0] == '.' || !it->file[0]) continue;
        n++;
    }
    return n;
}

int repo_updates(const repo_item_t *items, int n) {
    int c = 0;
    for (int i = 0; i < n; i++) {
        int v = pkgdb_version(items[i].id);
        if (v >= 0 && v < items[i].vcode) c++;
    }
    return c;
}

int repo_verify(const char *idx, const char *sig, char *name, int name_len, char *err, int err_len) {
    return pkg_index_verify(idx, strlen(idx), sig, sig ? strlen(sig) : 0, (long long)time(NULL), name, name_len, err,
                            err_len);
}
