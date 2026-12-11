/* Nur OS — Sozlamalar ilovasi. */
#include <linux/input-event-codes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/statvfs.h>

#include "../apps.h"
#include "../prefs.h"
#include "../sysinfo.h"
#include "../ui.h"

static int confirm; /* 0 — yo'q, 1 — qayta yuklash, 2 — o'chirish */
static int page;    /* 0 — asosiy, 1 — ilovalar va ruxsatlar */

static void icon(surface_t *s, rect_t r) {
    float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f, R = r.w * 0.27f;
    uint32_t w = RGB(255, 255, 255);
    for (int i = 0; i < 8; i++) {
        float a = (float)i * (float)M_PI / 4.0f;
        gfx_line(s, cx + cosf(a) * R * 0.6f, cy + sinf(a) * R * 0.6f,
                 cx + cosf(a) * R * 1.25f, cy + sinf(a) * R * 1.25f, r.w * 0.11f, w);
    }
    gfx_fill_circle(s, cx, cy, R, w);
    gfx_fill_circle(s, cx, cy, R * 0.45f, RGB(92, 100, 120));
}

static void open_app(void) { confirm = 0; page = 0; }

#define INFO_ROWS 7
typedef struct { const char *label; char value[128]; } row_t;

static int collect(row_t *rows) {
    int n = 0;
    char rel[96], mach[32];
    sys_kernel(rel, sizeof(rel), mach, sizeof(mach));
    meminfo_t m = { 0 };
    sys_meminfo(&m);

    rows[n].label = "Tizim";
    snprintf(rows[n++].value, sizeof(rows[0].value), "%s %s", OS_NAME, OS_VERSION);
    rows[n].label = "Kernel";
    snprintf(rows[n++].value, sizeof(rows[0].value), "%s", rel);
    rows[n].label = "Arxitektura";
    snprintf(rows[n++].value, sizeof(rows[0].value), "%s", mach);
    rows[n].label = "Protsessor";
    snprintf(rows[n++].value, sizeof(rows[0].value), "%d yadro", sys_cpu_count());
    rows[n].label = "Operativ xotira";
    snprintf(rows[n++].value, sizeof(rows[0].value), "%ld MB", m.total_kb / 1024);
    rows[n].label = "Disk (/data)";
    struct statvfs vfs;
    if (statvfs(data_dir(), &vfs) == 0 && vfs.f_blocks > 0) {
        unsigned long long total = (unsigned long long)vfs.f_blocks * vfs.f_frsize;
        unsigned long long avail = (unsigned long long)vfs.f_bavail * vfs.f_frsize;
        snprintf(rows[n++].value, sizeof(rows[0].value), "%llu / %llu MB bo'sh", avail >> 20, total >> 20);
    } else {
        snprintf(rows[n++].value, sizeof(rows[0].value), "mavjud emas");
    }
    rows[n].label = "Ish vaqti";
    format_duration(sys_uptime(), rows[n++].value, sizeof(rows[0].value));
    return n;
}

typedef struct { rect_t toggles, dark, anim, apps, info, reboot, power; } layout_t;

static layout_t layout(rect_t c) {
    layout_t l;
    int x = c.x + DP(24), w = c.w - DP(48);
    l.toggles = rect_make(x, c.y + DP(112), w, 2 * DP(96));
    l.dark = rect_make(x, l.toggles.y, w, DP(96));
    l.anim = rect_make(x, l.toggles.y + DP(96), w, DP(96));
    l.apps = rect_make(x, l.toggles.y + l.toggles.h + DP(20), w, DP(96));
    l.info = rect_make(x, l.apps.y + l.apps.h + DP(56), w, INFO_ROWS * DP(76));
    int by = l.info.y + l.info.h + DP(40), bw = (w - DP(16)) / 2;
    l.reboot = rect_make(x, by, bw, DP(88));
    l.power = rect_make(x + bw + DP(16), by, bw, DP(88));
    return l;
}

static void toggle_row(surface_t *s, rect_t r, const char *label, int on, int divider) {
    text_draw_in(s, FONT_MEDIUM, DP(28), rect_make(r.x + DP(28), r.y, r.w, r.h), ALIGN_LEFT, theme.text, label);
    ui_toggle(s, rect_make(r.x + r.w - DP(28) - DP(84), r.y + (r.h - DP(48)) / 2, DP(84), DP(48)), on);
    if (divider) gfx_fill_rect(s, rect_make(r.x + DP(28), r.y + r.h - 1, r.w - DP(56), 1), theme.divider);
}

/* ---------- Ilovalar va ruxsatlar ---------- */
static rect_t back_button(rect_t c) { return rect_make(c.x + DP(12), c.y + DP(8), DP(280), DP(80)); }

static void perms_text(unsigned perms, char *buf, int len) {
    buf[0] = 0;
    if (perms & PERM_INTERNET) snprintf(buf + strlen(buf), (size_t)(len - (int)strlen(buf)), "Internet");
    if (perms & PERM_SYSTEM)
        snprintf(buf + strlen(buf), (size_t)(len - (int)strlen(buf)), "%sQayta yuklash, oʻchirish", buf[0] ? ", " : "");
    if (!buf[0]) snprintf(buf, (size_t)len, "Ruxsat soʻramaydi");
}

