/* Nur OS — ilova resurslari (res.h). */
#include "res.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "../pkg/pkgfmt.h"
#include "image.h"

const char *res_dir(void) {
    const char *d = getenv("NUR_APP_RES");
    return d && *d ? d : NULL;
}

unsigned char *res_load(const char *name, size_t *len) {
    const char *dir = res_dir();
    if (len) *len = 0;
    if (!dir || !name || !pkg_res_name_ok(name, (int)strlen(name))) return NULL;
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    struct stat st;
    if (fstat(fileno(f), &st) < 0 || !S_ISREG(st.st_mode) || st.st_size > (off_t)PKG_RES_MAX_SIZE) {
        fclose(f);
        return NULL;
    }
    unsigned char *buf = malloc((size_t)st.st_size + 1);
    size_t n = buf ? fread(buf, 1, (size_t)st.st_size, f) : 0;
    fclose(f);
    if (!buf || n != (size_t)st.st_size) { free(buf); return NULL; }
    buf[n] = 0;
    if (len) *len = n;
    return buf;
}

uint32_t *res_image(const char *name, int max_w, int *w, int *h) {
    size_t len;
    unsigned char *data = res_load(name, &len);
    if (!data) return NULL;
    int ow, oh;
    uint32_t *px = image_decode(data, len, max_w > 0 ? max_w : 4096, 16 << 20, w, h, &ow, &oh);
    free(data);
    return px;
}
