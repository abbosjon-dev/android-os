/* Nur OS — "shell": tizimning grafik qobig'i.
 *
 * Bosh ekran, ilovalarni ochish/yopish, holat paneli va ishora (gesture)
 * boshqaruvi. Ekranga DRM/KMS orqali chizadi, kiritishni /dev/input'dan oladi.
 *
 * Kompozitor: har bir ilova alohida jarayonda (apphost) ishlaydi va umumiy
 * xotiradagi buferga chizadi; shell tayyor kadrlarni ekranga joylaydi
 * (protokol: ipc.h). Ilova yiqilsa — shell ishlashda davom etadi.
 *
 * Test rejimi (ekransiz):  shell --snapshot out.ppm [--open ID] [--tap X,Y] [--text MATN]
 *                          [--panel] [--notify MATN] [--dark] [--wait SONIYA]
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "apps.h"
#include "display.h"
#include "ipc.h"
#include "keyboard.h"
#include "notify.h"
#include "prefs.h"
#include "sysinfo.h"
#include "ui.h"

#define apps  nur_apps
#define NAPPS nur_app_count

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

/* ---------- Ilova jarayonlari (kompozitor) ---------- */
#define APPHOST "/system/bin/apphost"

typedef struct {
    pid_t pid;
    int sock;
    uint32_t *shm;
    surface_t *cache;          /* oxirgi tayyor kadr */
    int has_frame;
    int wants_kbd, sent_kbd, sent_dark, sent_anim;
    int done_pending;          /* FRAME_DONE yuborilmagan (ilova fonda) */
} remote_t;

static remote_t remotes[32];
static int use_remote;          /* 1 — ilovalar alohida jarayonlarda */

static int app_index(const app_t *a) {
    for (int i = 0; i < NAPPS; i++)
        if (apps[i] == a) return i;
    return -1;
}

static remote_t *remote_of(const app_t *a) {
    if (!use_remote || !a) return NULL;
    int i = app_index(a);
    return i >= 0 ? &remotes[i] : NULL;
}

static void remote_send(remote_t *r, ipc_msg_t *m) {
    if (r->pid > 0) send(r->sock, m, sizeof(*m), MSG_NOSIGNAL | MSG_DONTWAIT);
}

static rect_t content_for(int kbd) {
    return rect_make(0, status_h(), W, H - status_h() - gesture_h() - (kbd ? kbd_height() : 0));
}

static void remote_configure(remote_t *r) {
    rect_t c = content_for(r->wants_kbd);
    ipc_msg_t m = { .type = MSG_CONFIGURE, .a = W, .b = H, .rx = c.x, .ry = c.y, .rw = c.w, .rh = c.h,
                    .dark = theme.dark, .anim = ui_animations() };
    r->sent_kbd = r->wants_kbd;
    r->sent_dark = theme.dark;
    r->sent_anim = ui_animations();
    remote_send(r, &m);
}

static int remote_start(const app_t *a, remote_t *r) {
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) < 0) return -1;
    int mfd = memfd_create(a->id, MFD_CLOEXEC);
    size_t size = (size_t)W * H * 4;
    if (mfd < 0 || ftruncate(mfd, (off_t)size) < 0) { close(sv[0]); close(sv[1]); if (mfd >= 0) close(mfd); return -1; }
    void *mem = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, mfd, 0);
    if (mem == MAP_FAILED) { close(sv[0]); close(sv[1]); close(mfd); return -1; }
    pid_t pid = fork();
    if (pid == 0) {
        /* fd 3 — soket, fd 4 — umumiy xotira (avval yuqori raqamlarga ko'chiramiz) */
        int s2 = fcntl(sv[1], F_DUPFD, 10), m2 = fcntl(mfd, F_DUPFD, 10);
        dup2(s2, IPC_SOCK_FD);
        dup2(m2, IPC_SHM_FD);
        /* Cheklovlar: alohida uid, shaxsiy papka, ruxsatlar, seccomp (sandbox.c) */
        if (sandbox_enter(a->id, app_index(a), a->perms) < 0) _exit(126);
        execl(APPHOST, a->id, a->id, (char *)NULL);
        _exit(127);
    }
    close(sv[1]);
    close(mfd);
    if (pid < 0) { close(sv[0]); munmap(mem, size); return -1; }
    r->pid = pid;
    r->sock = sv[0];
    r->shm = mem;
    if (!r->cache) r->cache = surface_create(W, H);
    r->has_frame = 0;
    r->wants_kbd = 0;
    r->done_pending = 0;
    remote_configure(r);
    fprintf(stderr, "shell: %s ilovasi ishga tushdi (pid %d)\n", a->id, pid);
    return 0;
}

