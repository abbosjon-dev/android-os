/* Nur OS — "shell": tizimning grafik qobig'i.
 *
 * Bosh ekran, ilovalarni ochish/yopish, holat paneli va ishora (gesture)
 * boshqaruvi. Ekranga /dev/fb0 orqali chizadi, kiritishni /dev/input'dan oladi.
 *
 * Test rejimi (ekransiz):  shell --snapshot out.ppm [--open ID] [--tap X,Y]...
 */
#include <errno.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "display.h"
#include "sysinfo.h"
#include "ui.h"

static const app_t *const apps[] = {
    &app_clock, &app_calculator, &app_monitor, &app_settings, &app_about,
};
#define NAPPS ((int)(sizeof(apps) / sizeof(apps[0])))

static int W, H;
static surface_t *frame, *wallpaper, *layer;
static const app_t *current;      /* ochiq ilova yoki NULL (bosh ekran) */
static const app_t *closing;      /* yopilayotgan ilova (animatsiya) */
static double anim_start = -1;    /* animatsiya boshlangan vaqt */
static int anim_opening;
#define ANIM_TIME 0.26

static double now_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

static int status_h(void) { return DP(56); }
static int gesture_h(void) { return DP(48); }

/* ---------- Logotip: "nur" — yorug'lik ---------- */
void draw_logo(surface_t *s, float cx, float cy, float size) {
    rect_t r = rect_make((int)(cx - size / 2), (int)(cy - size / 2), (int)size, (int)size);
    gfx_shadow(s, rect_make(r.x, r.y + (int)(size * 0.05f), r.w, r.h), (int)(size * 0.28f), (int)(size * 0.14f),
               RGBA(255, 120, 60, 90));
    gfx_rrect_vgradient(s, r, (int)(size * 0.28f), RGB(255, 196, 70), RGB(255, 96, 110));
    float R = size * 0.17f;
    for (int i = 0; i < 8; i++) {
        float a = i * (float)M_PI / 4.0f;
        gfx_line(s, cx + cosf(a) * R * 1.55f, cy + sinf(a) * R * 1.55f, cx + cosf(a) * R * 2.05f,
                 cy + sinf(a) * R * 2.05f, size * 0.055f, RGB(255, 255, 255));
    }
    gfx_fill_circle(s, cx, cy, R, RGB(255, 255, 255));
}

/* ---------- Bosh ekran ---------- */
static void build_wallpaper(void) {
    wallpaper = surface_create(W, H);
    gfx_vgradient(wallpaper, rect_make(0, 0, W, H), RGB(18, 22, 58), RGB(62, 28, 92));
    /* Yumshoq yorug'lik dog'lari */
    gfx_shadow(wallpaper, rect_make(-W / 4, H / 10, W * 3 / 4, W * 3 / 4), W, W / 2, RGBA(70, 110, 255, 90));
    gfx_shadow(wallpaper, rect_make(W / 2, H / 2, W * 3 / 4, W * 3 / 4), W, W / 2, RGBA(255, 90, 150, 70));
    gfx_shadow(wallpaper, rect_make(W / 6, H * 3 / 4, W / 2, W / 2), W, W / 3, RGBA(255, 170, 60, 45));
}

typedef struct { int cols, icon, cell_w, cell_h, x0, y0; } grid_t;

static grid_t home_grid(void) {
    grid_t g;
    g.cols = 4;
    g.icon = DP(120);
    g.cell_w = (W - DP(48)) / g.cols;
    g.cell_h = g.icon + DP(76);
    g.x0 = DP(24);
    g.y0 = DP(660);
    return g;
}

static rect_t icon_rect(const grid_t *g, int i) {
    int col = i % g->cols, row = i / g->cols;
    return rect_make(g->x0 + col * g->cell_w + (g->cell_w - g->icon) / 2, g->y0 + row * g->cell_h, g->icon, g->icon);
}

