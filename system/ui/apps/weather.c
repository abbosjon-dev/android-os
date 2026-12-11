/* Nur OS — Ob-havo (wttr.in, oddiy HTTP orqali). */
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../net.h"
#include "../prefs.h"
#include "../ui.h"

typedef struct { const char *name, *query; } city_t;
static const city_t cities[] = {
    { "Toshkent", "Tashkent" }, { "Samarqand", "Samarkand" }, { "Buxoro", "Bukhara" },
    { "Andijon", "Andijan" },   { "Namangan", "Namangan" },   { "Fargʻona", "Fergana" },
    { "Nukus", "Nukus" },       { "Qarshi", "Qarshi" },
};
#define NCITIES ((int)(sizeof(cities) / sizeof(cities[0])))

typedef enum { W_UNKNOWN, W_CLEAR, W_PARTLY, W_CLOUDY, W_FOG, W_RAIN, W_SNOW, W_STORM } wkind_t;

static fetch_t req;
static int city;
static char temp[16], cond_en[64], humidity[16], wind[32], err[160];
static wkind_t kind;
static time_t updated;
static int has_data;

/* ---------- Tarjima va ikonka ---------- */
static int has(const char *hay, const char *needle) {
    char a[64], b[32];
    int i;
    for (i = 0; hay[i] && i < 63; i++) a[i] = (char)tolower((unsigned char)hay[i]);
    a[i] = 0;
    for (i = 0; needle[i] && i < 31; i++) b[i] = (char)tolower((unsigned char)needle[i]);
    b[i] = 0;
    return strstr(a, b) != NULL;
}

static const char *translate(const char *c, wkind_t *k) {
    if (has(c, "thunder")) { *k = W_STORM; return "Momaqaldiroq"; }
    if (has(c, "blizzard")) { *k = W_SNOW; return "Boʻron"; }
    if (has(c, "sleet")) { *k = W_SNOW; return "Qor aralash yomgʻir"; }
    if (has(c, "snow")) { *k = W_SNOW; return has(c, "light") ? "Yengil qor" : "Qor"; }
    if (has(c, "drizzle")) { *k = W_RAIN; return "Mayda yomgʻir"; }
    if (has(c, "nearby")) { *k = W_RAIN; return "Atrofda yomgʻir"; }
    if (has(c, "rain") || has(c, "shower")) {
        *k = W_RAIN;
        return has(c, "light") ? "Yengil yomgʻir" : (has(c, "heavy") ? "Kuchli yomgʻir" : "Yomgʻir");
    }
    if (has(c, "fog") || has(c, "mist") || has(c, "haze")) { *k = W_FOG; return "Tuman"; }
    if (has(c, "partly")) { *k = W_PARTLY; return "Qisman bulutli"; }
    if (has(c, "overcast")) { *k = W_CLOUDY; return "Qalin bulutli"; }
    if (has(c, "cloud")) { *k = W_CLOUDY; return "Bulutli"; }
    if (has(c, "sunny") || has(c, "clear")) { *k = W_CLEAR; return "Ochiq havo"; }
    *k = W_UNKNOWN;
    return c;
}

static void draw_sun(surface_t *s, float cx, float cy, float R) {
    for (int i = 0; i < 8; i++) {
        float a = i * (float)M_PI / 4.0f;
        gfx_line(s, cx + cosf(a) * R * 1.4f, cy + sinf(a) * R * 1.4f, cx + cosf(a) * R * 1.85f, cy + sinf(a) * R * 1.85f,
                 R * 0.28f, RGB(255, 200, 60));
    }
    gfx_fill_circle(s, cx, cy, R, RGB(255, 196, 50));
}

