/* Nur OS — qulf ekrani va PIN kod. Qarang: lock.h */
#define _GNU_SOURCE
#include "lock.h"

#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <time.h>
#include <unistd.h>

#include <mbedtls/md.h>
#include <mbedtls/pkcs5.h>

#include "../font.h"
#include "../prefs.h"
#include "../ui.h"

#define PBKDF2_ITER 20000
#define FAILS_FREE 5            /* shuncha xato urinishdan keyin kutish boshlanadi */

void (*lock_changed_hook)(const char *msg);

/* Saqlanadigan holat */
static int has_pin;
static unsigned char salt[16], hash[32];
static int fails;
static long long blocked_until;  /* time() bo'yicha */

/* Ekran holati */
enum { ST_NONE, ST_SWIPE, ST_PIN };
enum { SU_NONE, SU_VERIFY, SU_NEW, SU_CONFIRM };
static int stage;               /* ST_* — qulf ekrani */
static int setup_op, setup_step; /* sozlash oynasi (qulfdan mustaqil) */
static char entry[LOCK_PIN_MAX + 1];
static char first[LOCK_PIN_MAX + 1];
static const char *message;     /* xato yoki ko'rsatma */
static int message_err;
static double shake_t = -1, drag_y, settle_t = -1;
static int dragging;
static int SW, SH;              /* ekran o'lchami */

static double now_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

/* ---------- Saqlash ---------- */
static void conf_path(char *buf, int len) { data_path(buf, len, "system/lock.conf"); }

static void hex(char *out, const unsigned char *b, int n) {
    for (int i = 0; i < n; i++) sprintf(out + 2 * i, "%02x", b[i]);
}

static int unhex(const char *s, unsigned char *b, int n) {
    for (int i = 0; i < n; i++) {
        unsigned v;
        if (sscanf(s + 2 * i, "%2x", &v) != 1) return -1;
        b[i] = (unsigned char)v;
    }
    return s[2 * n] == 0 || s[2 * n] == ' ' || s[2 * n] == '\n' ? 0 : -1;
}

static void save(void) {
    char path[256], tmp[300], line[256], sh[33], hh[65];
    conf_path(path, sizeof(path));
    if (!has_pin && fails == 0) { unlink(path); return; }
    hex(sh, salt, 16);
    hex(hh, hash, 32);
    int n = snprintf(line, sizeof(line), "v1 %s %s %d %lld\n", has_pin ? sh : "-", has_pin ? hh : "-", fails, blocked_until);
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return;
    int ok = write(fd, line, (size_t)n) == n && fsync(fd) == 0;
    close(fd);
    if (ok) rename(tmp, path);
    else unlink(tmp);
}

void lock_init(int screen_w, int screen_h) {
    SW = screen_w; SH = screen_h;
    char path[256], line[256] = { 0 };
    conf_path(path, sizeof(path));
    has_pin = 0; fails = 0; blocked_until = 0;
    FILE *f = fopen(path, "re");
    if (!f) return;
    if (fgets(line, sizeof(line), f)) {
        char sh[80], hh[80];
        long long until = 0;
        int fl = 0;
        if (sscanf(line, "v1 %79s %79s %d %lld", sh, hh, &fl, &until) == 4) {
            if (strlen(sh) == 32 && strlen(hh) == 64 && unhex(sh, salt, 16) == 0 && unhex(hh, hash, 32) == 0) has_pin = 1;
            fails = fl < 0 ? 0 : fl;
            blocked_until = until;
        }
    }
    fclose(f);
}

int lock_has_pin(void) { return has_pin; }

static void derive(const char *pin, const unsigned char *s, unsigned char *out) {
    mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256, (const unsigned char *)pin, strlen(pin), s, 16, PBKDF2_ITER, 32, out);
}

static int check_pin(const char *pin) {
    if (!has_pin) return 1;
    unsigned char h[32];
    derive(pin, salt, h);
    unsigned diff = 0;
    for (int i = 0; i < 32; i++) diff |= (unsigned)(h[i] ^ hash[i]);
    return diff == 0;
}

int lock_set_pin(const char *pin) {
    size_t n = strlen(pin);
    if (n < LOCK_PIN_MIN || n > LOCK_PIN_MAX || strspn(pin, "0123456789") != n) return -1;
    if (getrandom(salt, sizeof(salt), 0) != (ssize_t)sizeof(salt)) return -1;
    derive(pin, salt, hash);
    has_pin = 1;
    fails = 0;
    blocked_until = 0;
    save();
    return 0;
}

