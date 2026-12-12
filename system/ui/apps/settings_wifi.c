/* Nur OS — Sozlamalar → Wi-Fi sahifasi (wifid bilan ishlaydi). */
#include <linux/input-event-codes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "../net.h"
#include "../textedit.h"
#include "../ui.h"
#include "settings_wifi.h"

#define MAX_NETS 48
#define ROW_H    DP(104)

static wifi_status_t ws;
static wifi_net_t nets[MAX_NETS];
static int nnets;
static scroll_t sc;
static time_t last_read, last_scan;
static char local_err[96];

/* Parol oynasi (pw_open == 1) va yashirin tarmoq oynasi (pw_open == 2) */
static int pw_open, pw_show;
static char hs_buf[40];          /* yashirin tarmoq nomi */
static textedit_t hs_te;
static int hs_focus;             /* 0 — nom, 1 — parol */
static wifi_net_t pw_net;
static char pw_buf[72];
static textedit_t pw_te;

static void refresh(void) {
    wifi_get_status(&ws);
    nnets = wifi_scan_list(nets, MAX_NETS);
    last_read = time(NULL);
}

void wifi_page_open(void) {
    pw_open = 0;
    local_err[0] = 0;
    memset(&sc, 0, sizeof(sc));
    refresh();
    wifi_command("scan");
    last_scan = time(NULL);
}

int wifi_page_keyboard(void) { return pw_open; }

/* Signal belgisi: 3 yoy, darajaga qarab to'q. */
static void signal_icon(surface_t *s, float cx, float base, float unit, int level, uint32_t fg) {
    for (int k = 1; k <= 3; k++) {
        float R = unit * k;
        uint32_t c = level >= k ? fg : WITH_ALPHA(fg, 60);
        for (int i = 0; i < 8; i++) {
            float a0 = (float)M_PI * (1.25f + 0.5f * i / 8), a1 = (float)M_PI * (1.25f + 0.5f * (i + 1) / 8);
            gfx_line(s, cx + cosf(a0) * R, base + sinf(a0) * R, cx + cosf(a1) * R, base + sinf(a1) * R, unit * 0.42f, c);
        }
    }
    gfx_fill_circle(s, cx, base - unit * 0.1f, unit * 0.36f, fg);
}

static void lock_icon(surface_t *s, int x, int y, uint32_t c) {
    gfx_stroke_rrect(s, rect_make(x + DP(6), y - DP(4), DP(14), DP(22)), DP(7), DP(3), c);
    gfx_fill_rrect(s, rect_make(x, y + DP(10), DP(26), DP(20)), DP(4), c);
}

static const char *state_text(void) {
    if (!strcmp(ws.state, "connecting")) return "Ulanmoqda…";
    if (!strcmp(ws.state, "auth")) return "Parol tekshirilmoqda…";
    if (!strcmp(ws.state, "dhcp")) return "IP manzil olinmoqda…";
    if (!strcmp(ws.state, "connected")) return "Ulangan";
    return "";
}

static const char *err_text(void) {
    if (local_err[0]) return local_err;
    return state_text()[0] ? "" : ws.error;
}

typedef struct { rect_t toggle, cur, disc, forget, err, list_label, list; } wl_t;

static wl_t layout(rect_t c) {
    wl_t l;
    int x = c.x + DP(24), w = c.w - DP(48);
    l.toggle = rect_make(x, c.y + DP(180), w, DP(96));
    int y = l.toggle.y + l.toggle.h + DP(24);
    int has_cur = ws.enabled && state_text()[0];
    if (has_cur) {
        l.cur = rect_make(x, y, w, DP(124));
        int bw = (w - DP(16)) / 2;
        l.disc = rect_make(x, y + DP(124) + DP(14), bw, DP(76));
        l.forget = rect_make(x + bw + DP(16), l.disc.y, bw, DP(76));
        y = l.disc.y + l.disc.h + DP(24);
    } else {
        l.cur = l.disc = l.forget = rect_make(0, 0, 0, 0);
    }
    l.err = rect_make(x + DP(8), y, w - DP(16), 0);
    if (err_text()[0]) { l.err.h = DP(52); y += DP(52); }
    l.list_label = rect_make(x + DP(8), y + DP(8), w, DP(40));
    l.list = rect_make(c.x, y + DP(56), c.w, c.y + c.h - (y + DP(56)));
    return l;
}

