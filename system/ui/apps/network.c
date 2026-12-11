/* Nur OS — Tarmoq: ulanish holati va internetni tekshirish. */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "../net.h"
#include "../ui.h"

#define CHECK_URL "https://wttr.in/?format=%l"

static fetch_t check;
static char result[192];
static int result_ok = -1;  /* -1 — tekshirilmagan */
static time_t last_state;
static net_state_t st;
static wifi_status_t ws;

static void icon(surface_t *s, rect_t r) {
    float cx = r.x + r.w * 0.5f, by = r.y + r.h * 0.70f;
    uint32_t w = RGB(255, 255, 255);
    for (int k = 1; k <= 3; k++) {
        float R = r.w * 0.13f * k;
        for (int i = 0; i < 8; i++) {
            float a0 = (float)M_PI * (1.25f + 0.5f * i / 8), a1 = (float)M_PI * (1.25f + 0.5f * (i + 1) / 8);
            gfx_line(s, cx + cosf(a0) * R, by + sinf(a0) * R, cx + cosf(a1) * R, by + sinf(a1) * R, r.w * 0.07f, w);
        }
    }
    gfx_fill_circle(s, cx, by, r.w * 0.06f, w);
}

static void refresh_state(void) {
    time_t t = time(NULL);
    if (t != last_state) { net_get_state(&st); wifi_get_status(&ws); last_state = t; }
}

static void open_app(void) { last_state = 0; refresh_state(); }

typedef struct { rect_t status, info, btn, res; } layout_t;

static layout_t layout(rect_t c) {
    layout_t l;
    int x = c.x + DP(24), w = c.w - DP(48);
    l.status = rect_make(x, c.y + DP(112), w, DP(150));
    l.info = rect_make(x, l.status.y + l.status.h + DP(56), w, 6 * DP(76));
    l.btn = rect_make(x, l.info.y + l.info.h + DP(32), w, DP(92));
    l.res = rect_make(x, l.btn.y + l.btn.h + DP(20), w, DP(146));
    return l;
}

static void draw(surface_t *s, rect_t c) {
    refresh_state();
    gfx_fill_rect(s, c, theme.bg);
    ui_header(s, c, "Tarmoq");
    layout_t l = layout(c);

    gfx_fill_rrect(s, l.status, DP(28), theme.surface);
    int wifi = !st.up && !strcmp(ws.state, "connected");
    uint32_t dot = st.up || wifi ? RGB(52, 199, 89) : theme.danger;
    gfx_fill_circle(s, l.status.x + DP(56), l.status.y + l.status.h / 2.0f, DP(18), dot);
    text_draw(s, FONT_SEMIBOLD, DP(34), l.status.x + DP(100), l.status.y + DP(30), theme.text,
              st.up || wifi ? "Ulangan" : "Ulanmagan");
    char buf[128];
    if (st.up) snprintf(buf, sizeof(buf), "%s · simli tarmoq (DHCP)", st.iface);
    else if (wifi) snprintf(buf, sizeof(buf), "Wi-Fi “%s” · %d dBm", ws.ssid, ws.signal);
    else if (ws.present && ws.enabled) snprintf(buf, sizeof(buf), "Wi-Fi tarmogʻini Sozlamalarda tanlang");
    else snprintf(buf, sizeof(buf), "Tarmoq kabeli yoki DHCP javobi yo'q");
    text_draw(s, FONT_REGULAR, DP(24), l.status.x + DP(100), l.status.y + DP(84), theme.text2, buf);

    text_draw(s, FONT_SEMIBOLD, DP(22), l.info.x + DP(8), l.info.y - DP(40), theme.text2, "MA'LUMOTLAR");
    gfx_fill_rrect(s, l.info, DP(28), theme.surface);
    char lease[32];
    if (st.lease > 0) snprintf(lease, sizeof(lease), "%ld daqiqa", st.lease / 60);
    else snprintf(lease, sizeof(lease), "—");
    const char *labels[6] = { "IP manzil", "Niqob", "Shlyuz", "DNS server", "MAC manzil", "Ijara muddati" };
    const char *vals[6] = { wifi ? ws.ip : st.ip, wifi ? "" : st.mask, wifi ? "" : st.gw, wifi ? "" : st.dns,
                            wifi ? "" : st.mac, wifi ? "" : lease };
    for (int i = 0; i < 6; i++) {
        rect_t r = rect_make(l.info.x + DP(28), l.info.y + i * DP(76), l.info.w - DP(56), DP(76));
        text_draw_in(s, FONT_REGULAR, DP(26), r, ALIGN_LEFT, theme.text, labels[i]);
        text_draw_in(s, FONT_REGULAR, DP(25), r, ALIGN_RIGHT, theme.text2, vals[i][0] ? vals[i] : "—");
        if (i < 5) gfx_fill_rect(s, rect_make(r.x, r.y + r.h - 1, r.w, 1), theme.divider);
    }

    ui_button(s, l.btn, check.busy ? "Tekshirilmoqda..." : "Internetni tekshirish", theme.accent, RGB(255, 255, 255), DP(28));
    if (result_ok >= 0) {
        gfx_fill_rrect(s, l.res, DP(24), theme.surface);
        gfx_fill_circle(s, l.res.x + DP(44), l.res.y + l.res.h / 2.0f, DP(12), result_ok ? RGB(52, 199, 89) : theme.danger);
        /* Matnni avval o'lchab, kartochka markaziga joylaymiz. */
        rect_t tr = rect_make(l.res.x + DP(76), l.res.y, l.res.w - DP(96), l.res.h);
        int th = text_wrap(NULL, FONT_REGULAR, DP(25), tr, DP(36), theme.text, result, 3, NULL, NULL) - DP(36) + DP(25);
        tr.y += (l.res.h - th) / 2 - DP(4);
        text_wrap(s, FONT_REGULAR, DP(25), tr, DP(36), theme.text, result, 3, NULL, NULL);
    }
}

static void event(const event_t *ev, rect_t c) {
    layout_t l = layout(c);
    if (ui_tapped(ev, l.btn) && !check.busy) {
        result_ok = -1;
        fetch_start(&check, CHECK_URL);
    }
}

static int tick(void) {
    if (fetch_poll(&check)) {
        if (check.status == 200) {
            result_ok = 1;
            if (check.info.secure) {
                const char *v = check.info.tls;
                if (strncmp(v, "TLSv", 4) == 0) v += 4;
                snprintf(result, sizeof(result), "Internet bor · javob %ld ms. Xavfsiz ulanish (TLS %.12s), sertifikat tasdiqlandi",
                         check.elapsed_ms, v);
            } else {
                snprintf(result, sizeof(result), "Internet bor · javob %ld ms", check.elapsed_ms);
            }
        } else {
            result_ok = 0;
            if (check.status > 0) snprintf(result, sizeof(result), "Server xatosi: HTTP %d", check.status);
            else snprintf(result, sizeof(result), "Internet yo'q: %s", check.err);
        }
        return 1;
    }
    return check.busy || time(NULL) != last_state;
}

const app_t app_network = {
    .id = "network", .title = "Tarmoq",
    .c1 = RGB(60, 200, 220), .c2 = RGB(20, 140, 190),
    .icon = icon, .open = open_app, .draw = draw, .event = event, .tick = tick,
    .perms = PERM_INTERNET,
};