static void remote_stop(remote_t *r) {
    if (r->sock > 0) close(r->sock);
    if (r->shm) munmap(r->shm, (size_t)W * H * 4);
    r->pid = 0;
    r->sock = -1;
    r->shm = NULL;
    r->has_frame = 0;
}

/* Ilovadan kelgan xabarlarni o'qiydi. Ekran yangilanishi kerak bo'lsa 1. */
static int remote_read(const app_t *a, remote_t *r) {
    int changed = 0;
    ipc_msg_t m;
    while (r->pid > 0 && recv(r->sock, &m, sizeof(m), MSG_DONTWAIT) == (ssize_t)sizeof(m)) {
        switch (m.type) {
        case MSG_COMMIT: {
            int y0 = status_h(), y1 = H - gesture_h();
            memcpy(r->cache->px + (size_t)y0 * W, r->shm + (size_t)y0 * W, (size_t)(y1 - y0) * W * 4);
            r->has_frame = 1;
            r->wants_kbd = m.a;
            if (r->wants_kbd != r->sent_kbd) remote_configure(r);
            if (a == current) {
                ipc_msg_t d = { .type = MSG_FRAME_DONE };
                remote_send(r, &d);
            } else {
                r->done_pending = 1; /* fonda — keyingi kadr kerak emas */
            }
            changed = 1;
            break;
        }
        case MSG_NOTIFY:
            notify_post(m.text, m.text2);
            changed = 1;
            break;
        case MSG_SET_PREF:
            m.text[sizeof(m.text) - 1] = 0;
            prefs_set_int(m.text, m.a);
            if (!strcmp(m.text, "dark_mode")) theme_set(m.a);
            changed = 1;
            break;
        case MSG_SYSTEM:
            if (!(a->perms & PERM_SYSTEM)) {
                fprintf(stderr, "shell: %s ilovasida tizim ruxsati yo'q — so'rov rad etildi\n", a->id);
                notify_post(a->title, "Bu amal uchun ruxsat yoʻq");
                changed = 1;
            } else if (m.a == SYS_REQ_REBOOT) {
                ui_request_reboot();
            } else if (m.a == SYS_REQ_POWEROFF) {
                ui_request_poweroff();
            }
            break;
        }
    }
    return changed;
}

/* ---------- Ilova qatlami ---------- */
static int kbd_on(void) {
    remote_t *r = remote_of(current);
    if (r) return r->wants_kbd;
    return current && current->wants_keyboard && current->wants_keyboard();
}
static rect_t kbd_rect(void) { return rect_make(0, H - gesture_h() - kbd_height(), W, kbd_height()); }
static uint32_t kbd_bg(void) { return theme.dark ? RGB(22, 24, 31) : RGB(214, 217, 226); }

static rect_t app_content(void) {
    int h = H - status_h() - gesture_h() - (kbd_on() ? kbd_height() : 0);
    return rect_make(0, status_h(), W, h);
}

