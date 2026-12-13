/* Nur OS — Soat: jahon soati, budilnik, sekundomer (davralar bilan) va taymer.
 *
 * Budilnik va taymer ilova yopiq bo'lsa ham ishlaydi: shell soat ilovasini fonda
 * ishga tushiradi (app_t.bg — har soniyada chaqiriladi). Vaqti kelganda bildirishnoma
 * chiqadi, ekran yonadi va ilova "jiringlash" oynasi bilan ochiladi (ui_request_alert).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../notify.h"
#include "../prefs.h"
#include "../ui.h"

#define MAX_ALARMS 12
#define MAX_LAPS   99

enum { TAB_CLOCK, TAB_ALARM, TAB_STOPWATCH, TAB_TIMER, NTABS };
static const char *const tab_names[NTABS] = { "Soat", "Budilnik", "Sekundomer", "Taymer" };
static const char *const day_short[7] = { "Du", "Se", "Ch", "Pa", "Ju", "Sh", "Ya" }; /* dushanbadan */

typedef struct {
    int h, m;
    int on;
    int days;          /* bit 0 — dushanba … bit 6 — yakshanba; 0 — bir marta */
    long long fired;   /* oxirgi jiringlagan daqiqa kaliti (takrorlanmasligi uchun) */
} alarm_t;

static alarm_t alarms[MAX_ALARMS];
static int nalarms, loaded;
static int tab;

/* jiringlash: 0 — yo'q, 1 — budilnik, 2 — taymer */
static int ringing;
static int ring_alarm = -1;
static double ring_started;
static time_t snooze_at;   /* 0 — yo'q */
static int snooze_h, snooze_m;

/* sekundomer */
static int sw_running;
static double sw_started, sw_acc;
static double laps[MAX_LAPS];
static int nlaps;

/* taymer: 0 — sozlash, 1 — ishlayapti, 2 — pauza */
static int tm_state;
static int tm_set = 5 * 60;  /* tanlangan davomiylik, soniya */
static double tm_end, tm_left, tm_total;

/* budilnik muharriri */
static int ed_open, ed_index; /* ed_index -1 — yangi */
static alarm_t ed;
static int drag_field = -1, drag_y0, drag_v0; /* soat/daqiqa raqamini surish */

static double now_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

static double sw_elapsed(void) { return sw_acc + (sw_running ? now_s() - sw_started : 0); }

/* ---------- Saqlash ---------- */
static void alarms_path(char *buf, int len) { app_data_path("clock", buf, len, "alarms.txt"); }

static void alarms_save(void) {
    char p[512], tmp[530];
    alarms_path(p, sizeof(p));
    snprintf(tmp, sizeof(tmp), "%s.tmp", p);
    FILE *f = fopen(tmp, "w");
    if (!f) return;
    for (int i = 0; i < nalarms; i++)
        fprintf(f, "%d %d %d %d %lld\n", alarms[i].h, alarms[i].m, alarms[i].on, alarms[i].days, alarms[i].fired);
    if (fclose(f) == 0) rename(tmp, p);
}

static void alarms_load(void) {
    loaded = 1;
    nalarms = 0;
    char p[512];
    alarms_path(p, sizeof(p));
    FILE *f = fopen(p, "r");
    if (!f) return;
    alarm_t a;
    while (nalarms < MAX_ALARMS && fscanf(f, "%d %d %d %d %lld", &a.h, &a.m, &a.on, &a.days, &a.fired) == 5) {
        if (a.h < 0 || a.h > 23 || a.m < 0 || a.m > 59) continue;
        a.on = !!a.on;
        a.days &= 0x7f;
        alarms[nalarms++] = a;
    }
    fclose(f);
}

static int alarm_cmp(const void *x, const void *y) {
    const alarm_t *a = x, *b = y;
    return (a->h * 60 + a->m) - (b->h * 60 + b->m);
}

/* tm_wday (0 — yakshanba) → bit raqami (0 — dushanba) */
static int wday_bit(int wday) { return (wday + 6) % 7; }

static void days_text(int days, char *buf, int len) {
    if (days == 0) { snprintf(buf, (size_t)len, "Bir marta"); return; }
    if (days == 0x7f) { snprintf(buf, (size_t)len, "Har kuni"); return; }
    if (days == 0x1f) { snprintf(buf, (size_t)len, "Ish kunlari"); return; }
    if (days == 0x60) { snprintf(buf, (size_t)len, "Dam olish kunlari"); return; }
    int n = 0;
    buf[0] = 0;
    for (int i = 0; i < 7; i++)
        if (days & (1 << i)) n += snprintf(buf + n, (size_t)(len - n > 0 ? len - n : 0), "%s%s", n ? ", " : "", day_short[i]);
}

/* Budilnik keyingi marta qachon jiringlaydi (soniyalarda hozirdan), -1 — hech qachon. */
static long next_fire(const alarm_t *a, time_t now) {
    if (!a->on) return -1;
    struct tm tm;
    localtime_r(&now, &tm);
    long cur = tm.tm_hour * 3600L + tm.tm_min * 60 + tm.tm_sec;
    for (int d = 0; d < 8; d++) {
        int wd = (tm.tm_wday + d) % 7;
        if (a->days && !(a->days & (1 << wday_bit(wd)))) continue;
        long t = d * 86400L + a->h * 3600L + a->m * 60 - cur;
        if (t > 0) return t;
    }
    return -1;
}

