/* Nur OS — foydalanuvchi bergan ruxsatlar. */
#include "perms.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "prefs.h"
#include "sandbox.h"

#define PERMS_FILE "system/permissions.conf"
#define MAX_LINES 256

static const struct { unsigned bit; const char *name, *title; } known[] = {
    { PERM_INTERNET, "internet", "Internet" },
    { PERM_SYSTEM, "system", "Tizim boshqaruvi" },
    { PERM_INSTALL, "install", "Ilova oʻrnatish" },
};
#define NKNOWN ((int)(sizeof(known) / sizeof(known[0])))

const char *perm_name(unsigned perm) {
    for (int i = 0; i < NKNOWN; i++)
        if (known[i].bit == perm) return known[i].name;
    return "?";
}

const char *perm_title(unsigned perm) {
    for (int i = 0; i < NKNOWN; i++)
        if (known[i].bit == perm) return known[i].title;
    return "?";
}

int perm_parse_list(const char *list, unsigned *out) {
    *out = 0;
    char buf[256];
    snprintf(buf, sizeof(buf), "%s", list);
    for (char *save = NULL, *t = strtok_r(buf, ", \t", &save); t; t = strtok_r(NULL, ", \t", &save)) {
        int found = 0;
        for (int i = 0; i < NKNOWN; i++)
            if (!strcmp(t, known[i].name)) { *out |= known[i].bit; found = 1; }
        if (!found) return -1;
    }
    return 0;
}

typedef struct { char id[64]; char perm[24]; int value; } line_t;

static int load(line_t *lines) {
    char path[512];
    data_path(path, sizeof(path), PERMS_FILE);
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    int n = 0;
    char buf[160];
    while (n < MAX_LINES && fgets(buf, sizeof(buf), f))
        if (sscanf(buf, "%63s %23s %d", lines[n].id, lines[n].perm, &lines[n].value) == 3) n++;
    fclose(f);
    return n;
}

static int save(const line_t *lines, int n) {
    char path[512];
    data_path(path, sizeof(path), PERMS_FILE);
    char *buf = malloc((size_t)n * 100 + 1);
    if (!buf) return -1;
    int len = 0;
    for (int i = 0; i < n; i++)
        if (lines[i].id[0]) len += sprintf(buf + len, "%s %s %d\n", lines[i].id, lines[i].perm, lines[i].value);
    int r = write_file_atomic(path, buf, len);
    free(buf);
    return r;
}

int perm_get(const char *app_id, unsigned perm) {
    static line_t lines[MAX_LINES];
    int n = load(lines);
    const char *name = perm_name(perm);
    for (int i = 0; i < n; i++)
        if (!strcmp(lines[i].id, app_id) && !strcmp(lines[i].perm, name)) return lines[i].value ? 1 : 0;
    return -1;
}

int perm_set(const char *app_id, unsigned perm, int granted) {
    static line_t lines[MAX_LINES + 1];
    int n = load(lines);
    const char *name = perm_name(perm);
    int i;
    for (i = 0; i < n; i++)
        if (!strcmp(lines[i].id, app_id) && !strcmp(lines[i].perm, name)) break;
    if (i == n) {
        if (n >= MAX_LINES) return -1;
        snprintf(lines[n].id, sizeof(lines[n].id), "%s", app_id);
        snprintf(lines[n].perm, sizeof(lines[n].perm), "%s", name);
        n++;
    }
    lines[i].value = granted ? 1 : 0;
    return save(lines, n);
}

int perm_forget(const char *app_id) {
    static line_t lines[MAX_LINES];
    int n = load(lines);
    for (int i = 0; i < n; i++)
        if (!strcmp(lines[i].id, app_id)) lines[i].id[0] = 0;
    return save(lines, n);
}
