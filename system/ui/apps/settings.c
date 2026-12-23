/* Nur OS — Sozlamalar ilovasi. */
#include <linux/input-event-codes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/statvfs.h>
#include <time.h>

#include "../audio.h"
#include "../apps.h"
#include "../perms.h"
#include "../pkgdb.h"
#include "../prefs.h"
#include "../sysinfo.h"
#include "../ui.h"
#include "settings_wifi.h"

static int confirm; /* 0 — yo'q, 1 — qayta yuklash, 2 — o'chirish */
static pkg_app_t inst[PKGDB_MAX];
static int ninst;
static int page;    /* 0 — asosiy, 1 — ilovalar va ruxsatlar, 2 — bitta ilova, 3 — Wi-Fi, 4 — ekran va qulf, 5 — ovoz */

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

static void open_app(void) { confirm = 0; page = 0; ninst = pkgdb_load(inst, PKGDB_MAX); }

#define INFO_ROWS 7
#define INFO_H DP(62)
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

typedef struct { rect_t wifi, toggles, dark, anim, group, apps, lock, sound, info, reboot, power; } layout_t;

static layout_t layout(rect_t c) {
    layout_t l;
    int x = c.x + DP(24), w = c.w - DP(48);
    l.wifi = rect_make(x, c.y + DP(104), w, DP(96));
    l.toggles = rect_make(x, l.wifi.y + l.wifi.h + DP(20), w, 2 * DP(96));
    l.dark = rect_make(x, l.toggles.y, w, DP(96));
    l.anim = rect_make(x, l.toggles.y + DP(96), w, DP(96));
    l.group = rect_make(x, l.toggles.y + l.toggles.h + DP(20), w, 3 * DP(96));
    l.apps = rect_make(x, l.group.y, w, DP(96));
    l.lock = rect_make(x, l.group.y + DP(96), w, DP(96));
    l.sound = rect_make(x, l.group.y + 2 * DP(96), w, DP(96));
    l.info = rect_make(x, l.group.y + l.group.h + DP(56), w, INFO_ROWS * INFO_H);
    int by = l.info.y + l.info.h + DP(28), bw = (w - DP(16)) / 2;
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
static scroll_t apps_scroll;
static char detail_id[64];      /* page 2: tanlangan ilova */
static int confirm_remove;
static int refresh_frames;      /* shell javobini kutish (ruxsat/o'chirish) */

typedef struct { const app_t *app; int uid; int installed; } entry_t;

static int entries(entry_t *e, int max) {
    int n = 0;
    for (int i = 0; i < nur_app_count && n < max; i++) e[n++] = (entry_t){ nur_apps[i], sandbox_uid(i), 0 };
    for (int i = 0; i < ninst && n < max; i++) e[n++] = (entry_t){ &inst[i].app, inst[i].app.uid, 1 };
    return n;
}

static int find_entry(entry_t *out) {
    entry_t e[64];
    int n = entries(e, 64);
    for (int i = 0; i < n; i++)
        if (!strcmp(e[i].app->id, detail_id)) { *out = e[i]; return 1; }
    return 0;
}

static rect_t back_button(rect_t c) { return rect_make(c.x + DP(12), c.y + DP(8), DP(300), DP(80)); }

static void perms_text(const app_t *a, char *buf, int len) {
    buf[0] = 0;
    if (a->perms & PERM_INTERNET) {
        int g = perm_get(a->id, PERM_INTERNET);
        snprintf(buf, (size_t)len, "Internet%s", g == 1 ? "" : (g == 0 ? " (rad etilgan)" : " (soʻralmagan)"));
    }
    if (a->perms & (PERM_SYSTEM | PERM_INSTALL))
        snprintf(buf + strlen(buf), (size_t)(len - (int)strlen(buf)), "%sTizim", buf[0] ? ", " : "");
    if (!buf[0]) snprintf(buf, (size_t)len, "Ruxsat soʻramaydi");
}

static void draw_back(surface_t *s, rect_t c, const char *label) {
    rect_t back = back_button(c);
    if (ui_pressed(back)) gfx_fill_rrect(s, back, DP(20), theme.surface2);
    text_draw_in(s, FONT_MEDIUM, DP(30), rect_inset(back, DP(16)), ALIGN_LEFT, theme.accent, label);
}

#define ROW_H DP(100)
static rect_t apps_area(rect_t c) { return rect_make(c.x, c.y + DP(410), c.w, c.h - DP(410)); }
static rect_t unknown_row(rect_t c) { return rect_make(c.x + DP(24), c.y + DP(180), c.w - DP(48), DP(104)); }
static rect_t auto_row(rect_t c) { return rect_make(c.x + DP(24), c.y + DP(284), c.w - DP(48), DP(104)); }

static void draw_apps(surface_t *s, rect_t c) {
    gfx_fill_rect(s, c, theme.bg);
    draw_back(s, c, "‹ Sozlamalar");
    text_draw(s, FONT_SEMIBOLD, DP(44), c.x + DP(32), c.y + DP(100), theme.text, "Ilovalar va ruxsatlar");

    rect_t u = unknown_row(c), au = auto_row(c);
    gfx_fill_rrect(s, rect_make(u.x, u.y, u.w, au.y + au.h - u.y), DP(28), theme.surface);
    gfx_fill_rect(s, rect_make(u.x + DP(28), au.y, u.w - DP(56), 1), theme.divider);
    int aon = prefs_get_int(PREF_AUTO_UPDATE, 1);
    text_draw(s, FONT_MEDIUM, DP(28), au.x + DP(28), au.y + DP(16), theme.text, "Avtomatik yangilash");
    text_draw(s, FONT_REGULAR, DP(22), au.x + DP(28), au.y + DP(58), theme.text2,
              aon ? "Yangi versiyalar fonda oʻrnatiladi" : "Faqat bildirishnoma chiqadi");
    ui_toggle(s, rect_make(au.x + au.w - DP(28) - DP(84), au.y + (au.h - DP(48)) / 2, DP(84), DP(48)), aon);
    int unk = prefs_get_int(PREF_UNKNOWN_SOURCES, 0);
    text_draw(s, FONT_MEDIUM, DP(28), u.x + DP(28), u.y + DP(16), theme.text, "Nomaʼlum mualliflar");
    text_draw(s, FONT_REGULAR, DP(22), u.x + DP(28), u.y + DP(58), unk ? theme.danger : theme.text2,
              unk ? "Har qanday imzolangan paket oʻrnatiladi" : "Faqat ishonchli mualliflar ilovalari");
    ui_toggle(s, rect_make(u.x + u.w - DP(28) - DP(84), u.y + (u.h - DP(48)) / 2, DP(84), DP(48)), unk);

    entry_t e[64];
    int n = entries(e, 64);
    rect_t area = apps_area(c);
    int x = c.x + DP(24), w = c.w - DP(48);
    gfx_set_clip(s, area);
    int y0 = area.y - (int)apps_scroll.offset;
    gfx_fill_rrect(s, rect_make(x, y0, w, n * ROW_H), DP(28), theme.surface);
    for (int i = 0; i < n; i++) {
        const app_t *a = e[i].app;
        rect_t r = rect_make(x, y0 + i * ROW_H, w, ROW_H);
        if (r.y + r.h < area.y || r.y > area.y + area.h) continue;
        if (ui_pressed(r) && !apps_scroll.moved) gfx_fill_rect(s, rect_inset(r, DP(2)), theme.surface2);
        ui_app_icon(s, a, rect_make(r.x + DP(24), r.y + DP(18), DP(64), DP(64)));
        text_draw(s, FONT_MEDIUM, DP(28), r.x + DP(112), r.y + DP(16), theme.text, a->title);
        char p[96], sub[160];
        perms_text(a, p, sizeof(p));
        snprintf(sub, sizeof(sub), "%s · %s", e[i].installed ? "Oʻrnatilgan" : "Tizim", p);
        text_draw(s, FONT_REGULAR, DP(23), r.x + DP(112), r.y + DP(56), theme.text2, sub);
        text_draw_in(s, FONT_REGULAR, DP(36), rect_make(r.x, r.y, r.w - DP(28), r.h), ALIGN_RIGHT, theme.text2, "›");
        if (i < n - 1) gfx_fill_rect(s, rect_make(r.x + DP(112), r.y + ROW_H - 1, r.w - DP(136), 1), theme.divider);
    }
    int note_y = y0 + n * ROW_H + DP(24);
    text_wrap(s, FONT_REGULAR, DP(23), rect_make(x + DP(8), note_y, w - DP(16), DP(140)), DP(34), theme.text2,
              "Har bir ilova alohida jarayonda, oʻz foydalanuvchisi (uid) bilan ishlaydi va faqat oʻz "
              "papkasiga yoza oladi. Internet ruxsati boʻlmagan ilova tarmoqqa chiqa olmaydi.",
              4, NULL, NULL);
    gfx_reset_clip(s);
}

typedef struct { rect_t inet, remove; } detail_layout_t;

static detail_layout_t detail_layout(rect_t c) {
    detail_layout_t l;
    int x = c.x + DP(24), w = c.w - DP(48);
    l.inet = rect_make(x, c.y + DP(470), w, DP(96));
    l.remove = rect_make(x, c.y + DP(720), w, DP(88));
    return l;
}

static void draw_detail(surface_t *s, rect_t c) {
    gfx_fill_rect(s, c, theme.bg);
    draw_back(s, c, "‹ Ilovalar");
    entry_t e;
    if (!find_entry(&e)) {
        text_draw_in(s, FONT_REGULAR, DP(28), c, ALIGN_CENTER, theme.text2, "Ilova oʻchirildi");
        return;
    }
    const app_t *a = e.app;
    ui_app_icon(s, a, rect_make((c.w - DP(140)) / 2, c.y + DP(110), DP(140), DP(140)));
    text_draw_in(s, FONT_SEMIBOLD, DP(40), rect_make(c.x, c.y + DP(270), c.w, DP(56)), ALIGN_CENTER, theme.text, a->title);
    char buf[160];
    if (e.installed) snprintf(buf, sizeof(buf), "%s · versiya %s · uid %d", a->id, a->version, e.uid);
    else snprintf(buf, sizeof(buf), "Tizim ilovasi · uid %d", e.uid);
    text_draw_in(s, FONT_REGULAR, DP(24), rect_make(c.x, c.y + DP(330), c.w, DP(40)), ALIGN_CENTER, theme.text2, buf);

    detail_layout_t l = detail_layout(c);
    text_draw(s, FONT_SEMIBOLD, DP(22), l.inet.x + DP(8), l.inet.y - DP(40), theme.text2, "RUXSATLAR");
    if (a->perms & PERM_INTERNET) {
        gfx_fill_rrect(s, l.inet, DP(28), theme.surface);
        int g = perm_get(a->id, PERM_INTERNET);
        text_draw(s, FONT_MEDIUM, DP(28), l.inet.x + DP(28), l.inet.y + DP(14), theme.text, "Internet");
        text_draw(s, FONT_REGULAR, DP(22), l.inet.x + DP(28), l.inet.y + DP(54), theme.text2,
                  g == 1 ? "Ruxsat berilgan" : (g == 0 ? "Rad etilgan" : "Hali soʻralmagan"));
        ui_toggle(s, rect_make(l.inet.x + l.inet.w - DP(28) - DP(84), l.inet.y + (l.inet.h - DP(48)) / 2, DP(84), DP(48)),
                  g == 1);
    } else {
        gfx_fill_rrect(s, l.inet, DP(28), theme.surface);
        text_draw_in(s, FONT_REGULAR, DP(25), rect_make(l.inet.x + DP(28), l.inet.y, l.inet.w, l.inet.h), ALIGN_LEFT,
                     theme.text2,
                     (a->perms & (PERM_SYSTEM | PERM_INSTALL)) ? "Tizim ruxsatlari (oʻzgartirib boʻlmaydi)"
                                                              : "Bu ilova hech qanday ruxsat soʻramaydi");
    }
    if (e.installed) {
        ui_button(s, l.remove, confirm_remove ? "Ha, oʻchirilsin" : "Ilovani oʻchirish",
                  confirm_remove ? theme.danger : theme.surface, confirm_remove ? RGB(255, 255, 255) : theme.danger, DP(27));
        text_wrap(s, FONT_REGULAR, DP(23), rect_make(l.remove.x + DP(8), l.remove.y + l.remove.h + DP(20), l.remove.w - DP(16), DP(100)),
                  DP(32), theme.text2, "Ilova va uning barcha maʼlumotlari qurilmadan oʻchiriladi.", 2, NULL, NULL);
    }
}

static void apps_event(const event_t *ev, rect_t c) {
    if (page == 2) {
        if (ui_tapped(ev, back_button(c)) || (ev->type == EV_KEY_PRESS && ev->key == KEY_BACKSPACE)) {
            page = 1;
            confirm_remove = 0;
            return;
        }
        entry_t e;
        if (!find_entry(&e)) return;
        detail_layout_t l = detail_layout(c);
        if ((e.app->perms & PERM_INTERNET) && ui_tapped(ev, l.inet)) {
            ui_request_perm(e.app->id, PERM_INTERNET, perm_get(e.app->id, PERM_INTERNET) != 1);
            refresh_frames = 20;
        }
        if (e.installed && ui_tapped(ev, l.remove)) {
            if (!confirm_remove) confirm_remove = 1;
            else {
                ui_request_uninstall(e.app->id);
                confirm_remove = 0;
                page = 1;
                refresh_frames = 60;
            }
        }
        return;
    }
    if (ui_tapped(ev, back_button(c)) || (ev->type == EV_KEY_PRESS && ev->key == KEY_BACKSPACE)) { page = 0; return; }
    if (ui_tapped(ev, unknown_row(c))) {
        ui_set_pref(PREF_UNKNOWN_SOURCES, !prefs_get_int(PREF_UNKNOWN_SOURCES, 0));
        return;
    }
    if (ui_tapped(ev, auto_row(c))) {
        ui_set_pref(PREF_AUTO_UPDATE, !prefs_get_int(PREF_AUTO_UPDATE, 1));
        return;
    }
    rect_t area = apps_area(c);
    scroll_event(&apps_scroll, ev, area);
    if (ev->type == EV_POINTER_UP && !apps_scroll.moved && rect_contains(area, ev->x, ev->y)) {
        entry_t e[64];
        int n = entries(e, 64);
        int i = (ev->y - area.y + (int)apps_scroll.offset) / ROW_H;
        if (i >= 0 && i < n && ev->x > c.x + DP(24) && ev->x < c.x + c.w - DP(24)) {
            snprintf(detail_id, sizeof(detail_id), "%s", e[i].app->id);
            confirm_remove = 0;
            page = 2;
        }
    }
}

/* ---------- Ekran va qulf ---------- */
static const int timeouts[] = { 30, 60, 120, 300, 600, 0 };
#define NTIMEOUTS ((int)(sizeof(timeouts) / sizeof(timeouts[0])))

static void timeout_text(int t, char *buf, int len) {
    if (t <= 0) snprintf(buf, (size_t)len, "Hech qachon");
    else if (t < 60) snprintf(buf, (size_t)len, "%d soniya", t);
    else snprintf(buf, (size_t)len, "%d daqiqa", t / 60);
}

typedef struct { rect_t pin, remove, timeout; } lock_layout_t;

static lock_layout_t lock_layout(rect_t c) {
    lock_layout_t l;
    int x = c.x + DP(24), w = c.w - DP(48);
    l.pin = rect_make(x, c.y + DP(220), w, DP(104));
    l.remove = rect_make(x, c.y + DP(324), w, DP(96));
    int has = prefs_get_int(PREF_LOCK_PIN, 0);
    l.timeout = rect_make(x, (has ? l.remove.y + l.remove.h : l.pin.y + l.pin.h) + DP(96), w, DP(104));
    return l;
}

static void draw_lock_page(surface_t *s, rect_t c) {
    gfx_fill_rect(s, c, theme.bg);
    draw_back(s, c, "‹ Sozlamalar");
    text_draw(s, FONT_SEMIBOLD, DP(44), c.x + DP(32), c.y + DP(100), theme.text, "Ekran va qulf");
    lock_layout_t l = lock_layout(c);
    int has = prefs_get_int(PREF_LOCK_PIN, 0);

    text_draw(s, FONT_SEMIBOLD, DP(22), l.pin.x + DP(8), l.pin.y - DP(40), theme.text2, "EKRAN QULFI");
    rect_t card = has ? rect_make(l.pin.x, l.pin.y, l.pin.w, l.remove.y + l.remove.h - l.pin.y) : l.pin;
    gfx_fill_rrect(s, card, DP(28), theme.surface);
    if (ui_pressed(l.pin)) gfx_fill_rrect(s, rect_inset(l.pin, DP(2)), DP(26), theme.surface2);
    text_draw(s, FONT_MEDIUM, DP(28), l.pin.x + DP(28), l.pin.y + DP(16), theme.text,
              has ? "PIN kodni oʻzgartirish" : "PIN kod oʻrnatish");
    text_draw(s, FONT_REGULAR, DP(22), l.pin.x + DP(28), l.pin.y + DP(58), has ? RGB(48, 170, 90) : theme.text2,
              has ? "Yoqilgan" : "Qulf faqat surish bilan ochiladi");
    text_draw_in(s, FONT_REGULAR, DP(36), rect_make(l.pin.x, l.pin.y, l.pin.w - DP(32), l.pin.h), ALIGN_RIGHT, theme.text2, "›");
    if (has) {
        gfx_fill_rect(s, rect_make(l.pin.x + DP(28), l.remove.y, l.pin.w - DP(56), 1), theme.divider);
        if (ui_pressed(l.remove)) gfx_fill_rrect(s, rect_inset(l.remove, DP(2)), DP(26), theme.surface2);
        text_draw_in(s, FONT_MEDIUM, DP(28), rect_make(l.remove.x + DP(28), l.remove.y, l.remove.w, l.remove.h), ALIGN_LEFT,
                     theme.danger, "PIN kodni oʻchirish");
    }

    text_draw(s, FONT_SEMIBOLD, DP(22), l.timeout.x + DP(8), l.timeout.y - DP(40), theme.text2, "EKRAN");
    gfx_fill_rrect(s, l.timeout, DP(28), ui_pressed(l.timeout) ? theme.surface2 : theme.surface);
    char tv[32];
    timeout_text(prefs_get_int(PREF_SCREEN_TIMEOUT, SCREEN_TIMEOUT_DEFAULT), tv, sizeof(tv));
    text_draw(s, FONT_MEDIUM, DP(28), l.timeout.x + DP(28), l.timeout.y + DP(16), theme.text, "Ekranni oʻchirish");
    text_draw(s, FONT_REGULAR, DP(22), l.timeout.x + DP(28), l.timeout.y + DP(58), theme.text2, "Harakatsizlikdan keyin");
    text_draw_in(s, FONT_REGULAR, DP(26), rect_make(l.timeout.x, l.timeout.y, l.timeout.w - DP(32), l.timeout.h), ALIGN_RIGHT,
                 theme.accent, tv);

    text_wrap(s, FONT_REGULAR, DP(23), rect_make(l.timeout.x + DP(8), l.timeout.y + l.timeout.h + DP(28), l.timeout.w - DP(16), DP(200)),
              DP(34), theme.text2,
              "PIN kod qurilma yonganda va ekran oʻchgandan keyin soʻraladi. Uni tizim qobigʻi tekshiradi — "
              "ilovalar PIN kodni koʻrmaydi. 5 marta notoʻgʻri kiritilsa, kutish vaqti har safar ikki baravar oshadi.",
              5, NULL, NULL);
}

static void lock_page_event(const event_t *ev, rect_t c) {
    if (ui_tapped(ev, back_button(c)) || (ev->type == EV_KEY_PRESS && ev->key == KEY_BACKSPACE)) { page = 0; return; }
    lock_layout_t l = lock_layout(c);
    int has = prefs_get_int(PREF_LOCK_PIN, 0);
    if (ui_tapped(ev, l.pin)) ui_request_lock(1);
    else if (has && ui_tapped(ev, l.remove)) ui_request_lock(2);
    else if (ui_tapped(ev, l.timeout)) {
        int cur = prefs_get_int(PREF_SCREEN_TIMEOUT, SCREEN_TIMEOUT_DEFAULT), k = 0;
        for (int i = 0; i < NTIMEOUTS; i++)
            if (timeouts[i] == cur) k = i + 1;
        ui_set_pref(PREF_SCREEN_TIMEOUT, timeouts[k % NTIMEOUTS]);
    }
}

/* ---------- Ovoz ---------- */
static int drag_vol = -1;
static char card_name[96];
static int test_pos = -1;           /* sinov ohangi: kadr (−1 — yo'q) */

static void sound_card(void) {
    card_name[0] = 0;
    FILE *f = fopen("/proc/asound/cards", "r");
    if (f) {
        char line[160];
        if (fgets(line, sizeof(line), f)) {
            char *p = strstr(line, " - ");
            if (p) {
                snprintf(card_name, sizeof(card_name), "%s", p + 3);
                card_name[strcspn(card_name, "\n")] = 0;
            }
        }
        fclose(f);
    }
    if (!card_name[0]) snprintf(card_name, sizeof(card_name), "Topilmadi");
}

typedef struct { rect_t vol, slider, notif, test; } sound_layout_t;
static sound_layout_t sound_layout(rect_t c) {
    sound_layout_t l;
    int x = c.x + DP(24), w = c.w - DP(48);
    l.vol = rect_make(x, c.y + DP(220), w, DP(150));
    l.slider = rect_make(x + DP(40), l.vol.y + DP(96), w - DP(80), DP(36));
    l.notif = rect_make(x, l.vol.y + l.vol.h + DP(24), w, DP(96));
    l.test = rect_make(x, l.notif.y + l.notif.h + DP(24), w, DP(88));
    return l;
}

static void draw_sound_page(surface_t *s, rect_t c) {
    gfx_fill_rect(s, c, theme.bg);
    draw_back(s, c, "‹ Sozlamalar");
    text_draw(s, FONT_SEMIBOLD, DP(44), c.x + DP(32), c.y + DP(100), theme.text, "Ovoz");
    sound_layout_t l = sound_layout(c);
    int v = drag_vol >= 0 ? drag_vol : prefs_get_int(PREF_VOLUME, VOLUME_DEFAULT);
    gfx_fill_rrect(s, l.vol, DP(28), theme.surface);
    text_draw(s, FONT_MEDIUM, DP(28), l.vol.x + DP(28), l.vol.y + DP(24), theme.text, "Ovoz balandligi");
    char b[16];
    snprintf(b, sizeof(b), "%d%%", v);
    text_draw_in(s, FONT_REGULAR, DP(26), rect_make(l.vol.x, l.vol.y + DP(20), l.vol.w - DP(28), DP(44)), ALIGN_RIGHT, theme.accent, b);
    int cy = l.slider.y + l.slider.h / 2;
    rect_t tr = rect_make(l.slider.x, cy - DP(4), l.slider.w, DP(8));
    gfx_fill_rrect(s, tr, DP(4), theme.surface2);
    rect_t fr = tr;
    fr.w = tr.w * v / 100;
    gfx_fill_rrect(s, fr, DP(4), theme.accent);
    gfx_shadow(s, rect_make(tr.x + fr.w - DP(16), cy - DP(16), DP(32), DP(32)), DP(16), DP(6), WITH_ALPHA(RGB(0, 0, 0), 60));
    gfx_fill_circle(s, tr.x + fr.w, cy, DP(16), RGB(255, 255, 255));

    gfx_fill_rrect(s, l.notif, DP(28), theme.surface);
    toggle_row(s, l.notif, "Bildirishnoma ovozi", prefs_get_int(PREF_SOUNDS, 1), 0);
    ui_button(s, l.test, test_pos >= 0 ? "Yangramoqda…" : "Ovozni sinash", theme.surface, theme.accent, DP(27));

    text_draw(s, FONT_SEMIBOLD, DP(22), l.test.x + DP(8), l.test.y + l.test.h + DP(40), theme.text2, "QURILMA");
    rect_t info = rect_make(l.test.x, l.test.y + l.test.h + DP(80), l.test.w, DP(72));
    gfx_fill_rrect(s, info, DP(28), theme.surface);
    text_draw_in(s, FONT_REGULAR, DP(26), rect_make(info.x + DP(28), info.y, info.w - DP(56), info.h), ALIGN_LEFT, theme.text, "Ovoz kartasi");
    text_draw_in(s, FONT_REGULAR, DP(24), rect_make(info.x + DP(28), info.y, info.w - DP(56), info.h), ALIGN_RIGHT, theme.text2, card_name);
    text_wrap(s, FONT_REGULAR, DP(23), rect_make(info.x + DP(8), info.y + info.h + DP(28), info.w - DP(16), DP(200)), DP(34), theme.text2,
              "Ilovalar ovozni tizim qobigʻiga beradi, u barchasini aralashtirib qurilmaga chiqaradi. "
              "Balandlik hamma ilovalar uchun bitta.",
              4, NULL, NULL);
}

static int slider_val(rect_t sl, int x) {
    int v = (int)((x - sl.x) * 100.0 / sl.w + 0.5);
    return v < 0 ? 0 : v > 100 ? 100 : v;
}

static void sound_page_event(const event_t *ev, rect_t c) {
    sound_layout_t l = sound_layout(c);
    rect_t hit = rect_inset(l.slider, -DP(24));
    if (ev->type == EV_POINTER_DOWN && rect_contains(hit, ev->x, ev->y)) { drag_vol = slider_val(l.slider, ev->x); return; }
    if (ev->type == EV_POINTER_MOVE && drag_vol >= 0) { drag_vol = slider_val(l.slider, ev->x); return; }
    if (ev->type == EV_POINTER_UP && drag_vol >= 0) {
        if (ev->key != PTR_CANCEL) ui_set_pref(PREF_VOLUME, drag_vol);
        drag_vol = -1;
        return;
    }
    if (ui_tapped(ev, back_button(c)) || (ev->type == EV_KEY_PRESS && ev->key == KEY_BACKSPACE)) { page = 0; return; }
    if (ui_tapped(ev, l.notif)) ui_set_pref(PREF_SOUNDS, !prefs_get_int(PREF_SOUNDS, 1));
    else if (ui_tapped(ev, l.test)) {
        audio_flush();
        audio_set_rate(48000);
        test_pos = 0;
    }
}

/* Sinov ohangi: uch notali arpedjio (C5–E5–G5), 1.2 s */
static int sound_audio(int16_t *lr, int frames) {
    if (test_pos < 0) return 0;
    static const float f[3] = { 523.25f, 659.25f, 783.99f };
    int total = 48000 * 12 / 10, n = 0;
    for (; n < frames && test_pos < total; n++, test_pos++) {
        float t = test_pos / 48000.0f, v = 0;
        for (int k = 0; k < 3; k++) {
            float tk = t - k * 0.18f;
            if (tk < 0) continue;
            v += (sinf(2 * (float)M_PI * f[k] * tk) + 0.3f * sinf(4 * (float)M_PI * f[k] * tk)) * (1 - expf(-tk * 300)) * expf(-tk * 4.0f) * 0.22f;
        }
        int16_t sm = (int16_t)(v * 32767);
        lr[2 * n] = sm;
        lr[2 * n + 1] = sm;
    }
    if (test_pos >= total) test_pos = -1;
    return n;
}

static int wants_keyboard(void) { return page == 3 && wifi_page_keyboard(); }

static int tick(void) {
    if (page == 3) return wifi_page_tick();
    static int last_test = -1;
    if (page == 5 && (test_pos >= 0) != last_test) { last_test = test_pos >= 0; return 1; }
    static time_t last;
    time_t t = time(NULL);
    int r = 0;
    if (page && t != last) { ninst = pkgdb_load(inst, PKGDB_MAX); last = t; r = 1; }
    if (refresh_frames > 0) { refresh_frames--; if (refresh_frames % 5 == 0) ninst = pkgdb_load(inst, PKGDB_MAX); r = 1; }
    if (page == 1) {
        entry_t e[64];
        int n = entries(e, 64);
        r |= scroll_tick(&apps_scroll, n * ROW_H + DP(200));
    }
    static time_t last_sec;
    if (page == 0 && t != last_sec) { last_sec = t; r = 1; } /* "Ish vaqti" har soniya */
    return r;
}

static void nav_row(surface_t *s, rect_t r, const char *label, const char *value) {
    gfx_fill_rrect(s, r, DP(28), ui_pressed(r) ? theme.surface2 : theme.surface);
    text_draw_in(s, FONT_MEDIUM, DP(28), rect_make(r.x + DP(28), r.y, r.w, r.h), ALIGN_LEFT, theme.text, label);
    if (value) text_draw_in(s, FONT_REGULAR, DP(25), rect_make(r.x, r.y, r.w - DP(72), r.h), ALIGN_RIGHT, theme.text2, value);
    text_draw_in(s, FONT_REGULAR, DP(36), rect_make(r.x, r.y, r.w - DP(32), r.h), ALIGN_RIGHT, theme.text2, "›");
}

static void draw(surface_t *s, rect_t c) {
    if (page == 3) { wifi_page_draw(s, c); return; }
    if (page == 1) { draw_apps(s, c); return; }
    if (page == 2) { draw_detail(s, c); return; }
    if (page == 4) { draw_lock_page(s, c); return; }
    if (page == 5) { draw_sound_page(s, c); return; }
    gfx_fill_rect(s, c, theme.bg);
    ui_header(s, c, "Sozlamalar");
    layout_t l = layout(c);

    char wsum[64];
    wifi_summary(wsum, sizeof(wsum));
    nav_row(s, l.wifi, "Wi-Fi", wsum);

    gfx_fill_rrect(s, l.toggles, DP(28), theme.surface);
    toggle_row(s, l.dark, "Tungi rejim", theme.dark, 1);
    toggle_row(s, l.anim, "Animatsiyalar", ui_animations(), 0);

    gfx_fill_rrect(s, l.group, DP(28), theme.surface);
    nav_row(s, l.apps, "Ilovalar va ruxsatlar", NULL);
    nav_row(s, l.lock, "Ekran va qulf", prefs_get_int(PREF_LOCK_PIN, 0) ? "PIN" : "Yoʻq");
    gfx_fill_rect(s, rect_make(l.lock.x + DP(28), l.lock.y, l.lock.w - DP(56), 1), theme.divider);
    char vbuf[16];
    snprintf(vbuf, sizeof(vbuf), "%d%%", prefs_get_int(PREF_VOLUME, VOLUME_DEFAULT));
    nav_row(s, l.sound, "Ovoz", vbuf);
    gfx_fill_rect(s, rect_make(l.sound.x + DP(28), l.sound.y, l.sound.w - DP(56), 1), theme.divider);

    text_draw(s, FONT_SEMIBOLD, DP(22), l.info.x + DP(8), l.info.y - DP(40), theme.text2, "QURILMA");
    gfx_fill_rrect(s, l.info, DP(28), theme.surface);
    row_t rows[INFO_ROWS];
    int n = collect(rows);
    for (int i = 0; i < n; i++) {
        rect_t r = rect_make(l.info.x + DP(28), l.info.y + i * INFO_H, l.info.w - DP(56), INFO_H);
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
    if (page == 3) { if (wifi_page_event(ev, c)) page = 0; return; }
    if (page == 4) { lock_page_event(ev, c); return; }
    if (page == 5) { sound_page_event(ev, c); return; }
    if (page) { apps_event(ev, c); return; }
    layout_t l = layout(c);
    if (ui_tapped(ev, l.sound)) { page = 5; sound_card(); return; }
    if (ui_tapped(ev, l.lock)) { page = 4; return; }
    if (ui_tapped(ev, l.wifi)) { page = 3; wifi_page_open(); return; }
    if (ui_tapped(ev, l.apps)) {
        page = 1;
        ninst = pkgdb_load(inst, PKGDB_MAX);
        memset(&apps_scroll, 0, sizeof(apps_scroll));
        return;
    }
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
    .icon = icon, .open = open_app, .draw = draw, .event = event, .tick = tick,
    .wants_keyboard = wants_keyboard,
    .perms = PERM_SYSTEM,
    .audio = sound_audio,
};