static void draw_app(surface_t *s, const app_t *a) {
    gfx_reset_clip(s);
    gfx_fill_rect(s, rect_make(0, 0, W, H), theme.bg);
    rect_t c = a == current ? app_content() : rect_make(0, status_h(), W, H - status_h() - gesture_h());
    remote_t *r = remote_of(a);
    if (r) {
        /* Ilova jarayonining oxirgi kadri */
        if (r->has_frame) {
            int y0 = status_h(), y1 = H - gesture_h() - (a == current && kbd_on() ? kbd_height() : 0);
            for (int y = y0; y < y1; y++)
                memcpy(s->px + (size_t)y * s->stride, r->cache->px + (size_t)y * W, (size_t)W * 4);
        } else {
            text_draw_in(s, FONT_REGULAR, DP(28), c, ALIGN_CENTER, theme.text2, "Yuklanmoqda...");
        }
    } else {
        gfx_set_clip(s, c);
        a->draw(s, c);
    }
    gfx_reset_clip(s);
    if (a == current && kbd_on()) {
        gfx_fill_rect(s, rect_make(0, H - gesture_h(), W, gesture_h()), kbd_bg());
        kbd_draw(s, kbd_rect());
    }
    ui_status_bar(s, status_h(), theme.text);
    /* Pastki ishora chizig'i: bosish yoki yuqoriga surish — bosh ekranga */
    gfx_fill_rrect(s, rect_make((W - DP(150)) / 2, H - gesture_h() / 2 - DP(5), DP(150), DP(10)), DP(5),
                   WITH_ALPHA(theme.text, 160));
}

/* src qatlamini dst ustiga alpha (0..1), vertikal siljish va masshtab bilan qo'yadi. */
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
    remote_t *r = remote_of(a);
    if (r) {
        if (r->pid <= 0 && remote_start(a, r) < 0) {
            notify_post(a->title, "Ilovani ishga tushirib boʻlmadi");
            return;
        }
        ipc_msg_t m = { .type = MSG_OPEN };
        remote_send(r, &m);
        if (r->done_pending) {
            ipc_msg_t d = { .type = MSG_FRAME_DONE };
            remote_send(r, &d);
            r->done_pending = 0;
        }
    } else if (a->open) {
        a->open();
    }
    kbd_reset();
    current = a;
    closing = NULL;
    anim_opening = 1;
    anim_start = ui_animations() ? now_s() : -1;
}

static void go_home(void) {
    if (!current) return;
    remote_t *r = remote_of(current);
    if (r) {
        /* Bosilgan tugmalar "osilib" qolmasligi uchun bosishni bekor qilamiz */
        ipc_msg_t m = { .type = MSG_EVENT, .ev = { .type = EV_POINTER_UP, .x = -10000, .y = -10000 } };
        remote_send(r, &m);
        ipc_msg_t c = { .type = MSG_CLOSE };
        remote_send(r, &c);
    } else if (current->close) {
        current->close();
    }
    kbd_reset();
    closing = ui_animations() ? current : NULL;
    current = NULL;
    anim_opening = 0;
    anim_start = ui_animations() ? now_s() : -1;
}

/* ---------- Tezkor panel (yuqoridan pastga surish) ---------- */
static float panel_pos, panel_target;
static int panel_drag;

static int panel_h(void) { return DP(820); }
static int panel_y(void) { return (int)((panel_pos - 1.0f) * panel_h()); }
static int panel_visible(void) { return panel_pos > 0.001f || panel_drag; }
static int panel_moving(void) { return !panel_drag && fabsf(panel_pos - panel_target) > 0.001f; }

typedef struct { rect_t card, dark, anim, clear; } panel_layout_t;

static panel_layout_t panel_layout(void) {
    panel_layout_t l;
    int y0 = panel_y();
    l.card = rect_make(0, y0, W, panel_h());
    int tw = (W - DP(64) - DP(20)) / 2;
    l.dark = rect_make(DP(32), y0 + DP(220), tw, DP(120));
    l.anim = rect_make(DP(32) + tw + DP(20), y0 + DP(220), tw, DP(120));
    l.clear = rect_make(W - DP(32) - DP(170), y0 + DP(380), DP(170), DP(56));
    return l;
}

