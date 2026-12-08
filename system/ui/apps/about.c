/* Nur OS — Tizim haqida. */
#include <stdio.h>

#include "../sysinfo.h"
#include "../ui.h"

static void icon(surface_t *s, rect_t r) {
    float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f;
    gfx_fill_circle(s, cx, cy - r.h * 0.17f, r.w * 0.065f, RGB(255, 255, 255));
    gfx_line(s, cx, cy - r.h * 0.02f, cx, cy + r.h * 0.2f, r.w * 0.11f, RGB(255, 255, 255));
}

static void open_app(void) {}

void draw_logo(surface_t *s, float cx, float cy, float size);

static void draw(surface_t *s, rect_t c) {
    gfx_fill_rect(s, c, theme.bg);
    float cy = c.y + c.h * 0.28f;
    draw_logo(s, c.x + c.w * 0.5f, cy, DP(220));
    text_draw_in(s, FONT_SEMIBOLD, DP(64), rect_make(c.x, (int)cy + DP(150), c.w, DP(80)), ALIGN_CENTER, theme.text, OS_NAME);
    text_draw_in(s, FONT_REGULAR, DP(28), rect_make(c.x, (int)cy + DP(230), c.w, DP(40)), ALIGN_CENTER, theme.text2,
                 "Versiya " OS_VERSION);

    rect_t card = rect_make(c.x + DP(24), (int)cy + DP(320), c.w - DP(48), DP(330));
    gfx_fill_rrect(s, card, DP(32), theme.surface);
    static const char *lines[] = {
        "Android Common Kernel ustida qurilgan",
        "mustaqil operatsion tizim.",
        "",
        "UI, init va barcha tizim xizmatlari",
        "noldan yozilgan — Google xizmatlarisiz.",
    };
    for (int i = 0; i < 5; i++)
        text_draw_in(s, FONT_REGULAR, DP(26), rect_make(card.x, card.y + DP(36) + i * DP(52), card.w, DP(44)),
                     ALIGN_CENTER, i < 2 ? theme.text : theme.text2, lines[i]);
}

static void event(const event_t *ev, rect_t c) { (void)ev; (void)c; }

const app_t app_about = {
    .id = "about", .title = "Haqida",
    .c1 = RGB(80, 170, 255), .c2 = RGB(50, 110, 240),
    .icon = icon, .open = open_app, .draw = draw, .event = event,
};