static void draw_dialog(surface_t *s, rect_t c) {
    gfx_fill_rect(s, c, RGBA(0, 0, 0, 120));
    rect_t card = rect_make(c.x + DP(32), c.y + DP(160), c.w - DP(64), DP(440));
    gfx_shadow(s, card, DP(28), DP(24), RGBA(0, 0, 0, 90));
    gfx_fill_rrect(s, card, DP(32), theme.surface);
    char title[96];
    snprintf(title, sizeof(title), "“%s”", pw_net.ssid);
    text_draw(s, FONT_SEMIBOLD, DP(34), card.x + DP(32), card.y + DP(32), theme.text, title);
    text_draw(s, FONT_REGULAR, DP(24), card.x + DP(32), card.y + DP(84), theme.text2,
              pw_net.sec == WIFI_WPA3 ? "WPA3 · parolni kiriting" : "WPA2 · parolni kiriting");
    rect_t field = rect_make(card.x + DP(32), card.y + DP(136), card.w - DP(64), DP(84));
    gfx_fill_rrect(s, field, DP(18), theme.surface2);
    te_draw(s, &pw_te, rect_inset(field, DP(18)));
    rect_t show = rect_make(card.x + DP(32), field.y + field.h + DP(16), card.w - DP(64), DP(72));
    text_draw_in(s, FONT_REGULAR, DP(26), show, ALIGN_LEFT, theme.text, "Parolni koʻrsatish");
    ui_toggle(s, rect_make(show.x + show.w - DP(84), show.y + (show.h - DP(48)) / 2, DP(84), DP(48)), pw_show);
    int bw = (card.w - DP(64) - DP(16)) / 2, by = card.y + card.h - DP(32) - DP(84);
    ui_button(s, rect_make(card.x + DP(32), by, bw, DP(84)), "Bekor qilish", theme.surface2, theme.text, DP(26));
    int ok = pw_te.len >= 8;
    ui_button(s, rect_make(card.x + DP(48) + bw, by, bw, DP(84)), "Ulanish", ok ? theme.accent : theme.surface2,
              ok ? RGB(255, 255, 255) : theme.text2, DP(26));
}

/* Yashirin tarmoq oynasi */
typedef struct { rect_t card, name, pass, show, cancel, ok; } hd_t;
static hd_t hidden_layout(rect_t c) {
    hd_t h;
    h.card = rect_make(c.x + DP(32), c.y + DP(140), c.w - DP(64), DP(600));
    h.name = rect_make(h.card.x + DP(32), h.card.y + DP(170), h.card.w - DP(64), DP(84));
    h.pass = rect_make(h.card.x + DP(32), h.name.y + h.name.h + DP(20), h.card.w - DP(64), DP(84));
    h.show = rect_make(h.card.x + DP(32), h.pass.y + h.pass.h + DP(12), h.card.w - DP(64), DP(72));
    int bw = (h.card.w - DP(64) - DP(16)) / 2, by = h.card.y + h.card.h - DP(32) - DP(84);
    h.cancel = rect_make(h.card.x + DP(32), by, bw, DP(84));
    h.ok = rect_make(h.card.x + DP(48) + bw, by, bw, DP(84));
    return h;
}
static int hidden_ok(void) { return hs_te.len >= 1 && (pw_te.len == 0 || pw_te.len >= 8); }