static void fmt_until(long s, char *buf, int len) {
    long m = (s + 59) / 60, h = m / 60, d = h / 24;
    m %= 60;
    if (d > 0) snprintf(buf, (size_t)len, "%ld kun %ld soatdan keyin", d, h % 24);
    else if (h > 0) snprintf(buf, (size_t)len, "%ld soat %ld daqiqadan keyin", h, m);
    else snprintf(buf, (size_t)len, "%ld daqiqadan keyin", m < 1 ? 1 : m);
}

/* ---------- Fon tekshiruvi (har soniya) ---------- */
static void start_ring(int kind, int alarm) {
    ringing = kind;
    ring_alarm = alarm;
    ring_started = now_s();
    ui_request_alert();
}

static int bg(void) {
    if (!loaded) alarms_load();
    int changed = 0;
    if (tm_state == 1 && now_s() >= tm_end) {
        tm_state = 0;
        notify_post("Soat", "Taymer tugadi");
        start_ring(2, -1);
        changed = 1;
    }
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    long long key = ((long long)(tm.tm_year * 400 + tm.tm_yday)) * 1440 + tm.tm_hour * 60 + tm.tm_min;
    for (int i = 0; i < nalarms; i++) {
        alarm_t *a = &alarms[i];
        if (!a->on || a->h != tm.tm_hour || a->m != tm.tm_min || a->fired == key) continue;
        if (a->days && !(a->days & (1 << wday_bit(tm.tm_wday)))) continue;
        a->fired = key;
        if (!a->days) a->on = 0;
        alarms_save();
        char msg[64];
        snprintf(msg, sizeof(msg), "Budilnik — %02d:%02d", a->h, a->m);
        notify_post("Soat", msg);
        start_ring(1, i);
        changed = 1;
    }
    if (snooze_at && now >= snooze_at) {
        snooze_at = 0;
        char msg[64];
        snprintf(msg, sizeof(msg), "Budilnik — %02d:%02d (takror)", snooze_h, snooze_m);
        notify_post("Soat", msg);
        start_ring(1, -1);
        changed = 1;
    }
    return changed;
}

/* ---------- Ikonka ---------- */
static void icon(surface_t *s, rect_t r) {
    float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f, R = r.w * 0.32f;
    gfx_fill_circle(s, cx, cy, R, RGB(255, 255, 255));
    uint32_t hand = RGB(30, 34, 48);
    gfx_line(s, cx, cy, cx, cy - R * 0.7f, r.w * 0.06f, hand);
    gfx_line(s, cx, cy, cx + R * 0.5f, cy + R * 0.15f, r.w * 0.06f, hand);
    gfx_fill_circle(s, cx, cy, r.w * 0.045f, RGB(255, 140, 60));
}

static void open_app(void) {
    if (!loaded) alarms_load();
    if (ringing) return;
    const char *t = getenv("NUR_CLOCK_TAB"); /* sinov uchun */
    if (t) tab = atoi(t) % NTABS;
}

/* ---------- Maket ---------- */
static rect_t tabs_rect(rect_t c) { return rect_make(c.x + DP(24), c.y + DP(116), c.w - DP(48), DP(72)); }
static rect_t tab_rect(rect_t c, int i) {
    rect_t t = tabs_rect(c);
    int w = (t.w - DP(8)) / NTABS;
    return rect_make(t.x + DP(4) + i * w, t.y + DP(4), w, t.h - DP(8));
}
static rect_t body_rect(rect_t c) {
    rect_t t = tabs_rect(c);
    return rect_make(c.x, t.y + t.h + DP(16), c.w, c.y + c.h - (t.y + t.h + DP(16)));
}

static void arc(surface_t *s, float cx, float cy, float R, float a0, float a1, float w, uint32_t col) {
    int n = (int)(fabsf(a1 - a0) / (2 * (float)M_PI) * 160) + 2;
    float px = cx + sinf(a0) * R, py = cy - cosf(a0) * R;
    for (int i = 1; i <= n; i++) {
        float a = a0 + (a1 - a0) * i / n;
        float x = cx + sinf(a) * R, y = cy - cosf(a) * R;
        gfx_line(s, px, py, x, y, w, col);
        px = x;
        py = y;
    }
}

static void draw_dial(surface_t *s, rect_t dial, struct tm *tm, float sec) {
    float cx = dial.x + dial.w * 0.5f, cy = dial.y + dial.h * 0.5f, R = dial.w * 0.5f;
    gfx_fill_circle(s, cx, cy, R, theme.surface);
    for (int i = 0; i < 60; i++) {
        float a = i * (float)M_PI / 30.0f;
        float in = i % 5 == 0 ? R * 0.84f : R * 0.9f;
        gfx_line(s, cx + sinf(a) * in, cy - cosf(a) * in, cx + sinf(a) * R * 0.94f, cy - cosf(a) * R * 0.94f,
                 i % 5 == 0 ? DP(5) : DP(2), i % 5 == 0 ? theme.text : theme.text2);
    }
    float min = tm->tm_min + sec / 60.0f, hr = (tm->tm_hour % 12) + min / 60.0f;
    float ah = hr * (float)M_PI / 6.0f, am = min * (float)M_PI / 30.0f, as = sec * (float)M_PI / 30.0f;
    gfx_line(s, cx, cy, cx + sinf(ah) * R * 0.5f, cy - cosf(ah) * R * 0.5f, DP(12), theme.text);
    gfx_line(s, cx, cy, cx + sinf(am) * R * 0.74f, cy - cosf(am) * R * 0.74f, DP(8), theme.text);
    gfx_line(s, cx - sinf(as) * R * 0.15f, cy + cosf(as) * R * 0.15f, cx + sinf(as) * R * 0.8f,
             cy - cosf(as) * R * 0.8f, DP(3), RGB(255, 120, 50));
    gfx_fill_circle(s, cx, cy, DP(9), RGB(255, 120, 50));
}

