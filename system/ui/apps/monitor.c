/* Nur OS — Tizim monitori: CPU, xotira, jarayonlar. */
#include <stdio.h>
#include <time.h>

#include "../sysinfo.h"
#include "../ui.h"

#define HISTORY 60

static float cpu_hist[HISTORY];
static int hist_len;
static time_t last_sample;

static void sample(void) {
    time_t now = time(NULL);
    if (now == last_sample) return;
    last_sample = now;
    float u = sys_cpu_usage();
    if (hist_len < HISTORY) cpu_hist[hist_len++] = u;
    else {
        for (int i = 1; i < HISTORY; i++) cpu_hist[i - 1] = cpu_hist[i];
        cpu_hist[HISTORY - 1] = u;
    }
}

static void icon(surface_t *s, rect_t r) {
    int bw = r.w * 13 / 100, g = r.w * 8 / 100;
    int x = r.x + (r.w - 3 * bw - 2 * g) / 2, base = r.y + r.h * 74 / 100;
    int hs[3] = { r.h * 26 / 100, r.h * 46 / 100, r.h * 34 / 100 };
    for (int i = 0; i < 3; i++)
        gfx_fill_rrect(s, rect_make(x + i * (bw + g), base - hs[i], bw, hs[i]), bw / 2, RGB(255, 255, 255));
}

static void open_app(void) { sample(); }

static void card(surface_t *s, rect_t r, const char *title) {
    gfx_fill_rrect(s, r, DP(32), theme.surface);
    text_draw(s, FONT_SEMIBOLD, DP(22), r.x + DP(28), r.y + DP(24), theme.text2, title);
}

static void draw(surface_t *s, rect_t c) {
    sample();
    gfx_fill_rect(s, c, theme.bg);
    rect_t body = ui_header(s, c, "Monitor");
    char buf[96];
    int x = body.x + DP(24), w = body.w - DP(48);

    /* CPU kartasi va grafik */
    rect_t cpu = rect_make(x, body.y, w, DP(380));
    card(s, cpu, "PROTSESSOR");
    float cur = hist_len ? cpu_hist[hist_len - 1] : 0;
    snprintf(buf, sizeof(buf), "%d%%", (int)(cur * 100 + 0.5f));
    text_draw(s, FONT_LIGHT, DP(72), cpu.x + DP(28), cpu.y + DP(56), theme.text, buf);
    snprintf(buf, sizeof(buf), "%d yadro", sys_cpu_count());
    text_draw_in(s, FONT_REGULAR, DP(24), rect_make(cpu.x, cpu.y + DP(80), cpu.w - DP(28), DP(40)), ALIGN_RIGHT, theme.text2, buf);
    rect_t graph = rect_make(cpu.x + DP(28), cpu.y + DP(170), cpu.w - DP(56), DP(180));
    gfx_fill_rrect(s, graph, DP(16), theme.surface2);
    float bw = (float)graph.w / HISTORY;
    for (int i = 0; i < hist_len; i++) {
        int h = (int)(cpu_hist[i] * (graph.h - DP(12)));
        if (h < DP(3)) h = DP(3);
        int bx = graph.x + (int)((HISTORY - hist_len + i) * bw);
        gfx_fill_rrect(s, rect_make(bx + 1, graph.y + graph.h - DP(6) - h, (int)bw - 2, h), DP(2), theme.accent);
    }

    /* Xotira */
    meminfo_t m = { 0 };
    sys_meminfo(&m);
    rect_t mem = rect_make(x, cpu.y + cpu.h + DP(24), w, DP(220));
    card(s, mem, "XOTIRA");
    long used = m.total_kb - m.available_kb;
    snprintf(buf, sizeof(buf), "%ld / %ld MB", used / 1024, m.total_kb / 1024);
    text_draw(s, FONT_LIGHT, DP(56), mem.x + DP(28), mem.y + DP(60), theme.text, buf);
    ui_progress(s, rect_make(mem.x + DP(28), mem.y + DP(160), mem.w - DP(56), DP(20)),
                m.total_kb ? (float)used / m.total_kb : 0, RGB(130, 90, 255), theme.surface2);

    /* Kichik kartalar */
    int half = (w - DP(24)) / 2;
    rect_t pr = rect_make(x, mem.y + mem.h + DP(24), half, DP(180));
    rect_t up = rect_make(x + half + DP(24), pr.y, half, DP(180));
    card(s, pr, "JARAYONLAR");
    snprintf(buf, sizeof(buf), "%d", sys_process_count());
    text_draw(s, FONT_LIGHT, DP(64), pr.x + DP(28), pr.y + DP(70), theme.text, buf);
    card(s, up, "ISH VAQTI");
    format_duration(sys_uptime(), buf, sizeof(buf));
    text_draw(s, FONT_REGULAR, DP(30), up.x + DP(28), up.y + DP(90), theme.text, buf);
}

static void event(const event_t *ev, rect_t c) { (void)ev; (void)c; }

static int tick(void) {
    time_t now = time(NULL);
    return now != last_sample;
}

const app_t app_monitor = {
    .id = "monitor", .title = "Monitor",
    .c1 = RGB(150, 110, 255), .c2 = RGB(90, 60, 220),
    .icon = icon, .open = open_app, .draw = draw, .event = event, .tick = tick,
};
