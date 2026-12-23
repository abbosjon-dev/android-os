/* Nur OS — bildirishnomalar. */
#include "notify.h"

#include <stdio.h>
#include <string.h>

static notification_t items[NOTIFY_MAX];
static int count;
static double banner_start = -1;

#define BANNER_TIME 2.8
#define BANNER_FADE 0.25

static double mono(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

void (*notify_hook_fn)(const char *app, const char *text);

void (*notify_sound_fn)(void);

void notify_post(const char *app, const char *text) {
    if (notify_hook_fn) { notify_hook_fn(app, text); return; }
    if (notify_sound_fn) notify_sound_fn();
    if (count == NOTIFY_MAX) count--;
    memmove(&items[1], &items[0], sizeof(items[0]) * (size_t)count);
    snprintf(items[0].app, sizeof(items[0].app), "%s", app);
    snprintf(items[0].text, sizeof(items[0].text), "%s", text);
    items[0].when = time(NULL);
    count++;
    banner_start = mono();
}

int notify_count(void) { return count; }

const notification_t *notify_get(int i) { return i >= 0 && i < count ? &items[i] : NULL; }

void notify_clear(void) {
    count = 0;
    banner_start = -1;
}

const notification_t *notify_banner(float *vis) {
    if (banner_start < 0 || count == 0) return NULL;
    double t = mono() - banner_start;
    if (t > BANNER_TIME) { banner_start = -1; return NULL; }
    float v = 1.0f;
    if (t < BANNER_FADE) v = (float)(t / BANNER_FADE);
    else if (t > BANNER_TIME - BANNER_FADE) v = (float)((BANNER_TIME - t) / BANNER_FADE);
    if (vis) *vis = v;
    return &items[0];
}