/* ---- Soat ---- */
static void draw_clock(surface_t *s, rect_t b) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    struct tm tm;
    localtime_r(&ts.tv_sec, &tm);
    int d = b.w * 62 / 100;
    rect_t dial = rect_make(b.x + (b.w - d) / 2, b.y + DP(70), d, d);
    char buf[96];
    snprintf(buf, sizeof(buf), "%s, %d-%s", uz_weekdays[tm.tm_wday], tm.tm_mday, uz_months[tm.tm_mon]);
    text_draw_in(s, FONT_REGULAR, DP(28), rect_make(b.x, b.y + DP(8), b.w, DP(40)), ALIGN_CENTER, theme.text2, buf);
    draw_dial(s, dial, &tm, tm.tm_sec + ts.tv_nsec / 1e9f);
    snprintf(buf, sizeof(buf), "%02d:%02d:%02d", tm.tm_hour, tm.tm_min, tm.tm_sec);
    text_draw_in(s, FONT_LIGHT, DP(96), rect_make(b.x, dial.y + d + DP(30), b.w, DP(120)), ALIGN_CENTER, theme.text, buf);

    /* Keyingi budilnik */
    long best = -1;
    int bi = -1;
    for (int i = 0; i < nalarms; i++) {
        long t = next_fire(&alarms[i], ts.tv_sec);
        if (t >= 0 && (best < 0 || t < best)) { best = t; bi = i; }
    }
    rect_t card = rect_make(b.x + DP(24), dial.y + d + DP(170), b.w - DP(48), DP(110));
    gfx_fill_rrect(s, card, DP(28), theme.surface);
    if (bi >= 0) {
        char u[64];
        fmt_until(best, u, sizeof(u));
        snprintf(buf, sizeof(buf), "Keyingi budilnik: %02d:%02d", alarms[bi].h, alarms[bi].m);
        text_draw(s, FONT_MEDIUM, DP(28), card.x + DP(28), card.y + DP(18), theme.text, buf);
        text_draw(s, FONT_REGULAR, DP(24), card.x + DP(28), card.y + DP(60), theme.text2, u);
    } else {
        text_draw_in(s, FONT_REGULAR, DP(27), card, ALIGN_CENTER, theme.text2, "Yoqilgan budilnik yoʻq");
    }
}

/* ---- Budilnik ro'yxati ---- */
#define ROW_H DP(150)
static rect_t alarm_row(rect_t b, int i) { return rect_make(b.x + DP(24), b.y + i * (ROW_H + DP(14)), b.w - DP(48), ROW_H); }
static rect_t alarm_toggle(rect_t row) { return rect_make(row.x + row.w - DP(124), row.y + (row.h - DP(56)) / 2, DP(96), DP(56)); }
static rect_t add_button(rect_t b) { return rect_make(b.x + DP(24), b.y + b.h - DP(120), b.w - DP(48), DP(96)); }

static void draw_alarms(surface_t *s, rect_t b) {
    char buf[64];
    if (!nalarms)
        text_draw_in(s, FONT_REGULAR, DP(30), rect_make(b.x, b.y + DP(160), b.w, DP(60)), ALIGN_CENTER, theme.text2,
                     "Budilnik hali yoʻq");
    for (int i = 0; i < nalarms; i++) {
        rect_t r = alarm_row(b, i);
        if (r.y + r.h > b.y + b.h - DP(136)) break;
        alarm_t *a = &alarms[i];
        gfx_fill_rrect(s, r, DP(30), ui_pressed(r) ? theme.surface2 : theme.surface);
        snprintf(buf, sizeof(buf), "%02d:%02d", a->h, a->m);
        text_draw(s, FONT_LIGHT, DP(64), r.x + DP(28), r.y + DP(14), a->on ? theme.text : theme.text2, buf);
        days_text(a->days, buf, sizeof(buf));
        text_draw(s, FONT_REGULAR, DP(24), r.x + DP(30), r.y + DP(98), theme.text2, buf);
        ui_toggle(s, alarm_toggle(r), a->on);
    }
    rect_t ab = add_button(b);
    ui_button(s, ab, nalarms >= MAX_ALARMS ? "Koʻpi bilan 12 ta" : "+  Budilnik qoʻshish",
              nalarms >= MAX_ALARMS ? theme.surface2 : theme.accent, nalarms >= MAX_ALARMS ? theme.text2 : theme.on_accent,
              DP(30));
}

