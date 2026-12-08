/* Nur OS — framebuffer chiqishi. */
#include "display.h"

#include <fcntl.h>
#include <linux/fb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

struct display {
    int fd;
    int w, h, line_len;
    uint8_t *mem;
    size_t mem_len;
};

display_t *display_open(const char *dev) {
    int fd = open(dev, O_RDWR | O_CLOEXEC);
    if (fd < 0) { perror(dev); return NULL; }
    struct fb_var_screeninfo var;
    struct fb_fix_screeninfo fix;
    if (ioctl(fd, FBIOGET_VSCREENINFO, &var) < 0 || ioctl(fd, FBIOGET_FSCREENINFO, &fix) < 0) {
        perror("fb ioctl");
        close(fd);
        return NULL;
    }
    if (var.bits_per_pixel != 32) {
        fprintf(stderr, "shell: faqat 32 bpp qo'llab-quvvatlanadi (ekran: %u bpp)\n", var.bits_per_pixel);
        close(fd);
        return NULL;
    }
    /* Kernel konsoli (fbcon) yo'q, shuning uchun ekran rejimini o'zimiz
     * faollashtiramiz: aks holda DRM displey o'chiq qoladi. */
    var.activate = FB_ACTIVATE_NOW | FB_ACTIVATE_FORCE;
    if (ioctl(fd, FBIOPUT_VSCREENINFO, &var) < 0) perror("FBIOPUT_VSCREENINFO");
    ioctl(fd, FBIOBLANK, FB_BLANK_UNBLANK);

    display_t *d = calloc(1, sizeof(*d));
    if (!d) { close(fd); return NULL; }
    d->fd = fd;
    d->w = (int)var.xres;
    d->h = (int)var.yres;
    d->line_len = (int)fix.line_length;
    d->mem_len = fix.smem_len;
    d->mem = mmap(NULL, d->mem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (d->mem == MAP_FAILED) {
        perror("fb mmap");
        close(fd);
        free(d);
        return NULL;
    }
    fprintf(stderr, "shell: ekran %dx%d (%s)\n", d->w, d->h, fix.id);
    return d;
}

int display_width(const display_t *d) { return d->w; }
int display_height(const display_t *d) { return d->h; }

void display_present(display_t *d, const surface_t *f) {
    int w = f->w < d->w ? f->w : d->w, h = f->h < d->h ? f->h : d->h;
    for (int y = 0; y < h; y++)
        memcpy(d->mem + (size_t)y * d->line_len, f->px + (size_t)y * f->stride, (size_t)w * 4);
}

void display_close(display_t *d) {
    if (!d) return;
    munmap(d->mem, d->mem_len);
    close(d->fd);
    free(d);
}

int surface_write_ppm(const surface_t *s, const char *path) {
    FILE *fp = fopen(path, "wb");
    if (!fp) { perror(path); return -1; }
    fprintf(fp, "P6\n%d %d\n255\n", s->w, s->h);
    uint8_t *row = malloc((size_t)s->w * 3);
    for (int y = 0; y < s->h && row; y++) {
        const uint32_t *p = s->px + (size_t)y * s->stride;
        for (int x = 0; x < s->w; x++) {
            row[x * 3] = (uint8_t)(p[x] >> 16);
            row[x * 3 + 1] = (uint8_t)(p[x] >> 8);
            row[x * 3 + 2] = (uint8_t)p[x];
        }
        fwrite(row, 3, (size_t)s->w, fp);
    }
    free(row);
    fclose(fp);
    return 0;
}