static void clear_pin(void) {
    has_pin = 0;
    memset(hash, 0, sizeof(hash));
    fails = 0;
    blocked_until = 0;
    save();
}

/* Kutish kerakmi: qolgan soniyalar (0 — yo'q). */
static long blocked_left(void) {
    long long d = blocked_until - (long long)time(NULL);
    if (d > 3600) d = 3600; /* soat orqaga surilgan bo'lsa ham bir soatdan oshmaydi */
    return d > 0 ? (long)d : 0;
}

static void register_fail(void) {
    fails++;
    if (fails >= FAILS_FREE) {
        int k = fails - FAILS_FREE;
        long wait = 30L << (k > 7 ? 7 : k);
        if (wait > 3600) wait = 3600;
        blocked_until = (long long)time(NULL) + wait;
    }
    save();
}

/* ---------- Holat ---------- */
static void reset_entry(void) { memset(entry, 0, sizeof(entry)); }

void lock_engage(void) {
    if (stage != ST_NONE) return;
    stage = ST_SWIPE;
    drag_y = 0;
    dragging = 0;
    reset_entry();
    message = NULL;
    setup_op = 0; setup_step = SU_NONE; /* yarim qolgan sozlash bekor qilinadi */
}

int lock_active(void) { return stage != ST_NONE || setup_op != 0; }

void lock_setup(int op) {
    if (stage != ST_NONE) return;
    if (op == LOCK_OP_REMOVE && !has_pin) return;
    setup_op = op;
    setup_step = has_pin ? SU_VERIFY : SU_NEW;
    reset_entry();
    memset(first, 0, sizeof(first));
    message = NULL;
}

static void finish_setup(const char *msg) {
    setup_op = 0;
    setup_step = SU_NONE;
    reset_entry();
    memset(first, 0, sizeof(first));
    message = NULL;
    if (msg && lock_changed_hook) lock_changed_hook(msg);
}

static void unlock(void) {
    stage = ST_NONE;
    reset_entry();
    message = NULL;
    drag_y = 0;
}

static void error(const char *m) {
    message = m;
    message_err = 1;
    shake_t = now_s();
    reset_entry();
}

/* PIN kiritib bo'lindi (✓ yoki Enter). */
static void submit(void) {
    size_t n = strlen(entry);
    if (blocked_left()) return;
    if (stage == ST_PIN || setup_step == SU_VERIFY) {
        if (n == 0) return;
        if (!check_pin(entry)) {
            register_fail();
            error(blocked_left() ? NULL : "Notoʻgʻri PIN");
            return;
        }
        if (fails) { fails = 0; blocked_until = 0; save(); }
        if (stage == ST_PIN) { unlock(); return; }
        if (setup_op == LOCK_OP_REMOVE) {
            clear_pin();
            finish_setup("Ekran qulfi oʻchirildi");
            return;
        }
        setup_step = SU_NEW;
        reset_entry();
        message = NULL;
        return;
    }
    if (setup_step == SU_NEW) {
        if (n < LOCK_PIN_MIN) { error("Kamida 4 ta raqam"); return; }
        memcpy(first, entry, sizeof(first));
        setup_step = SU_CONFIRM;
        reset_entry();
        message = NULL;
        return;
    }
    if (setup_step == SU_CONFIRM) {
        if (strcmp(first, entry)) {
            setup_step = SU_NEW;
            memset(first, 0, sizeof(first));
            error("PIN'lar mos kelmadi — qaytadan");
            return;
        }
        int was = has_pin;
        if (lock_set_pin(entry) == 0) finish_setup(was ? "PIN oʻzgartirildi" : "Ekran qulfi yoqildi");
        else error("PIN saqlanmadi");
    }
}

static void type_digit(char d) {
    if (blocked_left()) return;
    size_t n = strlen(entry);
    if (n < LOCK_PIN_MAX) entry[n] = d;
    if (message && message_err) message = NULL;
}

static void backspace(void) {
    size_t n = strlen(entry);
    if (n) entry[n - 1] = 0;
}

static void cancel(void) {
    if (setup_op) { finish_setup(NULL); return; }
    stage = ST_SWIPE;
    reset_entry();
    message = NULL;
    drag_y = 0;
}

/* ---------- Joylashuv ---------- */

