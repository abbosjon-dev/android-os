/* Nur OS — evdev kiritish. */
#include "input.h"

#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define BITS_LONG (sizeof(long) * 8)
#define NLONGS(n) (((n) + BITS_LONG - 1) / BITS_LONG)
#define TEST_BIT(arr, b) (((arr)[(b) / BITS_LONG] >> ((b) % BITS_LONG)) & 1UL)

typedef struct {
    int fd;
    int is_abs, is_rel;
    int min_x, max_x, min_y, max_y;
    int raw_x, raw_y;
    int down, pending_down, pending_up, moved;
} dev_t_;

static dev_t_ devs[INPUT_MAX_DEVICES];
static int ndevs;
static int scr_w, scr_h;
static int cur_x, cur_y, have_rel, have_abs;

static int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

static void probe(const char *path) {
    if (ndevs >= INPUT_MAX_DEVICES) return;
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return;
    unsigned long evbits[NLONGS(EV_CNT)] = { 0 }, absbits[NLONGS(ABS_CNT)] = { 0 };
    ioctl(fd, EVIOCGBIT(0, sizeof(evbits)), evbits);
    ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(absbits)), absbits);

    dev_t_ *d = &devs[ndevs];
    memset(d, 0, sizeof(*d));
    d->fd = fd;
    if (TEST_BIT(evbits, EV_ABS)) {
        int ax = TEST_BIT(absbits, ABS_MT_POSITION_X) ? ABS_MT_POSITION_X : ABS_X;
        int ay = TEST_BIT(absbits, ABS_MT_POSITION_Y) ? ABS_MT_POSITION_Y : ABS_Y;
        struct input_absinfo ix, iy;
        if (ioctl(fd, EVIOCGABS(ax), &ix) == 0 && ioctl(fd, EVIOCGABS(ay), &iy) == 0 && ix.maximum > ix.minimum) {
            d->is_abs = 1;
            have_abs = 1;
            d->min_x = ix.minimum; d->max_x = ix.maximum;
            d->min_y = iy.minimum; d->max_y = iy.maximum;
        }
    }
    if (!d->is_abs && TEST_BIT(evbits, EV_REL)) { d->is_rel = 1; have_rel = 1; }
    if (!d->is_abs && !d->is_rel && !TEST_BIT(evbits, EV_KEY)) { close(fd); return; }

    char name[128] = "?";
    ioctl(fd, EVIOCGNAME(sizeof(name)), name);
    fprintf(stderr, "shell: kiritish %s: %s%s\n", path, name, d->is_abs ? " [sensor]" : d->is_rel ? " [sichqoncha]" : "");
    ndevs++;
}

int input_open(int w, int h) {
    scr_w = w; scr_h = h;
    cur_x = w / 2; cur_y = h / 2;
    DIR *dir = opendir("/dev/input");
    if (!dir) return 0;
    struct dirent *e;
    while ((e = readdir(dir))) {
        if (strncmp(e->d_name, "event", 5) != 0) continue;
        char path[300];
        snprintf(path, sizeof(path), "/dev/input/%s", e->d_name);
        probe(path);
    }
    closedir(dir);
    return ndevs;
}

int input_fds(int *fds, int max) {
    int n = 0;
    for (int i = 0; i < ndevs && n < max; i++) fds[n++] = devs[i].fd;
    return n;
}

int input_has_cursor(int *x, int *y) {
    if (x) *x = cur_x;
    if (y) *y = cur_y;
    /* Sensorli ekran bo'lsa kursor kerak emas (QEMU'da PS/2 sichqoncha ham bo'ladi). */
    return have_rel && !have_abs;
}

static void map_abs(dev_t_ *d) {
    cur_x = clampi((int)((long long)(d->raw_x - d->min_x) * (scr_w - 1) / (d->max_x - d->min_x)), 0, scr_w - 1);
    cur_y = clampi((int)((long long)(d->raw_y - d->min_y) * (scr_h - 1) / (d->max_y - d->min_y)), 0, scr_h - 1);
}

static int push(event_t *out, int n, int max, event_type_t t, int key) {
    if (n >= max) return n;
    out[n].type = t;
    out[n].x = cur_x;
    out[n].y = cur_y;
    out[n].key = key;
    out[n].text[0] = 0;
    return n + 1;
}

int input_read(event_t *out, int max) {
    int n = 0;
    for (int i = 0; i < ndevs; i++) {
        dev_t_ *d = &devs[i];
        struct input_event ev[64];
        ssize_t r;
        while ((r = read(d->fd, ev, sizeof(ev))) > 0) {
            int cnt = (int)(r / sizeof(ev[0]));
            for (int k = 0; k < cnt; k++) {
                struct input_event *e = &ev[k];
                switch (e->type) {
                case EV_ABS:
                    if (!d->is_abs) break;
                    if (e->code == ABS_X || e->code == ABS_MT_POSITION_X) { d->raw_x = e->value; d->moved = 1; }
                    if (e->code == ABS_Y || e->code == ABS_MT_POSITION_Y) { d->raw_y = e->value; d->moved = 1; }
                    break;
                case EV_REL:
                    if (e->code == REL_X) { cur_x = clampi(cur_x + e->value, 0, scr_w - 1); d->moved = 1; }
                    if (e->code == REL_Y) { cur_y = clampi(cur_y + e->value, 0, scr_h - 1); d->moved = 1; }
                    break;
                case EV_KEY:
                    if (e->code == BTN_LEFT || e->code == BTN_TOUCH) {
                        if (e->value == 1 && !d->down) { d->down = 1; d->pending_down = 1; }
                        else if (e->value == 0 && d->down) { d->down = 0; d->pending_up = 1; }
                    } else if (e->value == 1 || e->value == 2) {
                        n = push(out, n, max, EV_KEY_PRESS, e->code);
                    } else if (e->value == 0) {
                        n = push(out, n, max, EV_KEY_RELEASE, e->code);
                    }
                    break;
                case EV_SYN:
                    if (e->code != SYN_REPORT) break;
                    if (d->is_abs && d->moved) map_abs(d);
                    if (d->pending_down) n = push(out, n, max, EV_POINTER_DOWN, 0);
                    else if (d->moved) n = push(out, n, max, EV_POINTER_MOVE, 0);
                    if (d->pending_up) n = push(out, n, max, EV_POINTER_UP, 0);
                    d->pending_down = d->pending_up = d->moved = 0;
                    break;
                }
            }
        }
    }
    return n;
}