static void draw_cloud(surface_t *s, float cx, float cy, float R, uint32_t c) {
    gfx_fill_circle(s, cx - R * 0.9f, cy + R * 0.25f, R * 0.7f, c);
    gfx_fill_circle(s, cx + R * 0.9f, cy + R * 0.3f, R * 0.65f, c);
    gfx_fill_circle(s, cx, cy - R * 0.15f, R, c);
    gfx_fill_rrect(s, rect_make((int)(cx - R * 0.9f), (int)(cy + R * 0.2f), (int)(R * 1.8f), (int)(R * 0.75f)), 0, c);
}

static void draw_weather_icon(surface_t *s, wkind_t k, float cx, float cy, float R) {
    uint32_t cloud = RGB(235, 240, 250), dark = RGB(170, 180, 200);
    switch (k) {
    case W_CLEAR: draw_sun(s, cx, cy, R * 0.75f); break;
    case W_PARTLY:
        draw_sun(s, cx + R * 0.45f, cy - R * 0.4f, R * 0.5f);
        draw_cloud(s, cx - R * 0.15f, cy + R * 0.2f, R * 0.62f, cloud);
        break;
    case W_FOG:
        for (int i = 0; i < 4; i++)
            gfx_line(s, cx - R * (i % 2 ? 0.7f : 0.9f), cy - R * 0.45f + i * R * 0.32f, cx + R * (i % 2 ? 0.9f : 0.7f),
                     cy - R * 0.45f + i * R * 0.32f, R * 0.14f, cloud);
        break;
    case W_RAIN:
    case W_STORM:
    case W_SNOW:
        draw_cloud(s, cx, cy - R * 0.25f, R * 0.62f, k == W_STORM ? dark : cloud);
        for (int i = -1; i <= 1; i++) {
            float x = cx + i * R * 0.45f, y = cy + R * 0.55f;
            if (k == W_SNOW) gfx_fill_circle(s, x, y + R * 0.1f, R * 0.1f, RGB(255, 255, 255));
            else gfx_line(s, x + R * 0.08f, y, x - R * 0.08f, y + R * 0.3f, R * 0.09f, RGB(120, 180, 255));
        }
        if (k == W_STORM)
            gfx_line(s, cx + R * 0.1f, cy + R * 0.2f, cx - R * 0.1f, cy + R * 0.75f, R * 0.1f, RGB(255, 210, 60));
        break;
    default:
        draw_cloud(s, cx, cy, R * 0.62f, cloud);
        break;
    }
}

/* ---------- Ma'lumot ---------- */
static void base_url(char *out, int len) {
    /* Sinov uchun boshqa serverni /data/system/weather_url faylida ko'rsatish mumkin. */
    char path[512];
    data_path(path, sizeof(path), "system/weather_url");
    FILE *f = fopen(path, "r");
    if (f && fgets(out, len, f)) {
        out[strcspn(out, "\r\n")] = 0;
        fclose(f);
        return;
    }
    if (f) fclose(f);
    snprintf(out, (size_t)len, "https://wttr.in");
}

static void parse(const char *body) {
    char tmp[256];
    snprintf(tmp, sizeof(tmp), "%.255s", body);
    char *f[5] = { 0 };
    int n = 0;
    for (char *p = strtok(tmp, "|\n"); p && n < 5; p = strtok(NULL, "|\n")) f[n++] = p;
    if (n < 4) { snprintf(err, sizeof(err), "Javobni tushunib bo'lmadi"); return; }
    snprintf(temp, sizeof(temp), "%s", f[0][0] == '+' ? f[0] + 1 : f[0]);
    snprintf(cond_en, sizeof(cond_en), "%s", f[1]);
    snprintf(humidity, sizeof(humidity), "%s", f[2]);
    /* "↖4km/h" -> "4 km/soat" */
    const char *w = f[3];
    while (*w && !isdigit((unsigned char)*w)) w++;
    snprintf(wind, sizeof(wind), "%d km/soat", atoi(w));
    translate(cond_en, &kind);
    has_data = 1;
    err[0] = 0;
    updated = time(NULL);
}