static void draw_apps(surface_t *s, rect_t c) {
    gfx_fill_rect(s, c, theme.bg);
    rect_t back = back_button(c);
    if (ui_pressed(back)) gfx_fill_rrect(s, back, DP(20), theme.surface2);
    text_draw_in(s, FONT_MEDIUM, DP(30), rect_inset(back, DP(16)), ALIGN_LEFT, theme.accent, "‹ Sozlamalar");
    text_draw(s, FONT_SEMIBOLD, DP(44), c.x + DP(32), c.y + DP(100), theme.text, "Ilovalar va ruxsatlar");

    int x = c.x + DP(24), w = c.w - DP(48), rh = DP(100);
    rect_t card = rect_make(x, c.y + DP(180), w, nur_app_count * rh);
    gfx_fill_rrect(s, card, DP(28), theme.surface);
    for (int i = 0; i < nur_app_count; i++) {
        const app_t *a = nur_apps[i];
        rect_t r = rect_make(x, card.y + i * rh, w, rh);
        ui_app_icon(s, a, rect_make(r.x + DP(24), r.y + DP(18), DP(64), DP(64)));
        text_draw(s, FONT_MEDIUM, DP(28), r.x + DP(112), r.y + DP(16), theme.text, a->title);
        char p[96], sub[128];
        perms_text(a->perms, p, sizeof(p));
        snprintf(sub, sizeof(sub), "uid %d · %s", sandbox_uid(i), p);
        text_draw(s, FONT_REGULAR, DP(23), r.x + DP(112), r.y + DP(56), theme.text2, sub);
        if (i < nur_app_count - 1) gfx_fill_rect(s, rect_make(r.x + DP(112), r.y + rh - 1, r.w - DP(136), 1), theme.divider);
    }
    text_wrap(s, FONT_REGULAR, DP(23), rect_make(x + DP(8), card.y + card.h + DP(24), w - DP(16), DP(200)), DP(34),
              theme.text2,
              "Har bir ilova alohida jarayonda, oʻz foydalanuvchisi (uid) bilan ishlaydi va faqat oʻz "
              "papkasiga yoza oladi. Internet ruxsati boʻlmagan ilova tarmoqqa chiqa olmaydi.",
              4, NULL, NULL);
}

static void draw(surface_t *s, rect_t c) {
    if (page == 1) { draw_apps(s, c); return; }
    gfx_fill_rect(s, c, theme.bg);
    ui_header(s, c, "Sozlamalar");
    layout_t l = layout(c);

    gfx_fill_rrect(s, l.toggles, DP(28), theme.surface);
    toggle_row(s, l.dark, "Tungi rejim", theme.dark, 1);
    toggle_row(s, l.anim, "Animatsiyalar", ui_animations(), 0);

    gfx_fill_rrect(s, l.apps, DP(28), ui_pressed(l.apps) ? theme.surface2 : theme.surface);
    text_draw_in(s, FONT_MEDIUM, DP(28), rect_make(l.apps.x + DP(28), l.apps.y, l.apps.w, l.apps.h), ALIGN_LEFT,
                 theme.text, "Ilovalar va ruxsatlar");
    text_draw_in(s, FONT_REGULAR, DP(36), rect_make(l.apps.x, l.apps.y, l.apps.w - DP(32), l.apps.h), ALIGN_RIGHT,
                 theme.text2, "›");

    text_draw(s, FONT_SEMIBOLD, DP(22), l.info.x + DP(8), l.info.y - DP(40), theme.text2, "QURILMA");
    gfx_fill_rrect(s, l.info, DP(28), theme.surface);
    row_t rows[INFO_ROWS];
    int n = collect(rows);
    for (int i = 0; i < n; i++) {
        rect_t r = rect_make(l.info.x + DP(28), l.info.y + i * DP(76), l.info.w - DP(56), DP(76));
        text_draw_in(s, FONT_REGULAR, DP(26), r, ALIGN_LEFT, theme.text, rows[i].label);
        text_draw_in(s, FONT_REGULAR, DP(24), r, ALIGN_RIGHT, theme.text2, rows[i].value);
        if (i < n - 1) gfx_fill_rect(s, rect_make(r.x, r.y + r.h - 1, r.w, 1), theme.divider);
    }

    if (confirm) {
        ui_button(s, l.reboot, "Bekor qilish", theme.surface2, theme.text, DP(26));
        ui_button(s, l.power, confirm == 1 ? "Ha, qayta yuklash" : "Ha, oʻchirish", theme.danger, RGB(255, 255, 255), DP(24));
    } else {
        ui_button(s, l.reboot, "Qayta yuklash", theme.surface, theme.text, DP(26));
        ui_button(s, l.power, "Oʻchirish", theme.surface, theme.danger, DP(26));
    }
}

static void event(const event_t *ev, rect_t c) {
    if (page == 1) {
        if (ui_tapped(ev, back_button(c)) || (ev->type == EV_KEY_PRESS && ev->key == KEY_BACKSPACE)) page = 0;
        return;
    }
    layout_t l = layout(c);
    if (ui_tapped(ev, l.apps)) { page = 1; return; }
    if (ui_tapped(ev, l.dark)) theme_toggle();
    if (ui_tapped(ev, l.anim)) ui_set_animations(!ui_animations());
    if (confirm) {
        if (ui_tapped(ev, l.reboot)) confirm = 0;
        if (ui_tapped(ev, l.power)) {
            if (confirm == 1) ui_request_reboot();
            else ui_request_poweroff();
        }
    } else {
        if (ui_tapped(ev, l.reboot)) confirm = 1;
        if (ui_tapped(ev, l.power)) confirm = 2;
    }
}

const app_t app_settings = {
    .id = "settings", .title = "Sozlamalar",
    .c1 = RGB(140, 148, 168), .c2 = RGB(84, 92, 112),
    .icon = icon, .open = open_app, .draw = draw, .event = event,
    .perms = PERM_SYSTEM,
};