static void draw_hidden(surface_t *s, rect_t c) {
    gfx_fill_rect(s, c, RGBA(0, 0, 0, 120));
    hd_t h = hidden_layout(c);
    gfx_shadow(s, h.card, DP(28), DP(24), RGBA(0, 0, 0, 90));
    gfx_fill_rrect(s, h.card, DP(32), theme.surface);
    text_draw(s, FONT_SEMIBOLD, DP(34), h.card.x + DP(32), h.card.y + DP(32), theme.text, "Yashirin tarmoq");
    text_wrap(s, FONT_REGULAR, DP(23), rect_make(h.card.x + DP(32), h.card.y + DP(84), h.card.w - DP(64), DP(80)), DP(32),
              theme.text2, "Nomini aniq kiriting. Ochiq tarmoq boʻlsa parolni boʻsh qoldiring.", 2, NULL, NULL);
    gfx_fill_rrect(s, h.name, DP(18), theme.surface2);
    if (hs_focus == 0) gfx_stroke_rrect(s, h.name, DP(18), DP(3), theme.accent);
    te_draw(s, &hs_te, rect_inset(h.name, DP(18)));
    gfx_fill_rrect(s, h.pass, DP(18), theme.surface2);
    if (hs_focus == 1) gfx_stroke_rrect(s, h.pass, DP(18), DP(3), theme.accent);
    te_draw(s, &pw_te, rect_inset(h.pass, DP(18)));
    text_draw_in(s, FONT_REGULAR, DP(26), h.show, ALIGN_LEFT, theme.text, "Parolni koʻrsatish");
    ui_toggle(s, rect_make(h.show.x + h.show.w - DP(84), h.show.y + (h.show.h - DP(48)) / 2, DP(84), DP(48)), pw_show);
    ui_button(s, h.cancel, "Bekor qilish", theme.surface2, theme.text, DP(26));
    int ok = hidden_ok();
    ui_button(s, h.ok, "Ulanish", ok ? theme.accent : theme.surface2, ok ? RGB(255, 255, 255) : theme.text2, DP(26));
}

static rect_t hidden_row(rect_t c, const wl_t *l) {
    int x = c.x + DP(24), w = c.w - DP(48);
    int y = l->list.y - (int)sc.offset + (nnets ? nnets * ROW_H : DP(100)) + DP(20);
    return rect_make(x, y, w, DP(88));
}

static void back(surface_t *s, rect_t c) {
    rect_t b = rect_make(c.x + DP(12), c.y + DP(8), DP(300), DP(80));
    if (ui_pressed(b)) gfx_fill_rrect(s, b, DP(20), theme.surface2);
    text_draw_in(s, FONT_MEDIUM, DP(30), rect_inset(b, DP(16)), ALIGN_LEFT, theme.accent, "‹ Sozlamalar");
}