static void request(void) {
    char base[200], url[256];
    base_url(base, sizeof(base));
    snprintf(url, sizeof(url), "%s/%s?format=%%t|%%C|%%h|%%w&m", base, cities[city].query);
    fetch_start(&req, url);
}

/* ---------- Ilova ---------- */
static void icon(surface_t *s, rect_t r) {
    draw_sun(s, r.x + r.w * 0.6f, r.y + r.h * 0.38f, r.w * 0.14f);
    draw_cloud(s, r.x + r.w * 0.44f, r.y + r.h * 0.58f, r.w * 0.17f, RGB(255, 255, 255));
}

static void open_app(void) {
    city = prefs_get_int("weather_city", 0);
    if (city < 0 || city >= NCITIES) city = 0;
    if (!has_data || time(NULL) - updated > 600) request();
}

static rect_t chip_rect(rect_t c, int i) {
    int cols = 4, gap = DP(12), w = (c.w - DP(48) - (cols - 1) * gap) / cols;
    int y = c.y + c.h - DP(250) + (i / cols) * (DP(72) + gap);
    return rect_make(c.x + DP(24) + (i % cols) * (w + gap), y, w, DP(72));
}

static rect_t refresh_rect(rect_t c) { return rect_make(c.x + c.w - DP(32) - DP(84), c.y + DP(22), DP(84), DP(84)); }