static rect_t key_rect(int i) { /* 0..11: 1-9, ⌫, 0, ✓ */
    int d = DP(148), gx = DP(56), gy = DP(30);
    int x0 = (SW - (3 * d + 2 * gx)) / 2, y0 = DP(540);
    return rect_make(x0 + (i % 3) * (d + gx), y0 + (i / 3) * (d + gy), d, d);
}

static rect_t cancel_rect(void) { return rect_make(SW / 2 - DP(160), SH - DP(170), DP(320), DP(80)); }

static const char *const key_label[12] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", "", "0", "" };

/* ---------- Chizish ---------- */
static void draw_padlock(surface_t *s, float cx, float y, float k, uint32_t c) {
    rect_t shackle = rect_make((int)(cx - 15 * k), (int)y, (int)(30 * k), (int)(44 * k));
    gfx_stroke_rrect(s, shackle, (int)(15 * k), (int)(5 * k), c);
    gfx_fill_rrect(s, rect_make((int)(cx - 24 * k), (int)(y + 20 * k), (int)(48 * k), (int)(36 * k)), (int)(9 * k), c);
}

static void draw_backspace(surface_t *s, rect_t r, uint32_t c) {
    float cx = r.x + r.w / 2.0f, cy = r.y + r.h / 2.0f, w = DP(22), lw = DP(3);
    float l = cx - w * 1.5f, rr = cx + w * 1.3f, t = cy - w, b = cy + w;
    gfx_line(s, l, cy, l + w, t, lw, c);
    gfx_line(s, l, cy, l + w, b, lw, c);
    gfx_line(s, l + w, t, rr, t, lw, c);
    gfx_line(s, l + w, b, rr, b, lw, c);
    gfx_line(s, rr, t, rr, b, lw, c);
    float xc = cx + w * 0.25f, d = w * 0.45f;
    gfx_line(s, xc - d, cy - d, xc + d, cy + d, lw, c);
    gfx_line(s, xc - d, cy + d, xc + d, cy - d, lw, c);
}

static void draw_check(surface_t *s, rect_t r, uint32_t c) {
    float cx = r.x + r.w / 2.0f, cy = r.y + r.h / 2.0f, u = DP(16);
    gfx_line(s, cx - 1.6f * u, cy, cx - 0.4f * u, cy + 1.2f * u, DP(5), c);
    gfx_line(s, cx - 0.4f * u, cy + 1.2f * u, cx + 1.8f * u, cy - 1.2f * u, DP(5), c);
}

static int draw_pin(surface_t *s) {
    uint32_t white = RGB(255, 255, 255);
    int busy = 0;
    const char *title = "PIN kodni kiriting";
    if (setup_op) {
        if (setup_step == SU_VERIFY) title = "Joriy PIN kodni kiriting";
        else if (setup_step == SU_NEW) title = "Yangi PIN kod (4–8 raqam)";
        else title = "PIN kodni qayta kiriting";
    }
    draw_padlock(s, SW / 2.0f, DP(170), ui_scale * 1.0f, WITH_ALPHA(white, 220));
    text_draw_in(s, FONT_MEDIUM, DP(36), rect_make(0, DP(250), SW, DP(60)), ALIGN_CENTER, white, title);

    char sub[96] = "";
    long left = blocked_left();
    if (left) {
        snprintf(sub, sizeof(sub), "Juda koʻp urinish. %ld soniyadan keyin", left);
        busy = 1; /* sanoq har soniya yangilanadi */
    } else if (message) {
        snprintf(sub, sizeof(sub), "%s", message);
    } else if (stage == ST_PIN && fails > 0) {
        snprintf(sub, sizeof(sub), "Notoʻgʻri urinishlar: %d", fails);
    }
    if (sub[0])
        text_draw_in(s, FONT_REGULAR, DP(26), rect_make(0, DP(316), SW, DP(44)), ALIGN_CENTER,
                     (message_err && message) || left ? RGB(255, 150, 150) : WITH_ALPHA(white, 200), sub);

    /* Nuqtalar (xato bo'lsa silkinadi) */
    float dx = 0;
    if (shake_t >= 0) {
        double t = now_s() - shake_t;
        if (t > 0.45) shake_t = -1;
        else { dx = (float)(sin(t * 50) * (0.45 - t) * DP(60)); busy = 1; }
    }
    int n = (int)strlen(entry), slots = n > LOCK_PIN_MIN ? n : LOCK_PIN_MIN;
    if (setup_op && setup_step != SU_VERIFY && slots < LOCK_PIN_MAX && n >= LOCK_PIN_MIN) slots = n;
    float gap = DP(44), x0 = SW / 2.0f - (slots - 1) * gap / 2 + dx;
    for (int i = 0; i < slots; i++) {
        float cx = x0 + i * gap, cy = DP(430);
        if (i < n) gfx_fill_circle(s, cx, cy, DP(12), white);
        else {
            gfx_fill_circle(s, cx, cy, DP(12), WITH_ALPHA(white, 200));
            gfx_fill_circle(s, cx, cy, DP(9.5f), RGBA(30, 30, 50, 255));
        }
    }

    for (int i = 0; i < 12; i++) {
        rect_t r = key_rect(i);
        int pressed = ui_pressed(r);
        float cx = r.x + r.w / 2.0f, cy = r.y + r.h / 2.0f;
        if (i == 9 || i == 11) {
            if (pressed) gfx_fill_circle(s, cx, cy, r.w / 2.0f, RGBA(255, 255, 255, 50));
            if (i == 9) draw_backspace(s, r, white);
            else draw_check(s, r, n ? white : WITH_ALPHA(white, 110));
            continue;
        }
        gfx_fill_circle(s, cx, cy, r.w / 2.0f, pressed ? RGBA(255, 255, 255, 110) : RGBA(255, 255, 255, 38));
        text_draw_in(s, FONT_LIGHT, DP(60), r, ALIGN_CENTER, white, key_label[i]);
    }
    rect_t c = cancel_rect();
    text_draw_in(s, FONT_MEDIUM, DP(28), c, ALIGN_CENTER, ui_pressed(c) ? WITH_ALPHA(white, 150) : white, "Bekor qilish");
    return busy;
}