static void draw_home(surface_t *s) {
    surface_copy(s, wallpaper);
    gfx_reset_clip(s);
    uint32_t white = RGB(255, 255, 255);

    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    char buf[64];
    snprintf(buf, sizeof(buf), "%02d:%02d", tm.tm_hour, tm.tm_min);
    text_draw_in(s, FONT_LIGHT, DP(168), rect_make(0, DP(110), W, DP(200)), ALIGN_CENTER, white, buf);
    snprintf(buf, sizeof(buf), "%s, %d-%s", uz_weekdays[tm.tm_wday], tm.tm_mday, uz_months[tm.tm_mon]);
    text_draw_in(s, FONT_MEDIUM, DP(30), rect_make(0, DP(300), W, DP(44)), ALIGN_CENTER, WITH_ALPHA(white, 220), buf);

    /* Tizim kartasi */
    rect_t card = rect_make(DP(32), DP(410), W - DP(64), DP(180));
    gfx_fill_rrect(s, card, DP(36), RGBA(255, 255, 255, 34));
    static float cpu;
    static time_t last;
    if (t != last) { cpu = sys_cpu_usage(); last = t; }
    meminfo_t m = { 0 };
    sys_meminfo(&m);
    float mem = m.total_kb ? (float)(m.total_kb - m.available_kb) / m.total_kb : 0;
    int half = (card.w - DP(84)) / 2;
    const char *labels[2] = { "Protsessor", "Xotira" };
    float vals[2] = { cpu, mem };
    uint32_t cols[2] = { RGB(120, 170, 255), RGB(255, 150, 200) };
    for (int i = 0; i < 2; i++) {
        int x = card.x + DP(28) + i * (half + DP(28));
        text_draw(s, FONT_MEDIUM, DP(24), x, card.y + DP(28), WITH_ALPHA(white, 200), labels[i]);
        snprintf(buf, sizeof(buf), "%d%%", (int)(vals[i] * 100 + 0.5f));
        text_draw(s, FONT_SEMIBOLD, DP(44), x, card.y + DP(64), white, buf);
        ui_progress(s, rect_make(x, card.y + DP(136), half, DP(12)), vals[i], cols[i], RGBA(255, 255, 255, 50));
    }

    /* Ilovalar */
    grid_t g = home_grid();
    for (int i = 0; i < NAPPS; i++) {
        rect_t r = icon_rect(&g, i);
        int pressed = !current && ui_pressed(r);
        if (pressed) r = rect_inset(r, DP(6));
        ui_app_icon(s, apps[i], r);
        rect_t label = rect_make(r.x - DP(30), icon_rect(&g, i).y + g.icon + DP(10), r.w + DP(60), DP(40));
        text_draw_in(s, FONT_MEDIUM, DP(23), label, ALIGN_CENTER, white, apps[i]->title);
    }

    ui_status_bar(s, status_h(), white);
}

/* ---------- Ilova qatlami ---------- */
static rect_t app_content(void) { return rect_make(0, status_h(), W, H - status_h() - gesture_h()); }

static void draw_app(surface_t *s, const app_t *a) {
    gfx_reset_clip(s);
    gfx_fill_rect(s, rect_make(0, 0, W, H), theme.bg);
    rect_t c = app_content();
    gfx_set_clip(s, c);
    a->draw(s, c);
    gfx_reset_clip(s);
    ui_status_bar(s, status_h(), theme.text);
    /* Pastki ishora chizig'i: bosish yoki yuqoriga surish — bosh ekranga */
    gfx_fill_rrect(s, rect_make((W - DP(150)) / 2, H - gesture_h() / 2 - DP(5), DP(150), DP(10)), DP(5),
                   WITH_ALPHA(theme.text, 160));
}