static void draw(surface_t *s, rect_t c) {
    /* Fon: osmon gradienti */
    uint32_t top = theme.dark ? RGB(20, 34, 70) : RGB(70, 140, 235);
    uint32_t bot = theme.dark ? RGB(10, 14, 30) : RGB(150, 200, 250);
    if (kind == W_RAIN || kind == W_STORM || kind == W_FOG || kind == W_CLOUDY) {
        top = theme.dark ? RGB(30, 36, 50) : RGB(100, 120, 150);
        bot = theme.dark ? RGB(14, 16, 24) : RGB(170, 185, 205);
    }
    gfx_vgradient(s, c, top, bot);
    uint32_t white = RGB(255, 255, 255);
    text_draw(s, FONT_SEMIBOLD, DP(52), c.x + DP(32), c.y + DP(24), white, "Ob-havo");

    rect_t rf = refresh_rect(c);
    gfx_fill_circle(s, rf.x + rf.w / 2.0f, rf.y + rf.h / 2.0f, rf.w / 2.0f, RGBA(255, 255, 255, ui_pressed(rf) ? 90 : 50));
    /* Yangilash belgisi: 290° yoy va uchidagi o'q */
    float cx = rf.x + rf.w / 2.0f, cy = rf.y + rf.h / 2.0f, R = DP(17);
    const float A0 = 0.2f * (float)M_PI, A1 = 1.8f * (float)M_PI;
    for (int i = 0; i < 24; i++) {
        float a0 = A0 + (A1 - A0) * i / 24, a1 = A0 + (A1 - A0) * (i + 1) / 24;
        gfx_line(s, cx + cosf(a0) * R, cy + sinf(a0) * R, cx + cosf(a1) * R, cy + sinf(a1) * R, DP(4.5f), white);
    }
    float px = cx + cosf(A1) * R, py = cy + sinf(A1) * R;
    float tx = -sinf(A1), ty = cosf(A1), nx = cosf(A1), ny = sinf(A1), L = DP(9);
    float hx = px + tx * DP(3), hy = py + ty * DP(3);
    gfx_line(s, hx, hy, hx - tx * L + nx * L, hy - ty * L + ny * L, DP(4.5f), white);
    gfx_line(s, hx, hy, hx - tx * L - nx * L, hy - ty * L - ny * L, DP(4.5f), white);

    text_draw_in(s, FONT_MEDIUM, DP(40), rect_make(c.x, c.y + DP(150), c.w, DP(60)), ALIGN_CENTER, white, cities[city].name);
    if (has_data) {
        wkind_t k;
        const char *uz = translate(cond_en, &k);
        draw_weather_icon(s, kind, c.x + c.w / 2.0f, c.y + DP(330), DP(110));
        text_draw_in(s, FONT_LIGHT, DP(150), rect_make(c.x, c.y + DP(440), c.w, DP(190)), ALIGN_CENTER, white, temp);
        text_draw_in(s, FONT_MEDIUM, DP(34), rect_make(c.x, c.y + DP(630), c.w, DP(50)), ALIGN_CENTER, white, uz);

        rect_t card = rect_make(c.x + DP(24), c.y + DP(720), c.w - DP(48), DP(150));
        gfx_fill_rrect(s, card, DP(28), RGBA(255, 255, 255, 40));
        const char *lab[3] = { "Namlik", "Shamol", "Yangilangan" };
        char upd[16];
        struct tm tm;
        localtime_r(&updated, &tm);
        snprintf(upd, sizeof(upd), "%02d:%02d", tm.tm_hour, tm.tm_min);
        const char *val[3] = { humidity, wind, upd };
        for (int i = 0; i < 3; i++) {
            rect_t col = rect_make(card.x + i * card.w / 3, card.y, card.w / 3, card.h);
            text_draw_in(s, FONT_REGULAR, DP(23), rect_make(col.x, col.y + DP(28), col.w, DP(34)), ALIGN_CENTER,
                         RGBA(255, 255, 255, 200), lab[i]);
            text_draw_in(s, FONT_SEMIBOLD, DP(30), rect_make(col.x, col.y + DP(76), col.w, DP(44)), ALIGN_CENTER, white, val[i]);
        }
    } else {
        text_draw_in(s, FONT_REGULAR, DP(30), rect_make(c.x, c.y + DP(400), c.w, DP(50)), ALIGN_CENTER, white,
                     req.busy ? "Yuklanmoqda..." : "Maʼlumot yoʻq");
    }
    if (err[0])
        text_wrap(s, FONT_REGULAR, DP(24), rect_make(c.x + DP(40), c.y + DP(890), c.w - DP(80), DP(80)), DP(34),
                  RGBA(255, 255, 255, 220), err, 2, NULL, NULL);
    else if (req.busy && has_data)
        text_draw_in(s, FONT_REGULAR, DP(24), rect_make(c.x, c.y + DP(890), c.w, DP(40)), ALIGN_CENTER,
                     RGBA(255, 255, 255, 220), "Yangilanmoqda...");

    for (int i = 0; i < NCITIES; i++) {
        rect_t r = chip_rect(c, i);
        uint32_t bg = i == city ? RGB(255, 255, 255) : RGBA(255, 255, 255, ui_pressed(r) ? 80 : 45);
        gfx_fill_rrect(s, r, r.h / 2, bg);
        text_draw_in(s, FONT_MEDIUM, DP(24), r, ALIGN_CENTER, i == city ? top : white, cities[i].name);
    }
}

static void event(const event_t *ev, rect_t c) {
    if (ui_tapped(ev, refresh_rect(c))) request();
    for (int i = 0; i < NCITIES; i++)
        if (ui_tapped(ev, chip_rect(c, i)) && i != city) {
            city = i;
            ui_set_pref("weather_city", city);
            has_data = 0;
            err[0] = 0;
            request();
        }
}

static int tick(void) {
    if (fetch_poll(&req)) {
        if (req.status == 200) parse(req.body);
        else if (req.status > 0) snprintf(err, sizeof(err), "Server xatosi: HTTP %d", req.status);
        else snprintf(err, sizeof(err), "Internetga ulanib boʻlmadi: %s", req.err);
        return 1;
    }
    return req.busy;
}

const app_t app_weather = {
    .id = "weather", .title = "Ob-havo",
    .c1 = RGB(90, 170, 255), .c2 = RGB(40, 110, 230),
    .icon = icon, .open = open_app, .draw = draw, .event = event, .tick = tick,
    .perms = PERM_INTERNET,
};
