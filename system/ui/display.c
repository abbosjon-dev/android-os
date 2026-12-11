/* Nur OS — ekran chiqishi.
 *
 * Asosiy yo'l: DRM/KMS (/dev/dri/card0) — ikkita "dumb" bufer, page flip va
 * vsync kutish (yirtilishsiz kadrlar). DRM ishlamasa — /dev/fb0 (fbdev).
 */
#include "display.h"

#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

typedef struct {
    uint32_t handle, fb_id, pitch;
    uint64_t size;
    uint8_t *map;
} drm_buf_t;

struct display {
    int is_drm;
    int fd;
    int w, h;
    /* fbdev */
    int line_len;
    uint8_t *mem;
    size_t mem_len;
    /* DRM */
    uint32_t crtc_id, conn_id;
    struct drm_mode_modeinfo mode;
    drm_buf_t buf[2];
    int back;
    int flip_pending;
    int can_flip;
    char name[32];
};

/* ---------------- DRM/KMS ---------------- */

static int drm_ioctl(int fd, unsigned long req, void *arg) {
    int r;
    do { r = ioctl(fd, req, arg); } while (r < 0 && (errno == EINTR || errno == EAGAIN));
    return r;
}

static int drm_create_buf(display_t *d, drm_buf_t *b) {
    struct drm_mode_create_dumb cr = { .height = (uint32_t)d->h, .width = (uint32_t)d->w, .bpp = 32 };
    if (drm_ioctl(d->fd, DRM_IOCTL_MODE_CREATE_DUMB, &cr) < 0) return -1;
    b->handle = cr.handle;
    b->pitch = cr.pitch;
    b->size = cr.size;
    struct drm_mode_fb_cmd fb = { .width = (uint32_t)d->w, .height = (uint32_t)d->h, .pitch = cr.pitch,
                                  .bpp = 32, .depth = 24, .handle = cr.handle };
    if (drm_ioctl(d->fd, DRM_IOCTL_MODE_ADDFB, &fb) < 0) return -1;
    b->fb_id = fb.fb_id;
    struct drm_mode_map_dumb mp = { .handle = cr.handle };
    if (drm_ioctl(d->fd, DRM_IOCTL_MODE_MAP_DUMB, &mp) < 0) return -1;
    b->map = mmap(NULL, (size_t)cr.size, PROT_READ | PROT_WRITE, MAP_SHARED, d->fd, (off_t)mp.offset);
    if (b->map == MAP_FAILED) { b->map = NULL; return -1; }
    memset(b->map, 0, (size_t)cr.size);
    return 0;
}

/* Ulangan birinchi ekranni (connector) topib, rejim va CRTC tanlaydi. */
static int drm_pick_output(display_t *d) {
    struct drm_mode_card_res res = { 0 };
    if (drm_ioctl(d->fd, DRM_IOCTL_MODE_GETRESOURCES, &res) < 0) return -1;
    uint32_t *conns = calloc(res.count_connectors + 1, sizeof(uint32_t));
    uint32_t *crtcs = calloc(res.count_crtcs + 1, sizeof(uint32_t));
    uint32_t *encs = calloc(res.count_encoders + 1, sizeof(uint32_t));
    uint32_t *fbs = calloc(res.count_fbs + 1, sizeof(uint32_t));
    res.connector_id_ptr = (uintptr_t)conns;
    res.crtc_id_ptr = (uintptr_t)crtcs;
    res.encoder_id_ptr = (uintptr_t)encs;
    res.fb_id_ptr = (uintptr_t)fbs;
    int ok = -1;
    if (drm_ioctl(d->fd, DRM_IOCTL_MODE_GETRESOURCES, &res) < 0) goto out;

    for (uint32_t i = 0; i < res.count_connectors && ok < 0; i++) {
        struct drm_mode_get_connector c = { .connector_id = conns[i] };
        if (drm_ioctl(d->fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) < 0) continue;
        if (c.connection != 1 || c.count_modes == 0) continue;
        struct drm_mode_modeinfo *modes = calloc(c.count_modes, sizeof(*modes));
        uint32_t *cenc = calloc(c.count_encoders + 1, sizeof(uint32_t));
        uint32_t nmodes = c.count_modes;
        c.modes_ptr = (uintptr_t)modes;
        c.encoders_ptr = (uintptr_t)cenc;
        c.count_props = 0;
        c.props_ptr = c.prop_values_ptr = 0;
        if (drm_ioctl(d->fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) == 0 && c.count_modes > 0) {
            if (c.count_modes > nmodes) c.count_modes = nmodes;
            d->mode = modes[0];
            for (uint32_t m = 0; m < c.count_modes; m++)
                if (modes[m].type & DRM_MODE_TYPE_PREFERRED) { d->mode = modes[m]; break; }
            uint32_t enc_id = c.encoder_id ? c.encoder_id : (c.count_encoders ? cenc[0] : 0);
            struct drm_mode_get_encoder e = { .encoder_id = enc_id };
            if (enc_id && drm_ioctl(d->fd, DRM_IOCTL_MODE_GETENCODER, &e) == 0) {
                d->crtc_id = e.crtc_id;
                for (uint32_t k = 0; !d->crtc_id && k < res.count_crtcs; k++)
                    if (e.possible_crtcs & (1u << k)) d->crtc_id = crtcs[k];
            }
            if (d->crtc_id) {
                d->conn_id = c.connector_id;
                ok = 0;
            }
        }
        free(modes);
        free(cenc);
    }
out:
    free(conns); free(crtcs); free(encs); free(fbs);
    return ok;
}