static void panel_tile(surface_t *s, rect_t r, const char *label, const char *state, int on) {
    uint32_t bg = on ? theme.accent : theme.surface2;
    if (ui_pressed(r)) bg = color_mix(bg, RGB(0, 0, 0), 30);
    gfx_fill_rrect(s, r, DP(30), bg);
    uint32_t fg = on ? RGB(255, 255, 255) : theme.text;
    text_draw(s, FONT_SEMIBOLD, DP(27), r.x + DP(28), r.y + DP(22), fg, label);
    text_draw(s, FONT_REGULAR, DP(23), r.x + DP(28), r.y + DP(64), on ? RGBA(255, 255, 255, 210) : theme.text2, state);
}

static void draw_panel(surface_t *s) {
    if (!panel_visible()) return;
    gfx_fill_rect(s, rect_make(0, 0, W, H), RGBA(0, 0, 0, (int)(150 * panel_pos)));
    panel_layout_t l = panel_layout();
    gfx_shadow(s, l.card, DP(48), DP(40), RGBA(0, 0, 0, 90));
    gfx_fill_rrect(s, rect_make(0, l.card.y - DP(60), W, panel_h() + DP(60)), DP(48), theme.surface);

    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    char buf[64];
    snprintf(buf, sizeof(buf), "%02d:%02d", tm.tm_hour, tm.tm_min);
    text_draw(s, FONT_LIGHT, DP(84), DP(32), l.card.y + DP(56), theme.text, buf);
    snprintf(buf, sizeof(buf), "%s, %d-%s", uz_weekdays[tm.tm_wday], tm.tm_mday, uz_months[tm.tm_mon]);
    text_draw(s, FONT_MEDIUM, DP(26), DP(36), l.card.y + DP(160), theme.text2, buf);

    panel_tile(s, l.dark, "Tungi rejim", theme.dark ? "Yoqilgan" : "Oʻchiq", theme.dark);
    panel_tile(s, l.anim, "Animatsiyalar", ui_animations() ? "Yoqilgan" : "Oʻchiq", ui_animations());

    text_draw(s, FONT_SEMIBOLD, DP(22), DP(36), l.card.y + DP(392), theme.text2, "BILDIRISHNOMALAR");
    int n = notify_count();
    if (n > 0) text_draw_in(s, FONT_MEDIUM, DP(24), l.clear, ALIGN_RIGHT, theme.accent, "Tozalash");
    if (n == 0)
        text_draw_in(s, FONT_REGULAR, DP(26), rect_make(0, l.card.y + DP(500), W, DP(60)), ALIGN_CENTER, theme.text2,
                     "Yangi bildirishnoma yoʻq");
    for (int i = 0; i < n && i < 3; i++) {
        const notification_t *nt = notify_get(i);
        rect_t r = rect_make(DP(32), l.card.y + DP(450) + i * DP(104), W - DP(64), DP(92));
        gfx_fill_rrect(s, r, DP(24), theme.bg);
        text_draw(s, FONT_SEMIBOLD, DP(23), r.x + DP(24), r.y + DP(12), theme.text, nt->app);
        text_draw(s, FONT_REGULAR, DP(23), r.x + DP(24), r.y + DP(48), theme.text2, nt->text);
        struct tm wt;
        localtime_r(&nt->when, &wt);
        snprintf(buf, sizeof(buf), "%02d:%02d", wt.tm_hour, wt.tm_min);
        text_draw_in(s, FONT_REGULAR, DP(22), rect_make(r.x, r.y + DP(12), r.w - DP(24), DP(32)), ALIGN_RIGHT, theme.text2, buf);
    }
    gfx_fill_rrect(s, rect_make((W - DP(90)) / 2, l.card.y + panel_h() - DP(28), DP(90), DP(10)), DP(5), theme.surface2);
}