/* ---- Budilnik muharriri ---- */
typedef struct { rect_t hup, hdn, mup, mdn, hnum, mnum, day[7], cancel, save, del; } ed_layout_t;

static ed_layout_t ed_layout(rect_t b) {
    ed_layout_t l;
    int cx = b.x + b.w / 2, nw = DP(190), top = b.y + DP(40);
    l.hnum = rect_make(cx - nw - DP(30), top + DP(96), nw, DP(150));
    l.mnum = rect_make(cx + DP(30), top + DP(96), nw, DP(150));
    l.hup = rect_make(l.hnum.x, top, nw, DP(84));
    l.mup = rect_make(l.mnum.x, top, nw, DP(84));
    l.hdn = rect_make(l.hnum.x, l.hnum.y + l.hnum.h + DP(12), nw, DP(84));
    l.mdn = rect_make(l.mnum.x, l.hdn.y, nw, DP(84));
    int dy = l.hdn.y + DP(130), dw = (b.w - DP(48) - 6 * DP(10)) / 7;
    for (int i = 0; i < 7; i++) l.day[i] = rect_make(b.x + DP(24) + i * (dw + DP(10)), dy, dw, dw);
    int by = dy + dw + DP(70), bw = (b.w - DP(48) - DP(16)) / 2;
    l.cancel = rect_make(b.x + DP(24), by, bw, DP(92));
    l.save = rect_make(l.cancel.x + bw + DP(16), by, bw, DP(92));
    l.del = rect_make(b.x + DP(24), by + DP(108), b.w - DP(48), DP(84));
    return l;
}

static void chevron(surface_t *s, rect_t r, int up) {
    float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f, k = DP(16);
    uint32_t c = ui_pressed(r) ? theme.accent : theme.text2;
    gfx_line(s, cx - k, cy + (up ? k / 2 : -k / 2), cx, cy + (up ? -k / 2 : k / 2), DP(5), c);
    gfx_line(s, cx, cy + (up ? -k / 2 : k / 2), cx + k, cy + (up ? k / 2 : -k / 2), DP(5), c);
}

static void draw_editor(surface_t *s, rect_t b) {
    ed_layout_t l = ed_layout(b);
    char buf[64];
    text_draw_in(s, FONT_SEMIBOLD, DP(30), rect_make(b.x, b.y - DP(4), b.w, DP(40)), ALIGN_CENTER, theme.text2,
                 ed_index < 0 ? "Yangi budilnik" : "Budilnikni tahrirlash");
    chevron(s, l.hup, 1); chevron(s, l.mup, 1); chevron(s, l.hdn, 0); chevron(s, l.mdn, 0);
    gfx_fill_rrect(s, l.hnum, DP(28), drag_field == 0 ? theme.surface2 : theme.surface);
    gfx_fill_rrect(s, l.mnum, DP(28), drag_field == 1 ? theme.surface2 : theme.surface);
    snprintf(buf, sizeof(buf), "%02d", ed.h);
    text_draw_in(s, FONT_LIGHT, DP(100), l.hnum, ALIGN_CENTER, theme.text, buf);
    snprintf(buf, sizeof(buf), "%02d", ed.m);
    text_draw_in(s, FONT_LIGHT, DP(100), l.mnum, ALIGN_CENTER, theme.text, buf);
    text_draw_in(s, FONT_LIGHT, DP(90), rect_make(l.hnum.x + l.hnum.w, l.hnum.y, l.mnum.x - l.hnum.x - l.hnum.w, l.hnum.h),
                 ALIGN_CENTER, theme.text2, ":");
    for (int i = 0; i < 7; i++) {
        int on = ed.days & (1 << i);
        gfx_fill_rrect(s, l.day[i], l.day[i].w / 2, on ? theme.accent : theme.surface);
        text_draw_in(s, FONT_MEDIUM, DP(26), l.day[i], ALIGN_CENTER, on ? theme.on_accent : theme.text, day_short[i]);
    }
    days_text(ed.days, buf, sizeof(buf));
    text_draw_in(s, FONT_REGULAR, DP(24), rect_make(b.x, l.day[0].y + l.day[0].h + DP(14), b.w, DP(36)), ALIGN_CENTER,
                 theme.text2, buf);
    ui_button(s, l.cancel, "Bekor qilish", theme.surface2, theme.text, DP(28));
    ui_button(s, l.save, "Saqlash", theme.accent, theme.on_accent, DP(28));
    if (ed_index >= 0) ui_button(s, l.del, "Oʻchirish", theme.surface, theme.danger, DP(28));
}

/* ---- Sekundomer ---- */
typedef struct { rect_t b1, b2; } sw_layout_t;
static sw_layout_t sw_layout(rect_t b) {
    sw_layout_t l;
    int bw = (b.w - DP(48) - DP(16)) / 2, y = b.y + DP(250);
    l.b1 = rect_make(b.x + DP(24), y, bw, DP(96));
    l.b2 = rect_make(l.b1.x + bw + DP(16), y, bw, DP(96));
    return l;
}

static void fmt_sw(double e, char *buf, int len) {
    int cs = (int)(e * 100) % 100, ss = (int)e % 60, mm = (int)e / 60 % 60, hh = (int)e / 3600;
    if (hh) snprintf(buf, (size_t)len, "%d:%02d:%02d.%02d", hh, mm, ss, cs);
    else snprintf(buf, (size_t)len, "%02d:%02d.%02d", mm, ss, cs);
}