static int drm_set_crtc(display_t *d, uint32_t fb_id) {
    struct drm_mode_crtc c = { .crtc_id = d->crtc_id, .fb_id = fb_id, .count_connectors = 1,
                               .set_connectors_ptr = (uintptr_t)&d->conn_id, .mode = d->mode, .mode_valid = 1 };
    return drm_ioctl(d->fd, DRM_IOCTL_MODE_SETCRTC, &c);
}

static display_t *drm_open(const char *dev) {
    int fd = open(dev, O_RDWR | O_CLOEXEC);
    if (fd < 0) return NULL;
    display_t *d = calloc(1, sizeof(*d));
    d->fd = fd;
    d->is_drm = 1;
    ioctl(fd, DRM_IOCTL_SET_MASTER, 0);
    struct drm_version v = { .name = d->name, .name_len = sizeof(d->name) - 1 };
    ioctl(fd, DRM_IOCTL_VERSION, &v);
    if (drm_pick_output(d) < 0) goto fail;
    d->w = d->mode.hdisplay;
    d->h = d->mode.vdisplay;
    if (drm_create_buf(d, &d->buf[0]) < 0 || drm_create_buf(d, &d->buf[1]) < 0) goto fail;
    if (drm_set_crtc(d, d->buf[0].fb_id) < 0) goto fail;
    d->back = 1;
    d->can_flip = 1;
    fprintf(stderr, "shell: ekran %dx%d@%d (DRM: %s)\n", d->w, d->h, d->mode.vrefresh, d->name);
    return d;
fail:
    fprintf(stderr, "shell: DRM ishlamadi (%s) — fbdev'ga o'tiladi\n", strerror(errno));
    close(fd);
    free(d);
    return NULL;
}

/* Oldingi page flip tugashini (vsync) kutadi. */
static void drm_wait_flip(display_t *d) {
    while (d->flip_pending) {
        struct pollfd p = { .fd = d->fd, .events = POLLIN };
        if (poll(&p, 1, 100) <= 0) { d->flip_pending = 0; break; }
        char buf[256];
        ssize_t n = read(d->fd, buf, sizeof(buf));
        for (ssize_t off = 0; off + (ssize_t)sizeof(struct drm_event) <= n;) {
            struct drm_event *e = (struct drm_event *)(buf + off);
            if (e->type == DRM_EVENT_FLIP_COMPLETE) d->flip_pending = 0;
            off += e->length ? e->length : n;
        }
    }
}

static void drm_present(display_t *d, const surface_t *f) {
    drm_wait_flip(d);
    drm_buf_t *b = &d->buf[d->back];
    int w = f->w < d->w ? f->w : d->w, h = f->h < d->h ? f->h : d->h;
    for (int y = 0; y < h; y++)
        memcpy(b->map + (size_t)y * b->pitch, f->px + (size_t)y * f->stride, (size_t)w * 4);
    if (d->can_flip) {
        struct drm_mode_crtc_page_flip pf = { .crtc_id = d->crtc_id, .fb_id = b->fb_id,
                                              .flags = DRM_MODE_PAGE_FLIP_EVENT };
        if (drm_ioctl(d->fd, DRM_IOCTL_MODE_PAGE_FLIP, &pf) == 0) {
            d->flip_pending = 1;
            d->back ^= 1;
            return;
        }
        fprintf(stderr, "shell: page flip ishlamadi (%s) — SETCRTC ishlatiladi\n", strerror(errno));
        d->can_flip = 0;
    }
    drm_set_crtc(d, b->fb_id);
    d->back ^= 1;
}

/* ---------------- fbdev ---------------- */

static display_t *fbdev_open(const char *dev) {
    int fd = open(dev, O_RDWR | O_CLOEXEC);
    if (fd < 0) return NULL;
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
    snprintf(d->name, sizeof(d->name), "%s", fix.id);
    fprintf(stderr, "shell: ekran %dx%d (fbdev: %s)\n", d->w, d->h, fix.id);
    return d;
}

/* ---------------- Umumiy ---------------- */

display_t *display_open(void) {
    display_t *d = NULL;
    if (!getenv("NUR_FBDEV")) d = drm_open("/dev/dri/card0");
    if (!d) d = fbdev_open("/dev/fb0");
    return d;
}

int display_width(const display_t *d) { return d->w; }
int display_height(const display_t *d) { return d->h; }
const char *display_backend(const display_t *d) { return d->is_drm ? "DRM/KMS" : "fbdev"; }

void display_present(display_t *d, const surface_t *f) {
    if (d->is_drm) { drm_present(d, f); return; }
    int w = f->w < d->w ? f->w : d->w, h = f->h < d->h ? f->h : d->h;
    for (int y = 0; y < h; y++)
        memcpy(d->mem + (size_t)y * d->line_len, f->px + (size_t)y * f->stride, (size_t)w * 4);
}

void display_close(display_t *d) {
    if (!d) return;
    if (d->is_drm) {
        drm_wait_flip(d);
        for (int i = 0; i < 2; i++)
            if (d->buf[i].map) munmap(d->buf[i].map, (size_t)d->buf[i].size);
    } else {
        munmap(d->mem, d->mem_len);
    }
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