lock_media_t lock_media;
void (*lock_media_cmd)(int cmd);
static int media_press;

static rect_t media_rect(void) { return rect_make(DP(40), DP(540), SW - DP(80), DP(180)); }

static int draw_swipe(surface_t *s, int status_h) {
    uint32_t white = RGB(255, 255, 255);
    int busy = 0;
    if (!dragging && settle_t >= 0) { /* qo'yib yuborilgandan keyin joyiga qaytish */
        drag_y *= 0.7;
        if (drag_y > -1) { drag_y = 0; settle_t = -1; }
        busy = 1;
    }
    int off = (int)drag_y;
    float fade = 1.0f + (float)drag_y / DP(500);
    if (fade < 0) fade = 0;
    uint32_t fg = WITH_ALPHA(white, (int)(255 * fade));

    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    char buf[64];
    draw_padlock(s, SW / 2.0f, DP(110) + off, ui_scale * 0.9f, WITH_ALPHA(white, (int)(220 * fade)));
    snprintf(buf, sizeof(buf), "%02d:%02d", tm.tm_hour, tm.tm_min);
    text_draw_in(s, FONT_LIGHT, DP(200), rect_make(0, DP(200) + off, SW, DP(240)), ALIGN_CENTER, fg, buf);
    snprintf(buf, sizeof(buf), "%s, %d-%s", uz_weekdays[tm.tm_wday], tm.tm_mday, uz_months[tm.tm_mon]);
    text_draw_in(s, FONT_MEDIUM, DP(32), rect_make(0, DP(440) + off, SW, DP(48)), ALIGN_CENTER, WITH_ALPHA(white, (int)(220 * fade)), buf);

    /* Hozir yangramoqda */
    if (lock_media.active && fade > 0.05f) {
        rect_t mr = media_rect();
        mr.y += off;
        ui_media_card(s, mr, lock_media.title, lock_media.artist[0] ? lock_media.artist : "Nomaʼlum ijrochi", lock_media.playing,
                      lock_media.permille, RGBA(255, 255, 255, (int)(46 * fade)), fg, WITH_ALPHA(white, (int)(190 * fade)));
    }

    /* Pastdagi ko'rsatma */
    float bounce = (float)(sin(now_s() * 3.0) * 0.5 + 0.5);
    int hy = SH - DP(190) + off;
    float ax = SW / 2.0f, ay = hy - DP(24) - bounce * DP(10);
    gfx_line(s, ax - DP(18), ay + DP(10), ax, ay - DP(6), DP(4), WITH_ALPHA(white, (int)(200 * fade)));
    gfx_line(s, ax, ay - DP(6), ax + DP(18), ay + DP(10), DP(4), WITH_ALPHA(white, (int)(200 * fade)));
    text_draw_in(s, FONT_MEDIUM, DP(27), rect_make(0, hy, SW, DP(44)), ALIGN_CENTER, WITH_ALPHA(white, (int)(220 * fade)),
                 "Ochish uchun yuqoriga suring");
    ui_status_bar(s, status_h, white);
    return busy | 1; /* strelka harakatlanadi */
}