static void draw_stopwatch(surface_t *s, rect_t b) {
    char buf[64];
    double e = sw_elapsed();
    fmt_sw(e, buf, sizeof(buf));
    text_draw_in(s, FONT_LIGHT, DP(110), rect_make(b.x, b.y + DP(60), b.w, DP(140)), ALIGN_CENTER, theme.text, buf);
    sw_layout_t l = sw_layout(b);
    ui_button(s, l.b1, sw_running ? "Toʻxtatish" : (e > 0 ? "Davom etish" : "Boshlash"),
              sw_running ? theme.danger : theme.accent, RGB(255, 255, 255), DP(30));
    ui_button(s, l.b2, sw_running ? "Davra" : "Nolga qaytarish", theme.surface2,
              (sw_running || e > 0) ? theme.text : theme.text2, DP(30));
    /* Davralar: eng yangisi tepada; eng tez — yashil, eng sekin — qizil */
    if (!nlaps) return;
    int fast = 0, slow = 0;
    for (int i = 1; i < nlaps; i++) {
        if (laps[i] - laps[i - 1] < (fast ? laps[fast] - laps[fast - 1] : laps[0])) fast = i;
        if (laps[i] - laps[i - 1] > (slow ? laps[slow] - laps[slow - 1] : laps[0])) slow = i;
    }
    int y = l.b1.y + l.b1.h + DP(30);
    rect_t list = rect_make(b.x + DP(24), y, b.w - DP(48), b.y + b.h - y - DP(16));
    gfx_fill_rrect(s, list, DP(28), theme.surface);
    rect_t save = s->clip;
    gfx_set_clip(s, rect_inset(list, DP(4)));
    int rh = DP(68);
    for (int k = 0; k < nlaps && y + DP(16) + k * rh < list.y + list.h; k++) {
        int i = nlaps - 1 - k;
        double d = laps[i] - (i ? laps[i - 1] : 0);
        uint32_t col = nlaps > 2 && i == fast ? RGB(40, 170, 90) : nlaps > 2 && i == slow ? theme.danger : theme.text;
        int ry = list.y + DP(16) + k * rh;
        snprintf(buf, sizeof(buf), "Davra %d", i + 1);
        text_draw(s, FONT_REGULAR, DP(28), list.x + DP(28), ry + DP(12), col, buf);
        fmt_sw(d, buf, sizeof(buf));
        text_draw_in(s, FONT_MEDIUM, DP(28), rect_make(list.x, ry + DP(4), list.w - DP(230), DP(56)), ALIGN_RIGHT, col, buf);
        fmt_sw(laps[i], buf, sizeof(buf));
        text_draw_in(s, FONT_REGULAR, DP(26), rect_make(list.x, ry + DP(4), list.w - DP(28), DP(56)), ALIGN_RIGHT,
                     theme.text2, buf);
        if (k) gfx_fill_rect(s, rect_make(list.x + DP(28), ry, list.w - DP(56), 1), theme.divider);
    }
    s->clip = save;
}

/* ---- Taymer ---- */
static const int presets[6] = { 60, 180, 300, 600, 900, 1800 };
typedef struct { rect_t up[3], dn[3], num[3], pre[6], start, b1, b2, ring; } tm_layout_t;

static tm_layout_t tm_layout(rect_t b) {
    tm_layout_t l;
    int nw = DP(170), gap = DP(40), x0 = b.x + (b.w - 3 * nw - 2 * gap) / 2, top = b.y + DP(30);
    for (int i = 0; i < 3; i++) {
        int x = x0 + i * (nw + gap);
        l.up[i] = rect_make(x, top, nw, DP(80));
        l.num[i] = rect_make(x, top + DP(86), nw, DP(140));
        l.dn[i] = rect_make(x, top + DP(232), nw, DP(80));
    }
    int py = top + DP(350), pw = (b.w - DP(48) - 2 * DP(14)) / 3;
    for (int i = 0; i < 6; i++)
        l.pre[i] = rect_make(b.x + DP(24) + (i % 3) * (pw + DP(14)), py + (i / 3) * DP(100), pw, DP(84));
    l.start = rect_make(b.x + DP(24), py + DP(240), b.w - DP(48), DP(100));
    int d = b.w * 64 / 100;
    l.ring = rect_make(b.x + (b.w - d) / 2, b.y + DP(40), d, d);
    int bw = (b.w - DP(48) - DP(16)) / 2;
    l.b1 = rect_make(b.x + DP(24), l.ring.y + d + DP(60), bw, DP(96));
    l.b2 = rect_make(l.b1.x + bw + DP(16), l.b1.y, bw, DP(96));
    return l;
}

static double tm_remaining(void) {
    if (tm_state == 1) { double r = tm_end - now_s(); return r > 0 ? r : 0; }
    return tm_state == 2 ? tm_left : tm_set;
}

static void fmt_hms(int t, char *buf, int len) {
    if (t >= 3600) snprintf(buf, (size_t)len, "%d:%02d:%02d", t / 3600, t / 60 % 60, t % 60);
    else snprintf(buf, (size_t)len, "%02d:%02d", t / 60, t % 60);
}