/* Tezkor panel hodisani o'ziga olsa 1 qaytaradi. */
static int panel_handle(const event_t *ev) {
    if (ev->type == EV_POINTER_DOWN && !panel_visible() && ev->y < status_h() + DP(16)) {
        panel_drag = 1;
        panel_pos = 0;
        return 1;
    }
    if (panel_drag) {
        if (ev->type == EV_POINTER_MOVE || ev->type == EV_POINTER_UP) {
            float base = panel_target;
            float p = base + (float)(ev->y - ptr.start_y) / panel_h();
            panel_pos = p < 0 ? 0 : (p > 1 ? 1 : p);
        }
        if (ev->type == EV_POINTER_UP) {
            panel_drag = 0;
            int tap = abs(ev->y - ptr.start_y) < DP(28);
            if (panel_target == 1 && tap) {
                /* Ochiq paneldagi teginish */
                panel_pos = 1;
                panel_layout_t l = panel_layout();
                if (ui_tapped(ev, l.dark)) theme_toggle();
                else if (ui_tapped(ev, l.anim)) ui_set_animations(!ui_animations());
                else if (notify_count() > 0 && ui_tapped(ev, l.clear)) notify_clear();
                else if (!rect_contains(l.card, ev->x, ev->y)) panel_target = 0;
            } else {
                panel_target = panel_pos > (panel_target == 1 ? 0.75f : 0.3f) ? 1.0f : 0.0f;
            }
            if (!ui_animations()) panel_pos = panel_target;
        }
        return 1;
    }
    if (panel_target == 1 && ev->type == EV_POINTER_DOWN) {
        panel_drag = 1;
        return 1;
    }
    return panel_visible();
}

static void panel_step(void) {
    if (!panel_moving()) return;
    panel_pos += (panel_target - panel_pos) * 0.3f;
    if (fabsf(panel_pos - panel_target) < 0.002f) panel_pos = panel_target;
}

/* ---------- Bildirishnoma banneri ---------- */
static int draw_banner(surface_t *s) {
    float v;
    const notification_t *nt = notify_banner(&v);
    if (!nt || panel_visible()) return nt != NULL;
    int y = status_h() + DP(8) - (int)((1.0f - ease_out(v)) * DP(40));
    uint32_t a = (uint32_t)(255 * v);
    rect_t r = rect_make(DP(24), y, W - DP(48), DP(108));
    gfx_shadow(s, rect_make(r.x, r.y + DP(8), r.w, r.h), DP(32), DP(30), RGBA(0, 0, 0, (int)(70 * v)));
    gfx_fill_rrect(s, r, DP(32), WITH_ALPHA(theme.surface, a));
    gfx_fill_circle(s, r.x + DP(54), r.y + r.h / 2.0f, DP(26), WITH_ALPHA(theme.accent, a));
    text_draw_in(s, FONT_SEMIBOLD, DP(28), rect_make(r.x + DP(28), r.y, DP(52), r.h), ALIGN_CENTER, RGBA(255, 255, 255, a), "!");
    text_draw(s, FONT_SEMIBOLD, DP(24), r.x + DP(100), r.y + DP(16), WITH_ALPHA(theme.text, a), nt->app);
    text_draw(s, FONT_REGULAR, DP(24), r.x + DP(100), r.y + DP(54), WITH_ALPHA(theme.text2, a), nt->text);
    return 1;
}

static int render(void) {
    int busy = 0;
    draw_home(frame);
    const app_t *a = current ? current : closing;
    if (a) {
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
        if (closing || current) {
            if (t >= 1.0f) {
                draw_app(frame, a);
            } else {
                draw_app(layer, a);
                composite(frame, layer, t, (int)((1.0f - t) * DP(80)), 0.92f + 0.08f * t);
            }
        }
    }
    panel_step();
    draw_panel(frame);
    busy |= draw_banner(frame);
    busy |= panel_moving() || animating();
    return busy;
}

/* ---------- Hodisalar ---------- */
static int shift_down;

static void deliver(const event_t *ev) {
    if (!current || animating()) return;
    remote_t *r = remote_of(current);
    if (r) {
        ipc_msg_t m = { .type = MSG_EVENT, .ev = *ev };
        remote_send(r, &m);
    } else {
        current->event(ev, app_content());
    }
}

