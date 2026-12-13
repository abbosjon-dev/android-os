/* Nur OS — doimiy sozlamalar. */
#include "prefs.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_PREFS 64

static struct { char key[32]; int value; } prefs[MAX_PREFS];
static int nprefs;

const char *data_dir(void) {
    const char *d = getenv("NUR_DATA");
    return d && *d ? d : "/data";
}

void mkdirs(const char *path) {
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        mkdir(tmp, 0755);
        *p = '/';
    }
    mkdir(tmp, 0755);
}

void media_dir(char *buf, int len) {
    const char *m = getenv("NUR_MEDIA");
    if (m && *m) snprintf(buf, (size_t)len, "%s", m);
    else snprintf(buf, (size_t)len, "%s/media", data_dir());
}

void data_path(char *buf, int len, const char *rel) {
    snprintf(buf, (size_t)len, "%s/%s", data_dir(), rel);
    char dir[512];
    snprintf(dir, sizeof(dir), "%s", buf);
    char *slash = strrchr(dir, '/');
    if (slash) { *slash = 0; mkdirs(dir); }
}

void app_data_path(const char *app_id, char *buf, int len, const char *rel) {
    const char *d = getenv("NUR_APP_DATA");
    if (d && *d) {
        snprintf(buf, (size_t)len, "%s/%s", d, rel);
        mkdirs(d);
    } else {
        char r[256];
        snprintf(r, sizeof(r), "app/%s/%s", app_id, rel);
        data_path(buf, len, r);
    }
}

int write_file_atomic(const char *path, const char *data, int len) {
    char tmp[600];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return -1;
    int off = 0;
    while (off < len) {
        ssize_t n = write(fd, data + off, (size_t)(len - off));
        if (n < 0) {
            if (errno == EINTR) continue;
            close(fd);
            unlink(tmp);
            return -1;
        }
        off += (int)n;
    }
    fsync(fd);
    close(fd);
    if (rename(tmp, path) < 0) { unlink(tmp); return -1; }
    /* Papkani ham fsync qilamiz — aks holda rename tok o'chganda yo'qolishi mumkin. */
    char dir[600];
    snprintf(dir, sizeof(dir), "%s", path);
    char *slash = strrchr(dir, '/');
    if (slash) {
        *slash = 0;
        int dfd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (dfd >= 0) { fsync(dfd); close(dfd); }
    }
    return 0;
}

void prefs_load(void) {
    char path[512];
    data_path(path, sizeof(path), "system/settings.conf");
    FILE *f = fopen(path, "r");
    nprefs = 0;
    if (!f) return;
    char line[128];
    while (fgets(line, sizeof(line), f) && nprefs < MAX_PREFS) {
        char *eq = strchr(line, '=');
        if (!eq || line[0] == '#') continue;
        *eq = 0;
        if (strlen(line) >= sizeof(prefs[0].key)) continue;
        memcpy(prefs[nprefs].key, line, strlen(line) + 1);
        prefs[nprefs].value = atoi(eq + 1);
        nprefs++;
    }
    fclose(f);
}

static void prefs_save(void) {
    char path[512], buf[MAX_PREFS * 48];
    int len = 0;
    for (int i = 0; i < nprefs; i++)
        len += snprintf(buf + len, sizeof(buf) - (size_t)len, "%s=%d\n", prefs[i].key, prefs[i].value);
    data_path(path, sizeof(path), "system/settings.conf");
    if (write_file_atomic(path, buf, len) < 0) fprintf(stderr, "shell: sozlamalar saqlanmadi: %s\n", path);
}

int prefs_get_int(const char *key, int def) {
    for (int i = 0; i < nprefs; i++)
        if (!strcmp(prefs[i].key, key)) return prefs[i].value;
    return def;
}

static void set_value(const char *key, int value, int save) {
    for (int i = 0; i < nprefs; i++)
        if (!strcmp(prefs[i].key, key)) {
            if (prefs[i].value == value) return;
            prefs[i].value = value;
            if (save) prefs_save();
            return;
        }
    if (nprefs >= MAX_PREFS) return;
    snprintf(prefs[nprefs].key, sizeof(prefs[0].key), "%s", key);
    prefs[nprefs].value = value;
    nprefs++;
    if (save) prefs_save();
}

void prefs_set_int(const char *key, int value) { set_value(key, value, 1); }
void prefs_set_local(const char *key, int value) { set_value(key, value, 0); }
