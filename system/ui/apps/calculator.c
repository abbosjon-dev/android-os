/* Nur OS — Kalkulyator. */
#include <ctype.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../ui.h"

static char display[32] = "0";
static char history[96];
static double acc;
static char op;         /* '+', '-', '*', '/' yoki 0 */
static int fresh = 1;   /* keyingi raqam yangi son boshlaydi */

static const char *keys[5][4] = {
    { "C", "±", "%", "÷" },
    { "7", "8", "9", "×" },
    { "4", "5", "6", "−" },
    { "1", "2", "3", "+" },
    { "0", "", ",", "=" },
};

static void icon(surface_t *s, rect_t r) {
    int g = r.w * 14 / 100, sz = r.w * 22 / 100;
    int x0 = r.x + (r.w - 2 * sz - g) / 2, y0 = r.y + (r.h - 2 * sz - g) / 2;
    const char *sym[4] = { "+", "−", "×", "=" };
    for (int i = 0; i < 4; i++) {
        rect_t k = rect_make(x0 + (i % 2) * (sz + g), y0 + (i / 2) * (sz + g), sz, sz);
        gfx_fill_rrect(s, k, sz / 3, RGBA(255, 255, 255, i == 3 ? 255 : 210));
        text_draw_in(s, FONT_SEMIBOLD, sz, k, ALIGN_CENTER, RGB(40, 150, 110), sym[i]);
    }
}

static void open_app(void) {}

static double value(void) {
    char tmp[32];
    snprintf(tmp, sizeof(tmp), "%s", display);
    for (char *p = tmp; *p; p++)
        if (*p == ',') *p = '.';
    return strtod(tmp, NULL);
}

static void show(double v) {
    if (isnan(v) || isinf(v)) { snprintf(display, sizeof(display), "Xato"); return; }
    snprintf(display, sizeof(display), "%.10g", v);
    for (char *p = display; *p; p++)
        if (*p == '.') *p = ',';
}

static double apply(double a, char o, double b) {
    switch (o) {
    case '+': return a + b;
    case '-': return a - b;
    case '*': return a * b;
    case '/': return b == 0 ? NAN : a / b;
    }
    return b;
}

static const char *op_sym(char o) {
    return o == '+' ? "+" : o == '-' ? "−" : o == '*' ? "×" : o == '/' ? "÷" : "";
}

static void press(const char *k) {
    if (!k[0]) return;
    if (isdigit((unsigned char)k[0])) {
        if (fresh || strcmp(display, "0") == 0) display[0] = 0;
        if (strlen(display) < 15) strncat(display, k, sizeof(display) - strlen(display) - 1);
        fresh = 0;
    } else if (!strcmp(k, ",")) {
        if (fresh) { strcpy(display, "0"); fresh = 0; }
        if (!strchr(display, ',')) strncat(display, ",", sizeof(display) - strlen(display) - 1);
    } else if (!strcmp(k, "C")) {
        strcpy(display, "0");
        history[0] = 0;
        acc = 0; op = 0; fresh = 1;
    } else if (!strcmp(k, "±")) {
        show(-value());
    } else if (!strcmp(k, "%")) {
        show(value() / 100.0);
    } else if (!strcmp(k, "=")) {
        if (op) {
            double b = value();
            char a_s[32];
            snprintf(a_s, sizeof(a_s), "%.10g", acc);
            snprintf(history, sizeof(history), "%s %s %s =", a_s, op_sym(op), display);
            show(apply(acc, op, b));
            op = 0;
        }
        fresh = 1;
    } else {
        char o = !strcmp(k, "+") ? '+' : !strcmp(k, "−") ? '-' : !strcmp(k, "×") ? '*' : '/';
        if (op && !fresh) show(apply(acc, op, value()));
        acc = value();
        op = o;
        fresh = 1;
        snprintf(history, sizeof(history), "%s %s", display, op_sym(op));
    }
}

static void layout(rect_t c, rect_t *disp, int *kx, int *ky, int *ks, int *gap) {
    *gap = DP(18);
    *ks = (c.w - DP(48) - 3 * *gap) / 4;
    int grid_h = 5 * *ks + 4 * *gap;
    *kx = c.x + DP(24);
    *ky = c.y + c.h - grid_h - DP(48);
    *disp = rect_make(c.x + DP(24), c.y + DP(40), c.w - DP(48), *ky - c.y - DP(64));
}

