/* Nur OS — Kalendar: oy ko'rinishi, tadbirlar, takrorlash va eslatmalar.
 *
 * Tadbirlar /data/apps/calendar/events.txt da saqlanadi. Eslatmalar ilova yopiq bo'lsa ham
 * ishlaydi: shell ilovani fonda ishga tushiradi (app_t.bg) va vaqti kelganda bildirishnoma
 * chiqadi. O'zbekistonning rasmiy bayramlari kalendarda ko'rsatiladi.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../notify.h"
#include "../prefs.h"
#include "../textedit.h"
#include "../ui.h"

#define MAX_EVENTS 256
#define TITLE_MAX  96

enum { REP_NONE, REP_WEEK, REP_MONTH, REP_YEAR, NREP };
enum { REM_NONE, REM_AT, REM_10M, REM_1H, REM_1D, NREM };

typedef struct {
    long id;
    int y, m, d;          /* m: 1..12 */
    int h, mi, allday;
    int remind, repeat, color;
    long long fired;      /* oxirgi eslatilgan takrorlanish vaqti (time_t) */
    char title[TITLE_MAX];
} cevent_t;

static cevent_t evs[MAX_EVENTS];
static int nevs, loaded;

static const char *const month_names[12] = { "Yanvar", "Fevral", "Mart", "Aprel", "May", "Iyun",
                                             "Iyul", "Avgust", "Sentabr", "Oktabr", "Noyabr", "Dekabr" };
static const char *const month_gen[12] = { "yanvar", "fevral", "mart", "aprel", "may", "iyun",
                                           "iyul", "avgust", "sentabr", "oktabr", "noyabr", "dekabr" };
static const char *const wd_short[7] = { "Du", "Se", "Ch", "Pa", "Ju", "Sh", "Ya" };
static const char *const wd_long[7] = { "dushanba", "seshanba", "chorshanba", "payshanba", "juma", "shanba", "yakshanba" };
static const char *const rep_names[NREP] = { "Yo'q", "Har hafta", "Har oy", "Har yil" };
static const char *const rem_names[NREM] = { "Yo'q", "Vaqtida", "10 daq", "1 soat", "1 kun" };
static const int rem_secs[NREM] = { -1, 0, 600, 3600, 86400 };
static const uint32_t ev_colors[6] = { RGB(66, 133, 244), RGB(52, 168, 83), RGB(234, 67, 53),
                                       RGB(251, 140, 0), RGB(142, 36, 170), RGB(0, 151, 167) };

/* rasmiy bayramlar (har yili) */
static const struct { int m, d; const char *name; } holidays[] = {
    { 1, 1, "Yangi yil" },
    { 1, 14, "Vatan himoyachilari kuni" },
    { 3, 8, "Xalqaro xotin-qizlar kuni" },
    { 3, 21, "Navroʻz bayrami" },
    { 5, 9, "Xotira va qadrlash kuni" },
    { 9, 1, "Mustaqillik kuni" },
    { 10, 1, "Oʻqituvchi va murabbiylar kuni" },
    { 12, 8, "Konstitutsiya kuni" },
};
#define NHOL ((int)(sizeof(holidays) / sizeof(holidays[0])))

/* ko'rinish holati */
static int view_y, view_m;          /* ko'rsatilayotgan oy */
static int sel_y, sel_m, sel_d;     /* tanlangan kun */
static scroll_t list_sc;
static int swipe_x0 = -1, swipe_y0, swiping;
static float slide;                 /* oy almashish animatsiyasi: -1..1 */

/* muharrir */
static int ed_open, ed_index;       /* ed_index -1 — yangi */
static cevent_t ed;
static char ed_buf[TITLE_MAX];
static textedit_t ed_te;
static int ed_te_ready, confirm_del;