static void draw_timer(surface_t *s, rect_t b) {
    tm_layout_t l = tm_layout(b);
    char buf[64];
    if (tm_state == 0) {
        int v[3] = { tm_set / 3600, tm_set / 60 % 60, tm_set % 60 };
        static const char *const lab[3] = { "soat", "daqiqa", "soniya" };
        for (int i = 0; i < 3; i++) {
            chevron(s, l.up[i], 1);
            chevron(s, l.dn[i], 0);
            gfx_fill_rrect(s, l.num[i], DP(28), drag_field == 10 + i ? theme.surface2 : theme.surface);
            snprintf(buf, sizeof(buf), "%02d", v[i]);
            text_draw_in(s, FONT_LIGHT, DP(84), rect_make(l.num[i].x, l.num[i].y, l.num[i].w, l.num[i].h - DP(28)),
                         ALIGN_CENTER, theme.text, buf);
            text_draw_in(s, FONT_REGULAR, DP(22), rect_make(l.num[i].x, l.num[i].y + l.num[i].h - DP(44), l.num[i].w, DP(30)),
                         ALIGN_CENTER, theme.text2, lab[i]);
        }
        for (int i = 0; i < 6; i++) {
            int sel = tm_set == presets[i];
            snprintf(buf, sizeof(buf), "%d daq", presets[i] / 60);
            gfx_fill_rrect(s, l.pre[i], DP(42), sel ? color_mix(theme.accent, theme.bg, 190) : theme.surface);
            text_draw_in(s, FONT_MEDIUM, DP(28), l.pre[i], ALIGN_CENTER, sel ? theme.accent : theme.text, buf);
        }
        ui_button(s, l.start, "Boshlash", tm_set > 0 ? theme.accent : theme.surface2,
                  tm_set > 0 ? theme.on_accent : theme.text2, DP(32));
        return;
    }
    double rem = tm_remaining();
    float frac = tm_total > 0 ? (float)(rem / tm_total) : 0;
    float cx = l.ring.x + l.ring.w * 0.5f, cy = l.ring.y + l.ring.h * 0.5f, R = l.ring.w * 0.5f - DP(14);
    arc(s, cx, cy, R, 0, 2 * (float)M_PI, DP(18), theme.surface2);
    if (frac > 0) arc(s, cx, cy, R, 0, 2 * (float)M_PI * frac, DP(18), tm_state == 2 ? theme.text2 : theme.accent);
    fmt_hms((int)ceil(rem), buf, sizeof(buf));
    text_draw_in(s, FONT_LIGHT, DP(96), rect_make(l.ring.x, (int)cy - DP(70), l.ring.w, DP(120)), ALIGN_CENTER,
                 theme.text, buf);
    fmt_hms((int)tm_total, buf, sizeof(buf));
    char t2[80];
    snprintf(t2, sizeof(t2), "Jami %s", buf);
    text_draw_in(s, FONT_REGULAR, DP(26), rect_make(l.ring.x, (int)cy + DP(56), l.ring.w, DP(40)), ALIGN_CENTER,
                 theme.text2, t2);
    ui_button(s, l.b1, tm_state == 1 ? "Pauza" : "Davom etish", tm_state == 1 ? theme.surface2 : theme.accent,
              tm_state == 1 ? theme.text : theme.on_accent, DP(30));
    ui_button(s, l.b2, "Bekor qilish", theme.surface, theme.danger, DP(30));
    rect_t plus = rect_make(l.b1.x, l.b1.y + DP(112), l.b1.w * 2 + DP(16), DP(84));
    ui_button(s, plus, "+1 daqiqa", theme.surface, theme.text, DP(28));
}

/* ---- Jiringlash ---- */
typedef struct { rect_t stop, snooze; } ring_layout_t;
static ring_layout_t ring_layout(rect_t c) {
    ring_layout_t l;
    l.stop = rect_make(c.x + DP(60), c.y + c.h - DP(300), c.w - DP(120), DP(110));
    l.snooze = rect_make(c.x + DP(60), c.y + c.h - DP(170), c.w - DP(120), DP(100));
    return l;
}