/* Yiqilgan ilova jarayonlarini aniqlaydi. */
static int reap_children(void) {
    int changed = 0, status;
    pid_t pid;
    while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
        for (int i = 0; i < NAPPS; i++) {
            if (remotes[i].pid != pid) continue;
            int crashed = !(WIFEXITED(status) && WEXITSTATUS(status) == 0);
            fprintf(stderr, "shell: %s ilovasi to'xtadi (holat %d)\n", apps[i]->id, status);
            remote_stop(&remotes[i]);
            if (crashed) {
                char msg[96];
                snprintf(msg, sizeof(msg), "%s kutilmaganda toʻxtadi", apps[i]->title);
                notify_post("Tizim", msg);
            }
            if (current == apps[i]) {
                current = NULL;
                closing = NULL;
                anim_start = -1;
            }
            changed = 1;
        }
    }
    return changed;
}

static void handle(const event_t *ev) {
    if (ev->type == EV_KEY_PRESS || ev->type == EV_KEY_RELEASE) {
        if (ev->key == KEY_LEFTSHIFT || ev->key == KEY_RIGHTSHIFT) {
            shift_down = ev->type == EV_KEY_PRESS;
            return;
        }
        if (ev->type == EV_KEY_RELEASE) return;
    }
    if (ev->type != EV_TEXT) ptr_update(ev);

    if (ev->type == EV_KEY_PRESS && (ev->key == KEY_ESC || ev->key == KEY_HOMEPAGE || ev->key == KEY_BACK)) {
        if (panel_target > 0) { panel_target = 0; if (!ui_animations()) panel_pos = 0; }
        else go_home();
        return;
    }
    if (ev->type <= EV_POINTER_UP && panel_handle(ev)) return;

    if (!current) {
        if (animating()) return;
        grid_t g = home_grid();
        for (int i = 0; i < NAPPS; i++)
            if (ui_tapped(ev, icon_rect(&g, i))) open_app(apps[i]);
        return;
    }

    /* Pastdan yuqoriga surish yoki pastki chiziqqa teginish — bosh ekran */
    if (ev->type == EV_POINTER_UP && ptr.start_y >= H - gesture_h() - DP(24) &&
        (ptr.start_y - ev->y > DP(90) || ev->y >= H - gesture_h() - DP(24))) {
        go_home();
        return;
    }
    /* Ekran klaviaturasi */
    if (kbd_on() && ev->type <= EV_POINTER_UP && rect_contains(kbd_rect(), ptr.start_x, ptr.start_y)) {
        event_t out;
        if (kbd_event(ev, kbd_rect(), &out)) deliver(&out);
        return;
    }
    deliver(ev);
    /* Jismoniy klaviatura: harf tugmalari matnga aylantiriladi */
    if (ev->type == EV_KEY_PRESS) {
        event_t t = { .type = EV_TEXT };
        if (keymap_text(ev->key, shift_down, t.text, sizeof(t.text))) deliver(&t);
    }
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
    sandbox_migrate();
    prefs_load();
    theme_set(prefs_get_int("dark_mode", 0));
    if (font_init(fonts) < 0) fprintf(stderr, "shell: shriftlar yuklanmadi — matn ko'rinmaydi\n");
    frame = surface_create(W, H);
    layer = surface_create(W, H);
    build_wallpaper();
    sys_cpu_usage();
}