void wifi_page_draw(surface_t *s, rect_t c) {
    gfx_fill_rect(s, c, theme.bg);
    back(s, c);
    text_draw(s, FONT_SEMIBOLD, DP(44), c.x + DP(32), c.y + DP(100), theme.text, "Wi-Fi");
    wl_t l = layout(c);

    gfx_fill_rrect(s, l.toggle, DP(28), theme.surface);
    text_draw_in(s, FONT_MEDIUM, DP(28), rect_make(l.toggle.x + DP(28), l.toggle.y, l.toggle.w, l.toggle.h), ALIGN_LEFT,
                 theme.text, "Wi-Fi");
    ui_toggle(s, rect_make(l.toggle.x + l.toggle.w - DP(28) - DP(84), l.toggle.y + (l.toggle.h - DP(48)) / 2, DP(84), DP(48)),
              ws.present && ws.enabled);

    if (!ws.present) {
        text_wrap(s, FONT_REGULAR, DP(25), rect_make(l.toggle.x + DP(8), l.toggle.y + l.toggle.h + DP(32), l.toggle.w - DP(16), DP(200)),
                  DP(36), theme.text2, "Wi-Fi qurilmasi topilmadi. Simli tarmoq (Ethernet) ishlatilmoqda.", 3, NULL, NULL);
        return;
    }
    if (!ws.enabled) {
        text_wrap(s, FONT_REGULAR, DP(25), rect_make(l.toggle.x + DP(8), l.toggle.y + l.toggle.h + DP(32), l.toggle.w - DP(16), DP(200)),
                  DP(36), theme.text2, "Wi-Fi oʻchiq. Yaqin atrofdagi tarmoqlarni koʻrish uchun yoqing.", 3, NULL, NULL);
        return;
    }

    if (l.cur.w) {
        gfx_fill_rrect(s, l.cur, DP(28), theme.surface);
        int conn = !strcmp(ws.state, "connected");
        signal_icon(s, l.cur.x + DP(58), l.cur.y + DP(80), DP(11), conn ? wifi_level(ws.signal) : 3,
                    conn ? theme.accent : theme.text2);
        text_draw(s, FONT_SEMIBOLD, DP(30), l.cur.x + DP(112), l.cur.y + DP(22), theme.text, ws.ssid);
        char sub[96];
        if (conn) snprintf(sub, sizeof(sub), "Ulangan · %s · %d dBm", ws.ip, ws.signal);
        else snprintf(sub, sizeof(sub), "%s", state_text());
        text_draw(s, FONT_REGULAR, DP(24), l.cur.x + DP(112), l.cur.y + DP(70), conn ? RGB(52, 170, 89) : theme.text2, sub);
        ui_button(s, l.disc, "Uzish", theme.surface, theme.text, DP(25));
        ui_button(s, l.forget, "Unutish", theme.surface, theme.danger, DP(25));
    }

    if (l.err.h) text_draw_in(s, FONT_MEDIUM, DP(25), l.err, ALIGN_LEFT, theme.danger, err_text());
    text_draw(s, FONT_SEMIBOLD, DP(22), l.list_label.x, l.list_label.y, theme.text2, "TARMOQLAR");

    gfx_set_clip(s, l.list);
    int x = c.x + DP(24), w = c.w - DP(48);
    int y0 = l.list.y - (int)sc.offset;
    if (!nnets) {
        text_draw_in(s, FONT_REGULAR, DP(25), rect_make(x, y0, w, DP(100)), ALIGN_CENTER, theme.text2, "Tarmoqlar qidirilmoqda…");
    } else {
        gfx_fill_rrect(s, rect_make(x, y0, w, nnets * ROW_H), DP(28), theme.surface);
    }
    for (int i = 0; i < nnets; i++) {
        wifi_net_t *n = &nets[i];
        rect_t r = rect_make(x, y0 + i * ROW_H, w, ROW_H);
        if (r.y + r.h < l.list.y || r.y > l.list.y + l.list.h) continue;
        if (ui_pressed(r) && !sc.moved && !pw_open) gfx_fill_rect(s, rect_inset(r, DP(2)), theme.surface2);
        signal_icon(s, r.x + DP(58), r.y + DP(70), DP(10), wifi_level(n->dbm), n->connected ? theme.accent : theme.text);
        text_draw(s, FONT_MEDIUM, DP(28), r.x + DP(112), r.y + DP(18), theme.text, n->ssid);
        const char *sub = n->connected ? "Ulangan"
                        : n->sec == WIFI_UNSUPPORTED ? "Qoʻllanmaydigan himoya"
                        : n->saved ? "Saqlangan"
                        : n->sec == WIFI_WPA3 ? "Himoyalangan (WPA3)"
                        : n->sec == WIFI_WPA2 ? "Himoyalangan (WPA2)" : "Ochiq tarmoq";
        char line[96];
        snprintf(line, sizeof(line), "%s · %s GHz", sub, n->freq < 3000 ? "2.4" : n->freq < 5925 ? "5" : "6");
        text_draw(s, FONT_REGULAR, DP(22), r.x + DP(112), r.y + DP(60), n->connected ? RGB(52, 170, 89) : theme.text2, line);
        if (n->sec != WIFI_OPEN) lock_icon(s, r.x + r.w - DP(60), r.y + (ROW_H - DP(30)) / 2, theme.text2);
        if (i < nnets - 1) gfx_fill_rect(s, rect_make(r.x + DP(112), r.y + ROW_H - 1, r.w - DP(136), 1), theme.divider);
    }
    rect_t hr = hidden_row(c, &l);
    gfx_fill_rrect(s, hr, DP(28), ui_pressed(hr) && !sc.moved && !pw_open ? theme.surface2 : theme.surface);
    text_draw_in(s, FONT_MEDIUM, DP(27), rect_make(hr.x + DP(28), hr.y, hr.w, hr.h), ALIGN_LEFT, theme.accent,
                 "+  Yashirin tarmoq qoʻshish");
    gfx_reset_clip(s);
    if (pw_open == 1) draw_dialog(s, c);
    else if (pw_open == 2) draw_hidden(s, c);
}

static void hex_str(const char *in, char *out, int len) {
    int o = 0;
    for (; *in && o < len - 3; in++) o += snprintf(out + o, (size_t)(len - o), "%02x", (unsigned char)*in);
    out[o] = 0;
}