/* src qatlamini dst ustiga alpha (0..1) va vertikal siljish bilan qo'yadi. */
static void composite(surface_t *dst, const surface_t *src, float alpha, int dy, float scale) {
    uint32_t a = (uint32_t)(alpha * 255);
    if (a == 0) return;
    float cx = W * 0.5f, cy = H * 0.5f;
    for (int y = 0; y < H; y++) {
        int sy = (int)((y - dy - cy) / scale + cy);
        if (sy < 0 || sy >= H) continue;
        uint32_t *d = dst->px + (size_t)y * dst->stride;
        const uint32_t *sp = src->px + (size_t)sy * src->stride;
        for (int x = 0; x < W; x++) {
            int sx = scale == 1.0f ? x : (int)((x - cx) / scale + cx);
            if (sx < 0 || sx >= W) continue;
            uint32_t sv = sp[sx], dv = d[x];
            if (a >= 255) { d[x] = sv; continue; }
            uint32_t ia = 255 - a;
            uint32_t rb = (((sv & 0xFF00FF) * a + (dv & 0xFF00FF) * ia) >> 8) & 0xFF00FF;
            uint32_t g = (((sv & 0x00FF00) * a + (dv & 0x00FF00) * ia) >> 8) & 0x00FF00;
            d[x] = 0xFF000000u | rb | g;
        }
    }
}

static float ease_out(float t) { return 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t); }

static int animating(void) { return anim_start >= 0; }

static void open_app(const app_t *a) {
    if (a->open) a->open();
    current = a;
    closing = NULL;
    anim_opening = 1;
    anim_start = now_s();
}

static void go_home(void) {
    if (!current) return;
    closing = current;
    current = NULL;
    anim_opening = 0;
    anim_start = now_s();
}

static void render(void) {
    draw_home(frame);
    const app_t *a = current ? current : closing;
    if (!a) return;
    float t = 1.0f;
    if (animating()) {
        t = (float)((now_s() - anim_start) / ANIM_TIME);
        if (t >= 1.0f) {
            t = 1.0f;
            anim_start = -1;
            closing = NULL;
        }
        t = ease_out(t);
        if (!anim_opening) t = 1.0f - t;
    }
    if (!closing && !current) return;
    if (t >= 1.0f) {
        draw_app(frame, a);
        return;
    }
    draw_app(layer, a);
    composite(frame, layer, t, (int)((1.0f - t) * DP(80)), 0.92f + 0.08f * t);
}

/* ---------- Hodisalar ---------- */
static void handle(const event_t *ev) {
    ptr_update(ev);
    if (ev->type == EV_KEY_PRESS && (ev->key == KEY_ESC || ev->key == KEY_HOMEPAGE || ev->key == KEY_BACK)) {
        go_home();
        return;
    }
    if (current) {
        /* Pastdan yuqoriga surish yoki pastki chiziqqa teginish — bosh ekran */
        if (ev->type == EV_POINTER_UP && ptr.start_y >= H - gesture_h() - DP(24) &&
            (ptr.start_y - ev->y > DP(90) || ev->y >= H - gesture_h() - DP(24))) {
            go_home();
            return;
        }
        if (!animating()) current->event(ev, app_content());
        return;
    }
    if (animating()) return;
    grid_t g = home_grid();
    for (int i = 0; i < NAPPS; i++)
        if (ui_tapped(ev, icon_rect(&g, i))) open_app(apps[i]);
}

static void draw_cursor(surface_t *s) {
    int x, y;
    if (!input_has_cursor(&x, &y)) return;
    gfx_fill_circle(s, x, y, DP(14), RGBA(0, 0, 0, 90));
    gfx_fill_circle(s, x, y, DP(11), RGBA(255, 255, 255, 230));
}

static void boot_splash(display_t *d) {
    double t0 = now_s();
    for (;;) {
        float t = (float)((now_s() - t0) / 1.4);
        if (t > 1) break;
        float a = t < 0.3f ? t / 0.3f : (t > 0.8f ? (1 - t) / 0.2f : 1);
        gfx_clear(frame, RGB(0, 0, 0));
        draw_logo(frame, W * 0.5f, H * 0.42f, DP(200) * (0.9f + 0.1f * ease_out(t)));
        text_draw_in(frame, FONT_SEMIBOLD, DP(44), rect_make(0, (int)(H * 0.42f) + DP(150), W, DP(60)), ALIGN_CENTER,
                     RGB(255, 255, 255), OS_NAME);
        /* Qoraga qarab xiralashtirish */
        gfx_fill_rect(frame, rect_make(0, 0, W, H), RGBA(0, 0, 0, (int)((1 - a) * 255)));
        display_present(d, frame);
        usleep(16000);
    }
}