int lock_draw(surface_t *s, const surface_t *wallpaper, int status_h) {
    if (!lock_active()) return 0;
    SW = s->w; SH = s->h;
    surface_copy(s, wallpaper);
    gfx_reset_clip(s);
    if (stage == ST_SWIPE) {
        gfx_fill_rect(s, rect_make(0, 0, SW, SH), RGBA(0, 0, 0, 40));
        return draw_swipe(s, status_h);
    }
    gfx_fill_rect(s, rect_make(0, 0, SW, SH), RGBA(0, 0, 0, 150));
    int busy = draw_pin(s);
    ui_status_bar(s, status_h, RGB(255, 255, 255));
    return busy;
}

/* ---------- Hodisalar ---------- */
static int key_digit(int k) {
    static const int map[10] = { KEY_0, KEY_1, KEY_2, KEY_3, KEY_4, KEY_5, KEY_6, KEY_7, KEY_8, KEY_9 };
    static const int kp[10] = { KEY_KP0, KEY_KP1, KEY_KP2, KEY_KP3, KEY_KP4, KEY_KP5, KEY_KP6, KEY_KP7, KEY_KP8, KEY_KP9 };
    for (int i = 0; i < 10; i++)
        if (k == map[i] || k == kp[i]) return '0' + i;
    return 0;
}

static void open_pin_or_unlock(void) {
    if (has_pin) { stage = ST_PIN; reset_entry(); message = NULL; }
    else unlock();
}

int lock_handle(const event_t *ev) {
    if (!lock_active()) return 0;
    if (stage == ST_SWIPE) {
        /* media tugmalari: qulfni ochmasdan */
        if (lock_media.active && ev->type == EV_POINTER_DOWN && ui_media_card_hit(media_rect(), ev->x, ev->y)) {
            media_press = 1;
            return 1;
        }
        if (media_press) {
            if (ev->type == EV_POINTER_UP) {
                media_press = 0;
                int cmd = ui_media_card_hit(media_rect(), ev->x, ev->y);
                if (cmd && ev->key != PTR_CANCEL && lock_media_cmd) lock_media_cmd(cmd);
            }
            return 1;
        }
        if (ev->type == EV_POINTER_DOWN) { dragging = 1; settle_t = -1; }
        else if (ev->type == EV_POINTER_MOVE && dragging) {
            drag_y = ev->y - ptr.start_y;
            if (drag_y > 0) drag_y = 0;
        } else if (ev->type == EV_POINTER_UP && dragging) {
            dragging = 0;
            double dy = ev->y - ptr.start_y;
            if (dy < -DP(120) && ev->key != PTR_CANCEL) { drag_y = 0; open_pin_or_unlock(); }
            else settle_t = now_s();
        } else if (ev->type == EV_KEY_PRESS && (ev->key == KEY_ENTER || ev->key == KEY_SPACE || ev->key == KEY_UP)) {
            open_pin_or_unlock();
        } else if (ev->type == EV_KEY_PRESS && has_pin && key_digit(ev->key)) {
            stage = ST_PIN;
            reset_entry();
            type_digit((char)key_digit(ev->key));
        }
        return 1;
    }
    /* PIN klaviaturasi */
    if (ev->type == EV_KEY_PRESS) {
        int d = key_digit(ev->key);
        if (d) type_digit((char)d);
        else if (ev->key == KEY_BACKSPACE) backspace();
        else if (ev->key == KEY_ENTER || ev->key == KEY_KPENTER) submit();
        else if (ev->key == KEY_ESC || ev->key == KEY_BACK || ev->key == KEY_HOMEPAGE) cancel();
        return 1;
    }
    if (ev->type == EV_TEXT) {
        for (const char *p = ev->text; *p; p++)
            if (*p >= '0' && *p <= '9') type_digit(*p);
        return 1;
    }
    if (ev->type != EV_POINTER_UP) return 1;
    for (int i = 0; i < 12; i++) {
        if (!ui_tapped(ev, key_rect(i))) continue;
        if (i == 9) backspace();
        else if (i == 11) submit();
        else type_digit(key_label[i][0]);
        return 1;
    }
    if (ui_tapped(ev, cancel_rect())) cancel();
    return 1;
}