static void tap(int x, int y) {
    event_t ev = { 0 };
    ev.x = x; ev.y = y;
    ev.type = EV_POINTER_DOWN; handle(&ev);
    ev.type = EV_POINTER_UP; handle(&ev);
    anim_start = -1;
    closing = NULL;
    panel_pos = panel_target;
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
        else if (!strcmp(argv[i], "--panel")) panel_pos = panel_target = 1;
        else if (!strcmp(argv[i], "--notify") && i + 1 < argc) notify_post("Tizim", argv[++i]);
        else if (!strcmp(argv[i], "--open") && i + 1 < argc) {
            const char *id = argv[++i];
            for (int k = 0; k < NAPPS; k++)
                if (!strcmp(apps[k]->id, id)) open_app(apps[k]);
            anim_start = -1;
        } else if (!strcmp(argv[i], "--tap") && i + 1 < argc) {
            int x = 0, y = 0;
            sscanf(argv[++i], "%d,%d", &x, &y);
            tap(x, y);
        } else if (!strcmp(argv[i], "--wait") && i + 1 < argc) {
            /* Ilova fon ishlarini (masalan, tarmoq so'rovi) kutish */
            double until = now_s() + atof(argv[++i]);
            while (now_s() < until) {
                if (current && current->tick) current->tick();
                usleep(50000);
            }
        } else if (!strcmp(argv[i], "--text") && i + 1 < argc) {
            /* Matnni ekran klaviaturasidan kiritilgandek yuboradi */
            const char *p = argv[++i];
            while (*p) {
                event_t ev = { .type = EV_TEXT };
                int n = 1;
                while (p[n] && ((unsigned char)p[n] & 0xC0) == 0x80) n++;
                if (*p == '\n') { ev.type = EV_KEY_PRESS; ev.key = KEY_ENTER; }
                else memcpy(ev.text, p, (size_t)n);
                handle(&ev);
                p += n;
            }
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
    for (int tries = 0; tries < 50 && !(d = display_open()); tries++) usleep(100000);
    if (!d) {
        fprintf(stderr, "shell: ekran topilmadi\n");
        return 1;
    }
    setup(display_width(d), display_height(d), fonts);
    use_remote = !getenv("NUR_INPROC") && access(APPHOST, X_OK) == 0;
    fprintf(stderr, "shell: ilovalar %s\n", use_remote ? "alohida jarayonlarda" : "shell ichida");
    signal(SIGPIPE, SIG_IGN);
    int n = input_open(W, H);
    fprintf(stderr, "shell: %d ta kiritish qurilmasi\n", n);

    if (!getenv("NUR_NO_SPLASH")) boot_splash(d);

    int dirty = 1, busy = 0;
    time_t last_sec = 0;
    for (;;) {
        time_t sec = time(NULL);
        if (sec != last_sec) { dirty = 1; last_sec = sec; }
        if (busy) dirty = 1;
        if (current && !remote_of(current) && !animating() && current->tick && current->tick()) dirty = 1;
        if (use_remote) {
            if (reap_children()) dirty = 1;
            for (int i = 0; i < NAPPS; i++) {
                remote_t *r = &remotes[i];
                if (r->pid <= 0) continue;
                if (r->sent_dark != theme.dark || r->sent_anim != ui_animations()) remote_configure(r);
                if (remote_read(apps[i], r)) dirty = 1;
            }
        }
        if (dirty) {
            busy = render();
            draw_cursor(frame);
            display_present(d, frame);
            dirty = 0;
        }

        int timeout = 1000;
        if (busy) timeout = 12;
        else if (current && !remote_of(current) && current->tick) timeout = 33;
        else if (use_remote) timeout = 250; /* yiqilgan ilovalarni tekshirish uchun */

        struct pollfd pfd[INPUT_MAX_DEVICES + 32];
        int fds[INPUT_MAX_DEVICES];
        int nf = input_fds(fds, INPUT_MAX_DEVICES);
        for (int i = 0; i < nf; i++) { pfd[i].fd = fds[i]; pfd[i].events = POLLIN; pfd[i].revents = 0; }
        int ninput = nf;
        for (int i = 0; use_remote && i < NAPPS; i++)
            if (remotes[i].pid > 0) { pfd[nf].fd = remotes[i].sock; pfd[nf].events = POLLIN; pfd[nf].revents = 0; nf++; }
        int r = poll(pfd, (nfds_t)nf, timeout);
        if (r < 0 && errno != EINTR) break;
        for (int i = ninput; r > 0 && i < nf; i++)
            if (pfd[i].revents) dirty = 1;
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