/* ---------- Ishga tushirish ---------- */
static void setup(int w, int h, const char *fonts) {
    W = w; H = h;
    ui_scale = W / 720.0f;
    theme_set(0);
    if (font_init(fonts) < 0) fprintf(stderr, "shell: shriftlar yuklanmadi — matn ko'rinmaydi\n");
    frame = surface_create(W, H);
    layer = surface_create(W, H);
    build_wallpaper();
    sys_cpu_usage();
}

static int run_snapshot(int argc, char **argv, const char *fonts) {
    const char *out = NULL;
    int w = 720, h = 1440;
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--size") && i + 1 < argc) sscanf(argv[++i], "%dx%d", &w, &h);
        else if (!strcmp(argv[i], "--snapshot") && i + 1 < argc) out = argv[++i];
    setup(w, h, fonts);
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--dark")) theme_set(1);
        else if (!strcmp(argv[i], "--open") && i + 1 < argc) {
            const char *id = argv[++i];
            for (int k = 0; k < NAPPS; k++)
                if (!strcmp(apps[k]->id, id)) { current = apps[k]; if (current->open) current->open(); }
        } else if (!strcmp(argv[i], "--tap") && i + 1 < argc) {
            event_t ev = { 0 };
            sscanf(argv[++i], "%d,%d", &ev.x, &ev.y);
            ev.type = EV_POINTER_DOWN; handle(&ev);
            ev.type = EV_POINTER_UP; handle(&ev);
            anim_start = -1;
            closing = NULL;
        }
    }
    render();
    return surface_write_ppm(frame, out) == 0 ? 0 : 1;
}

int main(int argc, char **argv) {
    const char *fonts = getenv("NUR_FONTS") ? getenv("NUR_FONTS") : "/system/fonts";
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--snapshot")) return run_snapshot(argc, argv, fonts);

    display_t *d = NULL;
    for (int tries = 0; tries < 50 && !(d = display_open("/dev/fb0")); tries++) usleep(100000);
    if (!d) {
        fprintf(stderr, "shell: ekran topilmadi\n");
        return 1;
    }
    setup(display_width(d), display_height(d), fonts);
    int n = input_open(W, H);
    fprintf(stderr, "shell: %d ta kiritish qurilmasi\n", n);

    if (!getenv("NUR_NO_SPLASH")) boot_splash(d);

    int dirty = 1;
    time_t last_sec = 0;
    for (;;) {
        time_t sec = time(NULL);
        if (sec != last_sec) { dirty = 1; last_sec = sec; }
        if (animating()) dirty = 1;
        if (current && !animating() && current->tick && current->tick()) dirty = 1;
        if (dirty) {
            render();
            draw_cursor(frame);
            display_present(d, frame);
            dirty = 0;
        }

        int timeout = 1000;
        if (animating()) timeout = 8;
        else if (current && current->tick) timeout = 33;

        struct pollfd pfd[INPUT_MAX_DEVICES];
        int fds[INPUT_MAX_DEVICES];
        int nf = input_fds(fds, INPUT_MAX_DEVICES);
        for (int i = 0; i < nf; i++) { pfd[i].fd = fds[i]; pfd[i].events = POLLIN; pfd[i].revents = 0; }
        int r = poll(pfd, (nfds_t)nf, timeout);
        if (r < 0 && errno != EINTR) break;
        if (r > 0) {
            event_t evs[64];
            int ne = input_read(evs, 64);
            for (int i = 0; i < ne; i++) handle(&evs[i]);
            if (ne > 0) dirty = 1;
        }
    }
    display_close(d);
    return 0;
}