static void close_dialog(void) {
    memset(pw_buf, 0, sizeof(pw_buf));
    memset(hs_buf, 0, sizeof(hs_buf));
    te_set(&pw_te, "");
    te_set(&hs_te, "");
    pw_open = 0;
}

static void hidden_event(const event_t *ev, rect_t c) {
    hd_t h = hidden_layout(c);
    textedit_t *te = hs_focus == 0 ? &hs_te : &pw_te;
    int r = te_event(te, ev, rect_inset(hs_focus == 0 ? h.name : h.pass, DP(18)));
    if ((r & TE_SUBMIT) && hs_focus == 0) { /* nomdan keyin — parolga */
        hs_focus = 1;
        te_focus(&hs_te, 0);
        te_focus(&pw_te, 1);
        return;
    }
    if (((r & TE_SUBMIT) || ui_tapped(ev, h.ok)) && hidden_ok()) {
        char sx[80], cmd[256];
        hs_buf[hs_te.len] = 0;
        pw_buf[pw_te.len] = 0;
        hex_str(hs_buf, sx, sizeof(sx));
        snprintf(cmd, sizeof(cmd), "hidden\t%s\t%s", sx, pw_buf);
        wifi_command(cmd);
        memset(cmd, 0, sizeof(cmd));
        local_err[0] = 0;
        last_read = 0;
        close_dialog();
        return;
    }
    if (r & TE_USED) return;
    if (ev->type == EV_POINTER_UP && rect_contains(h.name, ev->x, ev->y) && hs_focus != 0) {
        hs_focus = 0; te_focus(&pw_te, 0); te_focus(&hs_te, 1);
    } else if (ev->type == EV_POINTER_UP && rect_contains(h.pass, ev->x, ev->y) && hs_focus != 1) {
        hs_focus = 1; te_focus(&hs_te, 0); te_focus(&pw_te, 1);
    }
    if (ui_tapped(ev, h.show)) { pw_show = !pw_show; pw_te.password = !pw_show; pw_te.ver++; }
    if (ui_tapped(ev, h.cancel) || (ev->type == EV_KEY_PRESS && ev->key == KEY_ESC)) close_dialog();
}

static void connect_to(const wifi_net_t *n, const char *pass) {
    char cmd[256];
    snprintf(cmd, sizeof(cmd), "connect\t%s\t%s", n->ssid_hex, pass ? pass : "");
    wifi_command(cmd);
    local_err[0] = 0;
    last_read = 0;
}

static void dialog_event(const event_t *ev, rect_t c) {
    rect_t card = rect_make(c.x + DP(32), c.y + DP(160), c.w - DP(64), DP(440));
    rect_t field = rect_make(card.x + DP(32), card.y + DP(136), card.w - DP(64), DP(84));
    int r = te_event(&pw_te, ev, rect_inset(field, DP(18)));
    int bw = (card.w - DP(64) - DP(16)) / 2, by = card.y + card.h - DP(32) - DP(84);
    rect_t cancel = rect_make(card.x + DP(32), by, bw, DP(84)), ok = rect_make(card.x + DP(48) + bw, by, bw, DP(84));
    rect_t show = rect_make(card.x + DP(32), field.y + field.h + DP(16), card.w - DP(64), DP(72));
    if (((r & TE_SUBMIT) || ui_tapped(ev, ok)) && pw_te.len >= 8) {
        pw_buf[pw_te.len] = 0;
        connect_to(&pw_net, pw_buf);
        memset(pw_buf, 0, sizeof(pw_buf));
        te_set(&pw_te, "");
        pw_open = 0;
        return;
    }
    if (r & TE_USED) return;
    if (ui_tapped(ev, show)) { pw_show = !pw_show; pw_te.password = !pw_show; pw_te.ver++; }
    if (ui_tapped(ev, cancel) || (ev->type == EV_KEY_PRESS && ev->key == KEY_ESC)) close_dialog();
}