/* ---------- Sana hisoblari ---------- */
static long days_from_civil(int y, int m, int d) {
    y -= m <= 2;
    long era = (y >= 0 ? y : y - 399) / 400;
    long yoe = y - era * 400;
    long doy = (153L * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static void civil_from_days(long z, int *y, int *m, int *d) {
    z += 719468;
    long era = (z >= 0 ? z : z - 146096) / 146097;
    long doe = z - era * 146097;
    long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long yy = yoe + era * 400;
    long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    long mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = (int)(mp < 10 ? mp + 3 : mp - 9);
    *y = (int)(yy + (*m <= 2));
}

static int days_in_month(int y, int m) {
    static const int dm[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 29;
    return dm[(m - 1) % 12];
}

/* 0 — dushanba … 6 — yakshanba */
static int weekday(int y, int m, int d) {
    long z = days_from_civil(y, m, d);
    return (int)(((z + 3) % 7 + 7) % 7);
}

static void today(int *y, int *m, int *d) {
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    *y = tm.tm_year + 1900;
    *m = tm.tm_mon + 1;
    *d = tm.tm_mday;
}

static time_t local_time(int y, int m, int d, int h, int mi) {
    struct tm tm = { 0 };
    tm.tm_year = y - 1900;
    tm.tm_mon = m - 1;
    tm.tm_mday = d;
    tm.tm_hour = h;
    tm.tm_min = mi;
    tm.tm_isdst = -1;
    return mktime(&tm);
}

static const char *holiday_on(int m, int d) {
    for (int i = 0; i < NHOL; i++)
        if (holidays[i].m == m && holidays[i].d == d) return holidays[i].name;
    return NULL;
}

/* Tadbir shu kunda bo'ladimi (takrorlanishni hisobga olib). */
static int occurs_on(const cevent_t *e, int y, int m, int d) {
    long a = days_from_civil(e->y, e->m, e->d), b = days_from_civil(y, m, d);
    if (b < a) return 0;
    switch (e->repeat) {
    case REP_WEEK: return (b - a) % 7 == 0;
    case REP_MONTH: return d == e->d;
    case REP_YEAR: return m == e->m && d == e->d;
    default: return a == b;
    }
}

static int ev_minutes(const cevent_t *e) { return e->allday ? -1 : e->h * 60 + e->mi; }

/* ---------- Saqlash ---------- */
static void events_path(char *buf, int len) { app_data_path("calendar", buf, len, "events.txt"); }

static void events_save(void) {
    char p[512], tmp[530];
    events_path(p, sizeof(p));
    snprintf(tmp, sizeof(tmp), "%s.tmp", p);
    FILE *f = fopen(tmp, "w");
    if (!f) return;
    for (int i = 0; i < nevs; i++) {
        const cevent_t *e = &evs[i];
        char t[TITLE_MAX];
        int n = 0;
        for (const char *q = e->title; *q && n < TITLE_MAX - 1; q++) t[n++] = (*q == '\n' || *q == '\r') ? ' ' : *q;
        t[n] = 0;
        fprintf(f, "%ld %d %d %d %d %d %d %d %d %d %lld %s\n", e->id, e->y, e->m, e->d, e->h, e->mi, e->allday, e->remind,
                e->repeat, e->color, e->fired, t);
    }
    if (fclose(f) == 0) rename(tmp, p);
}

static int ev_cmp(const void *x, const void *y) {
    const cevent_t *a = x, *b = y;
    long da = days_from_civil(a->y, a->m, a->d), db = days_from_civil(b->y, b->m, b->d);
    if (da != db) return da < db ? -1 : 1;
    return ev_minutes(a) - ev_minutes(b);
}

static void events_load(void) {
    loaded = 1;
    nevs = 0;
    char p[512];
    events_path(p, sizeof(p));
    FILE *f = fopen(p, "r");
    if (!f) return;
    char line[512];
    while (nevs < MAX_EVENTS && fgets(line, sizeof(line), f)) {
        cevent_t e;
        memset(&e, 0, sizeof(e));
        int off = 0;
        if (sscanf(line, "%ld %d %d %d %d %d %d %d %d %d %lld %n", &e.id, &e.y, &e.m, &e.d, &e.h, &e.mi, &e.allday, &e.remind,
                   &e.repeat, &e.color, &e.fired, &off) < 11)
            continue;
        if (e.y < 1900 || e.y > 9999 || e.m < 1 || e.m > 12 || e.d < 1 || e.d > days_in_month(e.y, e.m)) continue;
        if (e.h < 0 || e.h > 23 || e.mi < 0 || e.mi > 59) continue;
        e.allday = !!e.allday;
        if (e.remind < 0 || e.remind >= NREM) e.remind = REM_NONE;
        if (e.repeat < 0 || e.repeat >= NREP) e.repeat = REP_NONE;
        if (e.color < 0 || e.color >= 6) e.color = 0;
        snprintf(e.title, sizeof(e.title), "%s", line + off);
        size_t n = strlen(e.title);
        while (n && (e.title[n - 1] == '\n' || e.title[n - 1] == '\r' || e.title[n - 1] == ' ')) e.title[--n] = 0;
        if (!e.title[0]) snprintf(e.title, sizeof(e.title), "Tadbir");
        evs[nevs++] = e;
    }
    fclose(f);
    qsort(evs, (size_t)nevs, sizeof(cevent_t), ev_cmp);
}

/* ---------- Fon tekshiruvi (eslatmalar) ---------- */
static long last_bg_min = -1;

static int bg(void) {
    if (!loaded) events_load();
    time_t now = time(NULL);
    long minute = (long)(now / 60);
    if (minute == last_bg_min) return 0;
    last_bg_min = minute;
    int y, m, d, changed = 0;
    today(&y, &m, &d);
    long z0 = days_from_civil(y, m, d);
    for (int i = 0; i < nevs; i++) {
        cevent_t *e = &evs[i];
        if (e->remind == REM_NONE) continue;
        /* eslatma 1 kungacha oldin — bugun, ertaga va indinga bo'ladigan takrorlanishlar */
        for (int k = -1; k <= 2; k++) {
            int yy, mm, dd;
            civil_from_days(z0 + k, &yy, &mm, &dd);
            if (!occurs_on(e, yy, mm, dd)) continue;
            time_t occ = e->allday ? local_time(yy, mm, dd, 9, 0) : local_time(yy, mm, dd, e->h, e->mi);
            time_t at = occ - rem_secs[e->remind];
            if (at > now || now - at > 3600 || e->fired >= (long long)occ) continue;
            e->fired = (long long)occ;
            char msg[160];
            if (e->allday) snprintf(msg, sizeof(msg), "%s — %d-%s", e->title, dd, month_gen[mm - 1]);
            else if (k == 0) snprintf(msg, sizeof(msg), "%s — bugun %02d:%02d", e->title, e->h, e->mi);
            else snprintf(msg, sizeof(msg), "%s — %d-%s, %02d:%02d", e->title, dd, month_gen[mm - 1], e->h, e->mi);
            notify_post("Kalendar", msg);
            changed = 1;
        }
    }
    if (changed) events_save();
    return changed;
}

/* ---------- Ikonka ---------- */
static void icon(surface_t *s, rect_t r) {
    rect_t page = rect_make(r.x + r.w * 22 / 100, r.y + r.h * 24 / 100, r.w * 56 / 100, r.h * 54 / 100);
    gfx_fill_rrect(s, page, r.w / 14, RGB(255, 255, 255));
    gfx_fill_rrect(s, rect_make(page.x, page.y, page.w, page.h * 30 / 100), r.w / 14, RGB(234, 67, 53));
    gfx_fill_rect(s, rect_make(page.x, page.y + page.h * 18 / 100, page.w, page.h * 12 / 100), RGB(234, 67, 53));
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    char buf[8];
    snprintf(buf, sizeof(buf), "%d", tm.tm_mday);
    text_draw_in(s, FONT_SEMIBOLD, r.h * 26 / 100, rect_make(page.x, page.y + page.h * 30 / 100, page.w, page.h * 70 / 100), ALIGN_CENTER,
                 RGB(40, 44, 56), buf);
}

/* ---------- Maket ---------- */
typedef struct {
    rect_t month, prev, next, today_btn, wdays, grid, list, add;
    int cw, ch;
} cal_layout_t;

static cal_layout_t cal_layout(rect_t c) {
    cal_layout_t l;
    rect_t b = rect_make(c.x, c.y + DP(112), c.w, c.h - DP(112));
    l.month = rect_make(b.x + DP(24), b.y, b.w - DP(48), DP(80));
    l.prev = rect_make(l.month.x, l.month.y + DP(8), DP(64), DP(64));
    l.next = rect_make(l.month.x + DP(72), l.month.y + DP(8), DP(64), DP(64));
    l.today_btn = rect_make(l.month.x + l.month.w - DP(140), l.month.y + DP(12), DP(140), DP(56));
    l.wdays = rect_make(b.x + DP(16), l.month.y + l.month.h + DP(4), b.w - DP(32), DP(44));
    l.cw = l.wdays.w / 7;
    int avail = b.y + b.h - (l.wdays.y + l.wdays.h);
    l.ch = DP(76);
    if (l.ch * 6 > avail * 55 / 100) l.ch = avail * 55 / 100 / 6;
    l.grid = rect_make(l.wdays.x, l.wdays.y + l.wdays.h, l.cw * 7, l.ch * 6);
    int ly = l.grid.y + l.grid.h + DP(12);
    l.list = rect_make(b.x, ly, b.w, b.y + b.h - ly);
    l.add = rect_make(c.x + c.w - DP(32) - DP(112), c.y + c.h - DP(32) - DP(112), DP(112), DP(112));
    return l;
}

/* oy katakchasidagi kun: 0 — oy boshidagi birinchi katak */
static int grid_first_cell(int y, int m) { return weekday(y, m, 1); }

static rect_t cell_rect(const cal_layout_t *l, int idx) {
    return rect_make(l->grid.x + (idx % 7) * l->cw, l->grid.y + (idx / 7) * l->ch, l->cw, l->ch);
}

/* ---------- Chizish ---------- */
static int day_events(int y, int m, int d, int *out, int max) {
    int n = 0;
    for (int i = 0; i < nevs && n < max; i++)
        if (occurs_on(&evs[i], y, m, d)) out[n++] = i;
    /* vaqt bo'yicha (butun kunlik birinchi) */
    for (int i = 1; i < n; i++)
        for (int j = i; j > 0 && ev_minutes(&evs[out[j]]) < ev_minutes(&evs[out[j - 1]]); j--) {
            int t = out[j];
            out[j] = out[j - 1];
            out[j - 1] = t;
        }
    return n;
}

static void draw_month(surface_t *s, const cal_layout_t *l, int y, int m, int dx) {
    int ty, tmn, td;
    today(&ty, &tmn, &td);
    int first = grid_first_cell(y, m), dim = days_in_month(y, m);
    int py = m == 1 ? y - 1 : y, pm = m == 1 ? 12 : m - 1, pdim = days_in_month(py, pm);
    for (int idx = 0; idx < 42; idx++) {
        rect_t r = cell_rect(l, idx);
        r.x += dx;
        int d = idx - first + 1, cy = y, cm = m, other = 0;
        if (d < 1) { d += pdim; cm = pm; cy = py; other = 1; }
        else if (d > dim) { d -= dim; cm = m == 12 ? 1 : m + 1; cy = m == 12 ? y + 1 : y; other = 1; }
        int is_today = cy == ty && cm == tmn && d == td;
        int is_sel = cy == sel_y && cm == sel_m && d == sel_d;
        int wd = idx % 7;
        const char *hol = holiday_on(cm, d);
        float cx = r.x + r.w * 0.5f, ccy = r.y + r.h * 0.42f, R = (r.h < r.w ? r.h : r.w) * 0.36f;
        if (is_today) gfx_fill_circle(s, cx, ccy, R, theme.accent);
        else if (is_sel) gfx_fill_circle(s, cx, ccy, R, color_mix(theme.bg, theme.accent, 60));
        uint32_t col = is_today ? theme.on_accent : (hol || wd == 6) ? RGB(220, 70, 60) : theme.text;
        if (other) col = color_mix(col, theme.bg, 150);
        char buf[8];
        snprintf(buf, sizeof(buf), "%d", d);
        text_draw_in(s, is_today || is_sel ? FONT_SEMIBOLD : FONT_REGULAR, DP(28), rect_make(r.x, (int)(ccy - R), r.w, (int)(2 * R)),
                     ALIGN_CENTER, col, buf);
        /* tadbir nuqtalari (3 tagacha) */
        int ids[3], n = day_events(cy, cm, d, ids, 3);
        float dy = r.y + r.h * 0.86f, gap = DP(12);
        float x0 = cx - (n - 1) * gap / 2;
        for (int k = 0; k < n; k++) {
            uint32_t c = ev_colors[evs[ids[k]].color];
            gfx_fill_circle(s, x0 + k * gap, dy, DP(4), other ? color_mix(c, theme.bg, 140) : c);
        }
        if (hol && !n) gfx_fill_circle(s, cx, dy, DP(3), color_mix(RGB(220, 70, 60), theme.bg, other ? 140 : 0));
    }
}

static void fmt_day(char *buf, int len, int y, int m, int d) {
    int ty, tm_, td;
    today(&ty, &tm_, &td);
    long diff = days_from_civil(y, m, d) - days_from_civil(ty, tm_, td);
    const char *pre = diff == 0 ? "Bugun, " : diff == 1 ? "Ertaga, " : diff == -1 ? "Kecha, " : "";
    if (y == ty) snprintf(buf, (size_t)len, "%s%d-%s, %s", pre, d, month_gen[m - 1], wd_long[weekday(y, m, d)]);
    else snprintf(buf, (size_t)len, "%s%d-%s %d, %s", pre, d, month_gen[m - 1], y, wd_long[weekday(y, m, d)]);
}

static rect_t list_row(const cal_layout_t *l, int i) {
    return rect_make(l->list.x + DP(24), l->list.y + DP(64) + i * DP(108) - (int)list_sc.offset, l->list.w - DP(48), DP(96));
}

static void draw_list(surface_t *s, const cal_layout_t *l) {
    char hdr[96];
    fmt_day(hdr, sizeof(hdr), sel_y, sel_m, sel_d);
    gfx_fill_rect(s, rect_make(l->list.x + DP(24), l->list.y - DP(6), l->list.w - DP(48), DP(2) > 1 ? DP(2) : 1), theme.divider);
    text_draw_in(s, FONT_SEMIBOLD, DP(28), rect_make(l->list.x + DP(32), l->list.y, l->list.w - DP(64), DP(56)), ALIGN_LEFT,
                 theme.text, hdr);
    rect_t save = s->clip;
    gfx_set_clip(s, rect_intersect(save, rect_make(l->list.x, l->list.y + DP(56), l->list.w, l->list.h - DP(56))));
    int ids[64], n = day_events(sel_y, sel_m, sel_d, ids, 64), row = 0;
    const char *hol = holiday_on(sel_m, sel_d);
    if (hol) {
        rect_t r = list_row(l, row++);
        gfx_fill_rrect(s, r, DP(20), color_mix(theme.surface, RGB(220, 70, 60), 40));
        gfx_fill_rrect(s, rect_make(r.x + DP(16), r.y + DP(18), DP(8), r.h - DP(36)), DP(4), RGB(220, 70, 60));
        text_draw_in(s, FONT_MEDIUM, DP(28), rect_make(r.x + DP(44), r.y + DP(10), r.w - DP(60), DP(44)), ALIGN_LEFT, theme.text, hol);
        text_draw_in(s, FONT_REGULAR, DP(23), rect_make(r.x + DP(44), r.y + DP(50), r.w - DP(60), DP(36)), ALIGN_LEFT, theme.text2,
                     "Bayram · dam olish kuni");
    }
    for (int k = 0; k < n; k++) {
        const cevent_t *e = &evs[ids[k]];
        rect_t r = list_row(l, row++);
        gfx_fill_rrect(s, r, DP(20), ui_pressed(r) ? theme.surface2 : theme.surface);
        gfx_fill_rrect(s, rect_make(r.x + DP(16), r.y + DP(18), DP(8), r.h - DP(36)), DP(4), ev_colors[e->color]);
        char sub[96];
        int n2 = 0;
        if (e->allday) n2 = snprintf(sub, sizeof(sub), "Butun kun");
        else n2 = snprintf(sub, sizeof(sub), "%02d:%02d", e->h, e->mi);
        if (e->repeat) n2 += snprintf(sub + n2, sizeof(sub) - (size_t)n2, " · %s", rep_names[e->repeat]);
        if (e->remind) snprintf(sub + n2, sizeof(sub) - (size_t)n2, " · eslatma: %s", rem_names[e->remind]);
        text_draw_in(s, FONT_MEDIUM, DP(28), rect_make(r.x + DP(44), r.y + DP(10), r.w - DP(60), DP(44)), ALIGN_LEFT, theme.text, e->title);
        text_draw_in(s, FONT_REGULAR, DP(23), rect_make(r.x + DP(44), r.y + DP(50), r.w - DP(60), DP(36)), ALIGN_LEFT, theme.text2, sub);
    }
    if (!row)
        text_draw_in(s, FONT_REGULAR, DP(26), rect_make(l->list.x, l->list.y + DP(64), l->list.w, DP(80)), ALIGN_CENTER, theme.text2,
                     "Tadbirlar yoʻq");
    s->clip = save;
    list_sc.view_h = l->list.h - DP(56);
}

static int list_content_h(void) {
    int ids[64], n = day_events(sel_y, sel_m, sel_d, ids, 64) + (holiday_on(sel_m, sel_d) != NULL);
    return n * DP(108) + DP(150);
}

static void draw_arrow(surface_t *s, rect_t r, int dir, uint32_t c) {
    float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f, k = r.h * 0.16f;
    dir = -dir;
    gfx_line(s, cx + dir * k * 0.5f, cy - k, cx - dir * k * 0.5f, cy, DP(4), c);
    gfx_line(s, cx - dir * k * 0.5f, cy, cx + dir * k * 0.5f, cy + k, DP(4), c);
}

/* ---------- Muharrir ---------- */
typedef struct {
    rect_t title, dprev, date, dnext, allday, hup, hdn, hnum, mup, mdn, mnum, rem[NREM], rep[NREP], col[6], cancel, save, del;
    rect_t lbl_rem, lbl_rep, lbl_col;
} ed_layout_t;

static ed_layout_t ed_layout(rect_t c) {
    ed_layout_t l;
    int x = c.x + DP(32), w = c.w - DP(64), y = c.y + DP(112);
    l.title = rect_make(x, y, w, DP(84));
    y += DP(104);
    l.dprev = rect_make(x, y, DP(72), DP(72));
    l.dnext = rect_make(x + w - DP(72), y, DP(72), DP(72));
    l.date = rect_make(x + DP(80), y, w - DP(160), DP(72));
    y += DP(88);
    l.allday = rect_make(x, y, w, DP(72));
    y += DP(84);
    int nw = DP(120);
    int cx = c.x + c.w / 2;
    l.hup = rect_make(cx - DP(24) - nw, y, nw, DP(52));
    l.mup = rect_make(cx + DP(24), y, nw, DP(52));
    l.hnum = rect_make(l.hup.x, y + DP(52), nw, DP(100));
    l.mnum = rect_make(l.mup.x, y + DP(52), nw, DP(100));
    l.hdn = rect_make(l.hup.x, y + DP(152), nw, DP(52));
    l.mdn = rect_make(l.mup.x, y + DP(152), nw, DP(52));
    y += DP(220);
    l.lbl_rem = rect_make(x, y, w, DP(40));
    y += DP(44);
    int gap = DP(10), cw = (w - gap * (NREM - 1)) / NREM;
    for (int i = 0; i < NREM; i++) l.rem[i] = rect_make(x + i * (cw + gap), y, cw, DP(64));
    y += DP(84);
    l.lbl_rep = rect_make(x, y, w, DP(40));
    y += DP(44);
    cw = (w - gap * (NREP - 1)) / NREP;
    for (int i = 0; i < NREP; i++) l.rep[i] = rect_make(x + i * (cw + gap), y, cw, DP(64));
    y += DP(84);
    l.lbl_col = rect_make(x, y, w, DP(40));
    y += DP(48);
    for (int i = 0; i < 6; i++) l.col[i] = rect_make(x + i * DP(84), y, DP(64), DP(64));
    int by = c.y + c.h - DP(120);
    if (by < y + DP(84)) by = y + DP(84);
    int bw = (w - DP(16)) / 2;
    l.cancel = rect_make(x, by, bw, DP(88));
    l.save = rect_make(x + bw + DP(16), by, bw, DP(88));
    l.del = rect_make(x + w - DP(220), c.y + DP(24), DP(220), DP(64));
    return l;
}

static void chip(surface_t *s, rect_t r, const char *t, int on) {
    gfx_fill_rrect(s, r, r.h / 2, on ? theme.accent : theme.surface);
    text_draw_in(s, FONT_MEDIUM, DP(22), r, ALIGN_CENTER, on ? theme.on_accent : theme.text2, t);
}

static void draw_editor(surface_t *s, rect_t c) {
    ed_layout_t l = ed_layout(c);
    ui_header(s, c, ed_index >= 0 ? "Tadbir" : "Yangi tadbir");
    if (ed_index >= 0) {
        gfx_fill_rrect(s, l.del, l.del.h / 2, confirm_del ? theme.danger : theme.surface);
        text_draw_in(s, FONT_MEDIUM, DP(24), l.del, ALIGN_CENTER, confirm_del ? RGB(255, 255, 255) : theme.danger,
                     confirm_del ? "Tasdiqlash" : "Oʻchirish");
    }
    gfx_fill_rrect(s, l.title, DP(18), ed_te.focused ? theme.accent : theme.divider);
    gfx_fill_rrect(s, rect_inset(l.title, DP(2)), DP(16), theme.surface);
    rect_t save = s->clip;
    te_draw(s, &ed_te, rect_make(l.title.x + DP(20), l.title.y + DP(4), l.title.w - DP(40), l.title.h - DP(8)));
    s->clip = save;

    gfx_fill_rrect(s, l.dprev, DP(36), ui_pressed(l.dprev) ? theme.surface2 : theme.surface);
    gfx_fill_rrect(s, l.dnext, DP(36), ui_pressed(l.dnext) ? theme.surface2 : theme.surface);
    draw_arrow(s, l.dprev, -1, theme.text);
    draw_arrow(s, l.dnext, 1, theme.text);
    char buf[96];
    fmt_day(buf, sizeof(buf), ed.y, ed.m, ed.d);
    text_draw_in(s, FONT_MEDIUM, DP(27), l.date, ALIGN_CENTER, theme.text, buf);

    text_draw_in(s, FONT_REGULAR, DP(28), l.allday, ALIGN_LEFT, theme.text, "Butun kun");
    ui_toggle(s, rect_make(l.allday.x + l.allday.w - DP(100), l.allday.y + DP(12), DP(100), DP(52)), ed.allday);

    uint32_t tc = ed.allday ? color_mix(theme.text, theme.bg, 170) : theme.text;
    rect_t ups[2] = { l.hup, l.mup }, dns[2] = { l.hdn, l.mdn }, nums[2] = { l.hnum, l.mnum };
    int vals[2] = { ed.h, ed.mi };
    for (int i = 0; i < 2; i++) {
        if (!ed.allday) {
            float cx = ups[i].x + ups[i].w * 0.5f, cy = ups[i].y + ups[i].h * 0.5f, k = DP(10);
            gfx_line(s, cx - k, cy + k * 0.5f, cx, cy - k * 0.5f, DP(4), theme.text2);
            gfx_line(s, cx, cy - k * 0.5f, cx + k, cy + k * 0.5f, DP(4), theme.text2);
            cx = dns[i].x + dns[i].w * 0.5f;
            cy = dns[i].y + dns[i].h * 0.5f;
            gfx_line(s, cx - k, cy - k * 0.5f, cx, cy + k * 0.5f, DP(4), theme.text2);
            gfx_line(s, cx, cy + k * 0.5f, cx + k, cy - k * 0.5f, DP(4), theme.text2);
        }
        snprintf(buf, sizeof(buf), "%02d", vals[i]);
        gfx_fill_rrect(s, nums[i], DP(20), theme.surface);
        text_draw_in(s, FONT_SEMIBOLD, DP(60), nums[i], ALIGN_CENTER, tc, buf);
    }
    text_draw_in(s, FONT_SEMIBOLD, DP(60), rect_make(l.hnum.x + l.hnum.w, l.hnum.y, l.mnum.x - l.hnum.x - l.hnum.w, l.hnum.h),
                 ALIGN_CENTER, tc, ":");

    text_draw_in(s, FONT_MEDIUM, DP(24), l.lbl_rem, ALIGN_LEFT, theme.text2, "Eslatma");
    for (int i = 0; i < NREM; i++) chip(s, l.rem[i], rem_names[i], ed.remind == i);
    text_draw_in(s, FONT_MEDIUM, DP(24), l.lbl_rep, ALIGN_LEFT, theme.text2, "Takrorlash");
    for (int i = 0; i < NREP; i++) chip(s, l.rep[i], rep_names[i], ed.repeat == i);
    text_draw_in(s, FONT_MEDIUM, DP(24), l.lbl_col, ALIGN_LEFT, theme.text2, "Rang");
    for (int i = 0; i < 6; i++) {
        rect_t r = l.col[i];
        float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f;
        if (ed.color == i) gfx_fill_circle(s, cx, cy, r.w * 0.5f, color_mix(theme.bg, ev_colors[i], 90));
        gfx_fill_circle(s, cx, cy, r.w * 0.36f, ev_colors[i]);
    }
    ui_button(s, l.cancel, "Bekor qilish", theme.surface, theme.text, DP(28));
    ui_button(s, l.save, "Saqlash", theme.accent, theme.on_accent, DP(28));
}

static void ed_begin(int index) {
    ed_open = 1;
    ed_index = index;
    confirm_del = 0;
    if (index >= 0) ed = evs[index];
    else {
        memset(&ed, 0, sizeof(ed));
        ed.y = sel_y;
        ed.m = sel_m;
        ed.d = sel_d;
        time_t now = time(NULL) + 3600;
        struct tm tm;
        localtime_r(&now, &tm);
        ed.h = tm.tm_hour;
        ed.mi = 0;
        ed.remind = REM_10M;
        ed.id = (long)time(NULL);
    }
    if (!ed_te_ready) {
        te_init(&ed_te, ed_buf, sizeof(ed_buf), 0);
        ed_te.placeholder = "Nomi (masalan, Uchrashuv)";
        ed_te.size = DP(30);
        ed_te_ready = 1;
    }
    te_set(&ed_te, index >= 0 ? ed.title : "");
    te_focus(&ed_te, index < 0);
}

static void ed_commit(void) {
    char t[TITLE_MAX];
    snprintf(t, sizeof(t), "%.*s", ed_te.len, ed_buf);
    char *p = t;
    while (*p == ' ') p++;
    snprintf(ed.title, sizeof(ed.title), "%s", *p ? p : "Tadbir");
    ed.fired = 0;
    /* o'tgan vaqtga eslatma qo'yilsa — darhol jiringlamasin */
    time_t now = time(NULL);
    if (ed.repeat == REP_NONE) {
        time_t occ = ed.allday ? local_time(ed.y, ed.m, ed.d, 9, 0) : local_time(ed.y, ed.m, ed.d, ed.h, ed.mi);
        if (occ - (ed.remind ? rem_secs[ed.remind] : 0) <= now) ed.fired = (long long)occ;
    }
    if (ed_index >= 0 && ed_index < nevs) evs[ed_index] = ed;
    else if (nevs < MAX_EVENTS) evs[nevs++] = ed;
    else notify_post("Kalendar", "Tadbirlar soni chegarasiga yetildi");
    qsort(evs, (size_t)nevs, sizeof(cevent_t), ev_cmp);
    events_save();
    sel_y = ed.y;
    sel_m = ed.m;
    sel_d = ed.d;
    view_y = ed.y;
    view_m = ed.m;
    te_focus(&ed_te, 0);
    ed_open = 0;
    last_bg_min = -1;
}

static void ed_shift_day(int k) {
    int y, m, d;
    civil_from_days(days_from_civil(ed.y, ed.m, ed.d) + k, &y, &m, &d);
    ed.y = y;
    ed.m = m;
    ed.d = d;
}

/* ---------- Asosiy ---------- */
static void go_month(int delta) {
    int z = view_y * 12 + (view_m - 1) + delta;
    if (z < 1900 * 12 || z > 9999 * 12) return;
    view_y = z / 12;
    view_m = z % 12 + 1;
    int dim = days_in_month(view_y, view_m);
    sel_y = view_y;
    sel_m = view_m;
    if (sel_d > dim) sel_d = dim;
    list_sc.offset = 0;
    if (ui_animations()) slide = delta > 0 ? 1 : -1;
}

static void open_app(void) {
    if (!loaded) events_load();
    int y, m, d;
    today(&y, &m, &d);
    view_y = sel_y = y;
    view_m = sel_m = m;
    sel_d = d;
    const char *t = getenv("NUR_CAL_DATE"); /* sinov uchun: YYYY-MM-DD */
    if (t && sscanf(t, "%d-%d-%d", &y, &m, &d) == 3 && m >= 1 && m <= 12 && d >= 1 && d <= days_in_month(y, m)) {
        view_y = sel_y = y;
        view_m = sel_m = m;
        sel_d = d;
    }
    ed_open = 0;
    if (getenv("NUR_CAL_EDIT")) ed_begin(atoi(getenv("NUR_CAL_EDIT")) - 1 < nevs ? atoi(getenv("NUR_CAL_EDIT")) - 1 : -1);
    list_sc.offset = 0;
}

static void draw(surface_t *s, rect_t c) {
    if (!loaded) events_load();
    gfx_fill_rect(s, c, theme.bg);
    if (ed_open) { draw_editor(s, c); return; }
    ui_header(s, c, "Kalendar");
    cal_layout_t l = cal_layout(c);
    char buf[64];
    snprintf(buf, sizeof(buf), "%s %d", month_names[view_m - 1], view_y);
    gfx_fill_rrect(s, l.prev, DP(32), ui_pressed(l.prev) ? theme.surface2 : theme.surface);
    gfx_fill_rrect(s, l.next, DP(32), ui_pressed(l.next) ? theme.surface2 : theme.surface);
    draw_arrow(s, l.prev, -1, theme.text);
    draw_arrow(s, l.next, 1, theme.text);
    text_draw_in(s, FONT_SEMIBOLD, DP(34), rect_make(l.next.x + l.next.w + DP(20), l.month.y, DP(340), l.month.h), ALIGN_LEFT,
                 theme.text, buf);
    int ty, tm_, td;
    today(&ty, &tm_, &td);
    int on_today = sel_y == ty && sel_m == tm_ && sel_d == td && view_y == ty && view_m == tm_;
    gfx_fill_rrect(s, l.today_btn, l.today_btn.h / 2, on_today ? theme.surface : color_mix(theme.bg, theme.accent, 50));
    text_draw_in(s, FONT_MEDIUM, DP(24), l.today_btn, ALIGN_CENTER, on_today ? theme.text2 : theme.accent, "Bugun");
    for (int i = 0; i < 7; i++)
        text_draw_in(s, FONT_MEDIUM, DP(22), rect_make(l.wdays.x + i * l.cw, l.wdays.y, l.cw, l.wdays.h), ALIGN_CENTER,
                     i == 6 ? RGB(220, 70, 60) : theme.text2, wd_short[i]);
    rect_t save = s->clip;
    gfx_set_clip(s, rect_intersect(save, rect_make(c.x, l.grid.y, c.w, l.grid.h)));
    int dx = swiping ? swiping : 0;
    if (slide != 0) dx = (int)(slide * c.w);
    draw_month(s, &l, view_y, view_m, dx);
    if (dx) {
        int z = view_y * 12 + view_m - 1 + (dx > 0 ? -1 : 1);
        draw_month(s, &l, z / 12, z % 12 + 1, dx > 0 ? dx - c.w : dx + c.w);
    }
    s->clip = save;
    draw_list(s, &l);
    /* "+" tugmasi */
    float cx = l.add.x + l.add.w * 0.5f, cy = l.add.y + l.add.h * 0.5f;
    gfx_shadow(s, l.add, l.add.w / 2, DP(16), RGBA(0, 0, 0, 70));
    gfx_fill_circle(s, cx, cy, l.add.w * 0.5f, ui_pressed(l.add) ? color_mix(theme.accent, RGB(0, 0, 0), 40) : theme.accent);
    gfx_line(s, cx - DP(22), cy, cx + DP(22), cy, DP(6), theme.on_accent);
    gfx_line(s, cx, cy - DP(22), cx, cy + DP(22), DP(6), theme.on_accent);
}

static void event(const event_t *ev, rect_t c) {
    if (ed_open) {
        ed_layout_t l = ed_layout(c);
        rect_t tr = rect_make(l.title.x + DP(20), l.title.y + DP(4), l.title.w - DP(40), l.title.h - DP(8));
        if (ev->type == EV_POINTER_DOWN && !rect_contains(l.title, ev->x, ev->y) && ed_te.focused) te_focus(&ed_te, 0);
        if (ev->type == EV_POINTER_DOWN && rect_contains(l.title, ev->x, ev->y) && !ed_te.focused) te_focus(&ed_te, 1);
        int r = te_event(&ed_te, ev, tr);
        if (r & TE_SUBMIT) { te_focus(&ed_te, 0); return; }
        if (r & TE_USED) return;
        if (ui_tapped(ev, l.dprev)) ed_shift_day(-1);
        if (ui_tapped(ev, l.dnext)) ed_shift_day(1);
        if (ui_tapped(ev, l.allday)) ed.allday = !ed.allday;
        if (!ed.allday) {
            if (ui_tapped(ev, l.hup)) ed.h = (ed.h + 1) % 24;
            if (ui_tapped(ev, l.hdn)) ed.h = (ed.h + 23) % 24;
            if (ui_tapped(ev, l.mup)) ed.mi = (ed.mi + 5) / 5 * 5 % 60;
            if (ui_tapped(ev, l.mdn)) ed.mi = ((ed.mi + 4) / 5 * 5 + 55) % 60;
        }
        for (int i = 0; i < NREM; i++)
            if (ui_tapped(ev, l.rem[i])) ed.remind = i;
        for (int i = 0; i < NREP; i++)
            if (ui_tapped(ev, l.rep[i])) ed.repeat = i;
        for (int i = 0; i < 6; i++)
            if (ui_tapped(ev, rect_inset(l.col[i], -DP(8)))) ed.color = i;
        if (ui_tapped(ev, l.cancel)) { ed_open = 0; te_focus(&ed_te, 0); }
        if (ui_tapped(ev, l.save)) ed_commit();
        if (ed_index >= 0 && ui_tapped(ev, l.del)) {
            if (!confirm_del) confirm_del = 1;
            else {
                memmove(&evs[ed_index], &evs[ed_index + 1], sizeof(cevent_t) * (size_t)(nevs - ed_index - 1));
                nevs--;
                events_save();
                ed_open = 0;
                te_focus(&ed_te, 0);
            }
        }
        return;
    }
    cal_layout_t l = cal_layout(c);
    if (ui_tapped(ev, l.add)) { ed_begin(-1); return; }
    if (ui_tapped(ev, l.prev)) { go_month(-1); return; }
    if (ui_tapped(ev, l.next)) { go_month(1); return; }
    if (ui_tapped(ev, l.today_btn)) {
        int y, m, d;
        today(&y, &m, &d);
        int delta = (y * 12 + m) - (view_y * 12 + view_m);
        view_y = sel_y = y;
        view_m = sel_m = m;
        sel_d = d;
        list_sc.offset = 0;
        if (delta && ui_animations()) slide = delta > 0 ? 1 : -1;
        return;
    }
    rect_t gr = rect_make(c.x, l.grid.y, c.w, l.grid.h);
    /* oy panjarasini yon tomonga surish */
    if (ev->type == EV_POINTER_DOWN && rect_contains(gr, ev->x, ev->y)) { swipe_x0 = ev->x; swipe_y0 = ev->y; swiping = 0; }
    else if (ev->type == EV_POINTER_MOVE && swipe_x0 >= 0) {
        int dx = ev->x - swipe_x0;
        if (swiping || (abs(dx) > DP(24) && abs(dx) > abs(ev->y - swipe_y0))) { swiping = dx ? dx : 1; return; }
    } else if (ev->type == EV_POINTER_UP && swiping) {
        int dx = swiping;
        swiping = 0;
        swipe_x0 = -1;
        if (abs(dx) > c.w / 5) {
            go_month(dx < 0 ? 1 : -1);
            slide = (float)(dx < 0 ? c.w + dx : dx - c.w) / c.w;
            if (!ui_animations()) slide = 0;
        }
        return;
    }
    if (ev->type == EV_POINTER_UP) swipe_x0 = -1;
    for (int idx = 0; idx < 42; idx++) {
        if (!ui_tapped(ev, cell_rect(&l, idx))) continue;
        int first = grid_first_cell(view_y, view_m), dim = days_in_month(view_y, view_m), d = idx - first + 1;
        if (d < 1) { go_month(-1); sel_d = days_in_month(view_y, view_m) + d; }
        else if (d > dim) { go_month(1); sel_d = d - dim; }
        else sel_d = d;
        sel_y = view_y;
        sel_m = view_m;
        list_sc.offset = 0;
        return;
    }
    rect_t la = rect_make(l.list.x, l.list.y + DP(56), l.list.w, l.list.h - DP(56));
    scroll_event(&list_sc, ev, la);
    if (list_sc.moved) return;
    int ids[64], n = day_events(sel_y, sel_m, sel_d, ids, 64), off = holiday_on(sel_m, sel_d) != NULL;
    for (int k = 0; k < n; k++) {
        rect_t r = list_row(&l, k + off);
        if (r.y + r.h > la.y && r.y < la.y + la.h && ui_tapped(ev, rect_intersect(r, la))) {
            ed_begin(ids[k]);
            return;
        }
    }
}

static int wants_keyboard(void) { return ed_open && ed_te.focused; }

static int tick(void) {
    int r = bg();
    if (slide != 0) {
        slide *= 0.72f;
        if (fabsf(slide) < 0.01f) slide = 0;
        r = 1;
    }
    if (scroll_tick(&list_sc, list_content_h())) r = 1;
    if (ed_open && te_tick(&ed_te)) r = 1;
    static int last_day = -1;
    int y, m, d;
    today(&y, &m, &d);
    if (d != last_day) { last_day = d; r = 1; }
    return r;
}

const app_t app_calendar = {
    .id = "calendar", .title = "Kalendar",
    .c1 = RGB(255, 120, 110), .c2 = RGB(220, 60, 80),
    .icon = icon, .open = open_app, .draw = draw, .event = event, .tick = tick, .bg = bg,
    .wants_keyboard = wants_keyboard,
};