static void draw_ring(surface_t *s, rect_t c) {
    gfx_vgradient(s, c, RGB(255, 150, 70), RGB(220, 70, 60));
    float t = (float)(now_s() - ring_started);
    float cx = c.x + c.w * 0.5f, cy = c.y + c.h * 0.34f;
    for (int i = 0; i < 3; i++) {
        float p = fmodf(t * 0.6f + i / 3.0f, 1.0f);
        gfx_fill_circle(s, cx, cy, DP(120) + p * DP(180), RGBA(255, 255, 255, (int)(70 * (1 - p))));
    }
    gfx_fill_circle(s, cx, cy, DP(120), RGBA(255, 255, 255, 60));
    /* qo'ng'iroq belgisi: gumbaz + kengayib boruvchi tana + jiyak + til */
    float sw = sinf(t * 18) * DP(8);
    uint32_t w = RGB(255, 255, 255);
    gfx_fill_circle(s, cx + sw * 0.3f, cy - DP(66), DP(10), w);
    for (int yy = -DP(60); yy < DP(30); yy++) {
        float hw;
        if (yy < -DP(14)) { float d = (float)(yy + DP(14)) / DP(46); hw = DP(46) * sqrtf(fmaxf(0, 1 - d * d)); }
        else hw = DP(46) + (yy + DP(14)) * 0.36f;
        float off = sw * (yy + DP(60)) / (float)DP(90);
        gfx_fill_rect(s, rect_make((int)(cx - hw + off), (int)cy + yy, (int)(2 * hw), 1), w);
    }
    gfx_fill_rrect(s, rect_make((int)(cx - DP(72) + sw), (int)cy + DP(26), DP(144), DP(18)), DP(9), w);
    gfx_fill_circle(s, cx + sw * 1.6f, cy + DP(58), DP(15), w);

    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    char buf[64];
    snprintf(buf, sizeof(buf), "%02d:%02d", tm.tm_hour, tm.tm_min);
    text_draw_in(s, FONT_LIGHT, DP(130), rect_make(c.x, (int)cy + DP(200), c.w, DP(160)), ALIGN_CENTER,
                 RGB(255, 255, 255), buf);
    text_draw_in(s, FONT_MEDIUM, DP(40), rect_make(c.x, (int)cy + DP(370), c.w, DP(60)), ALIGN_CENTER, RGB(255, 255, 255),
                 ringing == 2 ? "Taymer tugadi" : "Budilnik");
    ring_layout_t l = ring_layout(c);
    ui_button(s, l.stop, "Toʻxtatish", RGB(255, 255, 255), RGB(220, 70, 60), DP(36));
    if (ringing == 1) ui_button(s, l.snooze, "5 daqiqadan keyin", RGBA(255, 255, 255, 60), RGB(255, 255, 255), DP(30));
}

static void draw(surface_t *s, rect_t c) {
    if (!loaded) alarms_load();
    if (ringing) { draw_ring(s, c); return; }
    gfx_fill_rect(s, c, theme.bg);
    ui_header(s, c, "Soat");
    rect_t tr = tabs_rect(c);
    gfx_fill_rrect(s, tr, tr.h / 2, theme.surface);
    for (int i = 0; i < NTABS; i++) {
        rect_t r = tab_rect(c, i);
        if (i == tab) gfx_fill_rrect(s, r, r.h / 2, theme.accent);
        text_draw_in(s, FONT_MEDIUM, DP(25), r, ALIGN_CENTER, i == tab ? theme.on_accent : theme.text2, tab_names[i]);
    }
    rect_t b = body_rect(c);
    rect_t save = s->clip;
    gfx_set_clip(s, rect_intersect(save, b));
    switch (tab) {
    case TAB_CLOCK: draw_clock(s, b); break;
    case TAB_ALARM: if (ed_open) draw_editor(s, b); else draw_alarms(s, b); break;
    case TAB_STOPWATCH: draw_stopwatch(s, b); break;
    case TAB_TIMER: draw_timer(s, b); break;
    }
    s->clip = save;
}

/* ---------- Hodisalar ---------- */
static void ed_begin(int index) {
    ed_open = 1;
    ed_index = index;
    if (index >= 0) ed = alarms[index];
    else {
        time_t now = time(NULL) + 3600;
        struct tm tm;
        localtime_r(&now, &tm);
        memset(&ed, 0, sizeof(ed));
        ed.h = tm.tm_hour;
        ed.m = 0;
        ed.on = 1;
    }
}

static void ed_commit(void) {
    ed.on = 1;
    ed.fired = 0;
    if (ed_index >= 0 && ed_index < nalarms) alarms[ed_index] = ed;
    else if (nalarms < MAX_ALARMS) alarms[nalarms++] = ed;
    qsort(alarms, (size_t)nalarms, sizeof(alarm_t), alarm_cmp);
    alarms_save();
    long t = next_fire(&ed, time(NULL));
    if (t >= 0) {
        char u[64], msg[96];
        fmt_until(t, u, sizeof(u));
        snprintf(msg, sizeof(msg), "Budilnik %s jiringlaydi", u);
        notify_post("Soat", msg);
    }
    ed_open = 0;
}

static int wrap(int v, int n) { return ((v % n) + n) % n; }

static void tm_set_part(int part, int v) {
    int p[3] = { tm_set / 3600, tm_set / 60 % 60, tm_set % 60 };
    p[part] = wrap(v, part == 0 ? 24 : 60);
    tm_set = p[0] * 3600 + p[1] * 60 + p[2];
}

