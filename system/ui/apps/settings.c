/* Nur OS — Sozlamalar ilovasi. */
#include <math.h>
#include <stdio.h>

#include "../sysinfo.h"
#include "../ui.h"

static int confirm; /* 0 — yo'q, 1 — qayta yuklash, 2 — o'chirish */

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

static void open_app(void) { confirm = 0; }

typedef struct { const char *label; char value[128]; } row_t;

static int collect(row_t *rows) {
    int n = 0;
    char rel[96], mach[32], cpu[96];
    sys_kernel(rel, sizeof(rel), mach, sizeof(mach));
    sys_cpu_model(cpu, sizeof(cpu));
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
    rows[n].label = "Xotira";
    snprintf(rows[n++].value, sizeof(rows[0].value), "%ld MB", m.total_kb / 1024);
    rows[n].label = "Ish vaqti";
    format_duration(sys_uptime(), rows[n++].value, sizeof(rows[0].value));
    return n;
}

static rect_t dark_row(rect_t c) { return rect_make(c.x + DP(24), c.y, c.w - DP(48), DP(96)); }

static void layout(rect_t c, rect_t *toggle_row, rect_t *info, rect_t *reboot, rect_t *power) {
    rect_t body = rect_make(c.x, c.y + DP(112), c.w, c.h - DP(112));
    *toggle_row = dark_row(body);
    *info = rect_make(body.x + DP(24), toggle_row->y + toggle_row->h + DP(56), body.w - DP(48), 6 * DP(76));
    int by = info->y + info->h + DP(40), bw = (body.w - DP(48) - DP(16)) / 2;
    *reboot = rect_make(body.x + DP(24), by, bw, DP(88));
    *power = rect_make(reboot->x + bw + DP(16), by, bw, DP(88));
}

static void draw(surface_t *s, rect_t c) {
    gfx_fill_rect(s, c, theme.bg);
    ui_header(s, c, "Sozlamalar");
    rect_t tr, info, rb, pw;
    layout(c, &tr, &info, &rb, &pw);

    /* Mavzu */
    gfx_fill_rrect(s, tr, DP(28), theme.surface);
    text_draw_in(s, FONT_MEDIUM, DP(28), rect_make(tr.x + DP(28), tr.y, tr.w, tr.h), ALIGN_LEFT, theme.text, "Tungi rejim");
    ui_toggle(s, rect_make(tr.x + tr.w - DP(28) - DP(84), tr.y + (tr.h - DP(48)) / 2, DP(84), DP(48)), theme.dark);

    /* Qurilma haqida */
    text_draw(s, FONT_SEMIBOLD, DP(22), info.x + DP(8), info.y - DP(40), theme.text2, "QURILMA");
    gfx_fill_rrect(s, info, DP(28), theme.surface);
    row_t rows[8];
    int n = collect(rows);
    for (int i = 0; i < n; i++) {
        rect_t r = rect_make(info.x + DP(28), info.y + i * DP(76), info.w - DP(56), DP(76));
        text_draw_in(s, FONT_REGULAR, DP(26), r, ALIGN_LEFT, theme.text, rows[i].label);
        text_draw_in(s, FONT_REGULAR, DP(24), r, ALIGN_RIGHT, theme.text2, rows[i].value);
        if (i < n - 1) gfx_fill_rect(s, rect_make(r.x, r.y + r.h - 1, r.w, 1), theme.divider);
    }

    /* Quvvat */
    if (confirm) {
        ui_button(s, rb, "Bekor qilish", theme.surface2, theme.text, DP(26));
        ui_button(s, pw, confirm == 1 ? "Ha, qayta yuklash" : "Ha, o'chirish", theme.danger, RGB(255, 255, 255), DP(24));
    } else {
        ui_button(s, rb, "Qayta yuklash", theme.surface, theme.text, DP(26));
        ui_button(s, pw, "O'chirish", theme.surface, theme.danger, DP(26));
    }
}

static void event(const event_t *ev, rect_t c) {
    rect_t tr, info, rb, pw;
    layout(c, &tr, &info, &rb, &pw);
    if (ui_tapped(ev, tr)) theme_set(!theme.dark);
    if (confirm) {
        if (ui_tapped(ev, rb)) confirm = 0;
        if (ui_tapped(ev, pw)) {
            if (confirm == 1) ui_request_reboot();
            else ui_request_poweroff();
        }
    } else {
        if (ui_tapped(ev, rb)) confirm = 1;
        if (ui_tapped(ev, pw)) confirm = 2;
    }
}

const app_t app_settings = {
    .id = "settings", .title = "Sozlamalar",
    .c1 = RGB(140, 148, 168), .c2 = RGB(84, 92, 112),
    .icon = icon, .open = open_app, .draw = draw, .event = event,
};