static rect_t key_rect(int kx, int ky, int ks, int gap, int row, int col) {
    rect_t r = rect_make(kx + col * (ks + gap), ky + row * (ks + gap), ks, ks);
    if (row == 4 && col == 0) r.w = 2 * ks + gap;
    return r;
}

static void draw(surface_t *s, rect_t c) {
    gfx_fill_rect(s, c, theme.bg);
    rect_t disp;
    int kx, ky, ks, gap;
    layout(c, &disp, &kx, &ky, &ks, &gap);

    text_draw_in(s, FONT_REGULAR, DP(34), rect_make(disp.x, disp.y + disp.h - DP(220), disp.w - DP(8), DP(60)),
                 ALIGN_RIGHT, theme.text2, history);
    int size = DP(120);
    while (size > DP(40) && text_width(FONT_LIGHT, size, display) > disp.w - DP(16)) size -= DP(8);
    text_draw_in(s, FONT_LIGHT, size, rect_make(disp.x, disp.y + disp.h - DP(160), disp.w - DP(8), DP(150)),
                 ALIGN_RIGHT, theme.text, display);

    for (int row = 0; row < 5; row++)
        for (int col = 0; col < 4; col++) {
            const char *k = keys[row][col];
            if (!k[0]) continue;
            rect_t r = key_rect(kx, ky, ks, gap, row, col);
            uint32_t bg = theme.surface, fg = theme.text;
            if (col == 3) { bg = theme.accent; fg = RGB(255, 255, 255); }
            else if (row == 0) { bg = theme.surface2; }
            if (col == 3 && op && !strcmp(k, op_sym(op)) && fresh) { bg = RGB(255, 255, 255); fg = theme.accent; }
            ui_button(s, r, k, bg, fg, DP(44));
        }
}

static void event(const event_t *ev, rect_t c) {
    if (ev->type == EV_KEY_PRESS) {
        static const struct { int code; const char *k; } km[] = {
            { KEY_0, "0" }, { KEY_1, "1" }, { KEY_2, "2" }, { KEY_3, "3" }, { KEY_4, "4" },
            { KEY_5, "5" }, { KEY_6, "6" }, { KEY_7, "7" }, { KEY_8, "8" }, { KEY_9, "9" },
            { KEY_KP0, "0" }, { KEY_KP1, "1" }, { KEY_KP2, "2" }, { KEY_KP3, "3" }, { KEY_KP4, "4" },
            { KEY_KP5, "5" }, { KEY_KP6, "6" }, { KEY_KP7, "7" }, { KEY_KP8, "8" }, { KEY_KP9, "9" },
            { KEY_KPPLUS, "+" }, { KEY_KPMINUS, "−" }, { KEY_MINUS, "−" }, { KEY_KPASTERISK, "×" },
            { KEY_KPSLASH, "÷" }, { KEY_SLASH, "÷" }, { KEY_ENTER, "=" }, { KEY_KPENTER, "=" },
            { KEY_EQUAL, "=" }, { KEY_DOT, "," }, { KEY_COMMA, "," }, { KEY_KPDOT, "," },
            { KEY_BACKSPACE, "C" }, { KEY_DELETE, "C" },
        };
        for (size_t i = 0; i < sizeof(km) / sizeof(km[0]); i++)
            if (km[i].code == ev->key) press(km[i].k);
        return;
    }
    rect_t disp;
    int kx, ky, ks, gap;
    layout(c, &disp, &kx, &ky, &ks, &gap);
    for (int row = 0; row < 5; row++)
        for (int col = 0; col < 4; col++)
            if (keys[row][col][0] && ui_tapped(ev, key_rect(kx, ky, ks, gap, row, col))) press(keys[row][col]);
}

const app_t app_calculator = {
    .id = "calculator", .title = "Kalkulyator",
    .c1 = RGB(70, 210, 150), .c2 = RGB(30, 150, 110),
    .icon = icon, .open = open_app, .draw = draw, .event = event,
};