int wifi_page_event(const event_t *ev, rect_t c) {
    if (pw_open == 1) { dialog_event(ev, c); return 0; }
    if (pw_open == 2) { hidden_event(ev, c); return 0; }
    if (ui_tapped(ev, rect_make(c.x + DP(12), c.y + DP(8), DP(300), DP(80))) ||
        (ev->type == EV_KEY_PRESS && ev->key == KEY_BACKSPACE))
        return 1;
    wl_t l = layout(c);
    if (ui_tapped(ev, l.toggle) && ws.present) {
        wifi_command(ws.enabled ? "enable\t0" : "enable\t1");
        ws.enabled = !ws.enabled; /* darhol ko'rsatamiz; wifid holati keyin keladi */
        if (!ws.enabled) nnets = 0;
        local_err[0] = 0;
        return 0;
    }
    if (!ws.present || !ws.enabled) return 0;
    if (l.cur.w && ui_tapped(ev, l.disc)) { wifi_command("disconnect"); last_read = 0; return 0; }
    if (l.cur.w && ui_tapped(ev, l.forget)) {
        char cmd[96];
        snprintf(cmd, sizeof(cmd), "forget\t%s", ws.ssid_hex);
        wifi_command(cmd);
        last_read = 0;
        return 0;
    }
    scroll_event(&sc, ev, l.list);
    if (!sc.moved && rect_contains(l.list, ev->x, ev->y) && ui_tapped(ev, hidden_row(c, &l))) {
        pw_open = 2;
        pw_show = 0;
        hs_focus = 0;
        te_init(&hs_te, hs_buf, 33, 0);   /* SSID — 32 baytgacha */
        hs_te.placeholder = "Tarmoq nomi (SSID)";
        te_set(&hs_te, "");
        te_init(&pw_te, pw_buf, sizeof(pw_buf), 0);
        pw_te.password = 1;
        pw_te.placeholder = "Parol (ixtiyoriy)";
        te_set(&pw_te, "");
        te_focus(&hs_te, 1);
        return 0;
    }
    if (ev->type == EV_POINTER_UP && !sc.moved && rect_contains(l.list, ev->x, ev->y)) {
        int i = (ev->y - l.list.y + (int)sc.offset) / ROW_H;
        if (i < 0 || i >= nnets || ev->x < c.x + DP(24) || ev->x > c.x + c.w - DP(24)) return 0;
        wifi_net_t *n = &nets[i];
        if (n->connected) return 0;
        if (n->sec == WIFI_UNSUPPORTED) {
            snprintf(local_err, sizeof(local_err), "Bu tarmoq himoyasi hozircha qoʻllanmaydi");
            return 0;
        }
        if (n->sec == WIFI_OPEN || n->saved) { connect_to(n, NULL); return 0; }
        pw_net = *n;
        pw_open = 1;
        pw_show = 0;
        te_init(&pw_te, pw_buf, sizeof(pw_buf), 0);
        pw_te.password = 1;
        pw_te.placeholder = "Parol";
        te_set(&pw_te, "");
        te_focus(&pw_te, 1);
    }
    return 0;
}

int wifi_page_tick(void) {
    time_t t = time(NULL);
    int r = 0;
    if (t != last_read) {
        wifi_status_t old = ws;
        wifi_net_t on[MAX_NETS];
        int onn = nnets;
        memcpy(on, nets, sizeof(on));
        refresh();
        if (memcmp(&old, &ws, sizeof(ws)) || onn != nnets || memcmp(on, nets, sizeof(wifi_net_t) * (size_t)nnets)) r = 1;
    }
    if (ws.enabled && t - last_scan >= 10 && !pw_open) { wifi_command("scan"); last_scan = t; }
    r |= scroll_tick(&sc, nnets * ROW_H + DP(240));
    if (pw_open) r |= te_tick(&pw_te);
    if (pw_open == 2) r |= te_tick(&hs_te);
    return r;
}

/* Sozlamalar bosh sahifasi uchun qisqa holat matni. */
void wifi_summary(char *out, int len) {
    wifi_get_status(&ws);
    if (!ws.present) snprintf(out, (size_t)len, "Qurilma yoʻq");
    else if (!ws.enabled) snprintf(out, (size_t)len, "Oʻchiq");
    else if (!strcmp(ws.state, "connected")) snprintf(out, (size_t)len, "%s", ws.ssid);
    else if (state_text()[0]) snprintf(out, (size_t)len, "%s", state_text());
    else snprintf(out, (size_t)len, "Ulanmagan");
}