static void event(const event_t *ev, rect_t c) {
    if (ringing) {
        ring_layout_t l = ring_layout(c);
        if (ui_tapped(ev, l.stop)) { ringing = 0; ring_alarm = -1; }
        else if (ringing == 1 && ui_tapped(ev, l.snooze)) {
            time_t now = time(NULL);
            struct tm tm;
            localtime_r(&now, &tm);
            snooze_h = tm.tm_hour;
            snooze_m = tm.tm_min;
            snooze_at = now + 300;
            ringing = 0;
            notify_post("Soat", "Budilnik 5 daqiqadan keyin takrorlanadi");
        }
        return;
    }
    for (int i = 0; i < NTABS; i++)
        if (ui_tapped(ev, tab_rect(c, i))) { tab = i; ed_open = 0; drag_field = -1; return; }
    rect_t b = body_rect(c);

    if (tab == TAB_ALARM && ed_open) {
        ed_layout_t l = ed_layout(b);
        /* soat/daqiqa raqamini yuqoriga-pastga surish */
        if (ev->type == EV_POINTER_DOWN) {
            if (rect_contains(l.hnum, ev->x, ev->y)) { drag_field = 0; drag_y0 = ev->y; drag_v0 = ed.h; }
            else if (rect_contains(l.mnum, ev->x, ev->y)) { drag_field = 1; drag_y0 = ev->y; drag_v0 = ed.m; }
        } else if (ev->type == EV_POINTER_MOVE && drag_field >= 0 && drag_field < 2) {
            int steps = (drag_y0 - ev->y) / DP(36);
            if (drag_field == 0) ed.h = wrap(drag_v0 + steps, 24);
            else ed.m = wrap(drag_v0 + steps, 60);
        } else if (ev->type == EV_POINTER_UP) drag_field = -1;
        if (ui_tapped(ev, l.hup)) ed.h = wrap(ed.h + 1, 24);
        if (ui_tapped(ev, l.hdn)) ed.h = wrap(ed.h - 1, 24);
        if (ui_tapped(ev, l.mup)) ed.m = wrap(ed.m + 1, 60);
        if (ui_tapped(ev, l.mdn)) ed.m = wrap(ed.m - 1, 60);
        for (int i = 0; i < 7; i++)
            if (ui_tapped(ev, l.day[i])) ed.days ^= 1 << i;
        if (ui_tapped(ev, l.cancel)) ed_open = 0;
        if (ui_tapped(ev, l.save)) ed_commit();
        if (ed_index >= 0 && ui_tapped(ev, l.del)) {
            memmove(&alarms[ed_index], &alarms[ed_index + 1], sizeof(alarm_t) * (size_t)(nalarms - ed_index - 1));
            nalarms--;
            alarms_save();
            ed_open = 0;
        }
        return;
    }
    if (tab == TAB_ALARM) {
        for (int i = 0; i < nalarms; i++) {
            rect_t r = alarm_row(b, i);
            if (r.y + r.h > b.y + b.h - DP(136)) break;
            rect_t tg = alarm_toggle(r);
            if (ui_tapped(ev, rect_inset(tg, -DP(14)))) {
                alarms[i].on = !alarms[i].on;
                alarms[i].fired = 0;
                alarms_save();
                return;
            }
            if (ui_tapped(ev, r)) { ed_begin(i); return; }
        }
        if (nalarms < MAX_ALARMS && ui_tapped(ev, add_button(b))) ed_begin(-1);
        return;
    }
    if (tab == TAB_STOPWATCH) {
        sw_layout_t l = sw_layout(b);
        if (ui_tapped(ev, l.b1)) {
            if (sw_running) sw_acc += now_s() - sw_started;
            else sw_started = now_s();
            sw_running = !sw_running;
        }
        if (ui_tapped(ev, l.b2)) {
            if (sw_running) { if (nlaps < MAX_LAPS) laps[nlaps++] = sw_elapsed(); }
            else { sw_acc = 0; nlaps = 0; }
        }
        return;
    }
    if (tab == TAB_TIMER) {
        tm_layout_t l = tm_layout(b);
        if (tm_state == 0) {
            int p[3] = { tm_set / 3600, tm_set / 60 % 60, tm_set % 60 };
            if (ev->type == EV_POINTER_DOWN) {
                for (int i = 0; i < 3; i++)
                    if (rect_contains(l.num[i], ev->x, ev->y)) { drag_field = 10 + i; drag_y0 = ev->y; drag_v0 = p[i]; }
            } else if (ev->type == EV_POINTER_MOVE && drag_field >= 10) {
                tm_set_part(drag_field - 10, drag_v0 + (drag_y0 - ev->y) / DP(36));
            } else if (ev->type == EV_POINTER_UP) drag_field = -1;
            for (int i = 0; i < 3; i++) {
                if (ui_tapped(ev, l.up[i])) tm_set_part(i, p[i] + 1);
                if (ui_tapped(ev, l.dn[i])) tm_set_part(i, p[i] - 1);
            }
            for (int i = 0; i < 6; i++)
                if (ui_tapped(ev, l.pre[i])) tm_set = presets[i];
            if (tm_set > 0 && ui_tapped(ev, l.start)) {
                tm_total = tm_set;
                tm_end = now_s() + tm_set;
                tm_state = 1;
            }
            return;
        }
        if (ui_tapped(ev, l.b1)) {
            if (tm_state == 1) { tm_left = tm_end - now_s(); if (tm_left < 0) tm_left = 0; tm_state = 2; }
            else { tm_end = now_s() + tm_left; tm_state = 1; }
        }
        if (ui_tapped(ev, l.b2)) tm_state = 0;
        rect_t plus = rect_make(l.b1.x, l.b1.y + DP(112), l.b1.w * 2 + DP(16), DP(84));
        if (ui_tapped(ev, plus)) {
            tm_total += 60;
            if (tm_state == 1) tm_end += 60;
            else tm_left += 60;
        }
    }
}

static int tick(void) {
    bg();
    return 1;
}

const app_t app_clock = {
    .id = "clock", .title = "Soat",
    .c1 = RGB(255, 170, 70), .c2 = RGB(250, 110, 60),
    .icon = icon, .open = open_app, .draw = draw, .event = event, .tick = tick, .bg = bg,
};
