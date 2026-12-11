/* Nur OS — Eslatmalar: matnli yozuvlar, ilovaning shaxsiy papkasida (/data/app/notes/) saqlanadi. */
#include <dirent.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "../notify.h"
#include "../prefs.h"
#include "../ui.h"

#define MAX_NOTES 200
#define MAX_TEXT  8192

typedef struct {
    long id;
    time_t mtime;
    char *text;
} note_t;

static note_t notes[MAX_NOTES];
static int nnotes;
static int editing = -1;          /* tahrirlanayotgan eslatma indeksi; -2 — yangi */
static char buf[MAX_TEXT];
static int buf_len;
static scroll_t list_scroll;
static double opened_at;

/* ---------- Saqlash ---------- */
static void note_path(long id, char *out, int len) {
    char rel[64];
    snprintf(rel, sizeof(rel), "%ld.txt", id);
    app_data_path("notes", out, len, rel);
}

static char *read_all(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    char *t = malloc(MAX_TEXT);
    size_t n = t ? fread(t, 1, MAX_TEXT - 1, f) : 0;
    fclose(f);
    if (t) t[n] = 0;
    return t;
}

static int by_mtime(const void *a, const void *b) {
    const note_t *x = a, *y = b;
    return x->mtime < y->mtime ? 1 : (x->mtime > y->mtime ? -1 : 0);
}

static void load_notes(void) {
    for (int i = 0; i < nnotes; i++) free(notes[i].text);
    nnotes = 0;
    char dir[512];
    app_data_path("notes", dir, sizeof(dir), ".");
    dir[strlen(dir) - 2] = 0;
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) && nnotes < MAX_NOTES) {
        long id;
        char tail[8];
        if (sscanf(e->d_name, "%ld.%7s", &id, tail) != 2 || strcmp(tail, "txt")) continue;
        char path[600];
        snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
        struct stat st;
        if (stat(path, &st) < 0) continue;
        char *t = read_all(path);
        if (!t) continue;
        notes[nnotes].id = id;
        notes[nnotes].mtime = st.st_mtime;
        notes[nnotes].text = t;
        nnotes++;
    }
    closedir(d);
    qsort(notes, (size_t)nnotes, sizeof(note_t), by_mtime);
}

static int is_blank(const char *s) {
    for (; *s; s++)
        if (*s != ' ' && *s != '\n') return 0;
    return 1;
}

/* Tahrirlanayotgan matnni saqlaydi (bo'sh bo'lsa o'chiradi). */
static void save_current(void) {
    if (editing == -1) return;
    char path[600];
    if (editing >= 0) {
        note_path(notes[editing].id, path, sizeof(path));
        if (is_blank(buf)) {
            unlink(path);
        } else if (strcmp(buf, notes[editing].text) != 0) {
            write_file_atomic(path, buf, buf_len);
            notify_post("Eslatmalar", "Eslatma saqlandi");
        }
    } else if (!is_blank(buf)) {
        note_path((long)time(NULL), path, sizeof(path));
        if (access(path, F_OK) == 0) { /* shu soniyada boshqasi bor */
            char rel[64];
            snprintf(rel, sizeof(rel), "%ld.txt", (long)time(NULL) * 10 + rand() % 10);
            app_data_path("notes", path, sizeof(path), rel);
        }
        if (write_file_atomic(path, buf, buf_len) == 0) notify_post("Eslatmalar", "Yangi eslatma saqlandi");
        else notify_post("Eslatmalar", "Xato: eslatma saqlanmadi");
    }
    sync();
    editing = -1;
    load_notes();
}

static void start_edit(int idx) {
    editing = idx;
    if (idx >= 0) snprintf(buf, sizeof(buf), "%s", notes[idx].text);
    else buf[0] = 0;
    buf_len = (int)strlen(buf);
    opened_at = 0;
}

static void delete_current(void) {
    if (editing >= 0) {
        char path[600];
        note_path(notes[editing].id, path, sizeof(path));
        unlink(path);
        sync();
        notify_post("Eslatmalar", "Eslatma o'chirildi");
    }
    editing = -1;
    load_notes();
}

/* ---------- Ilova ---------- */
static void icon(surface_t *s, rect_t r) {
    rect_t page = rect_make(r.x + r.w * 26 / 100, r.y + r.h * 20 / 100, r.w * 48 / 100, r.h * 60 / 100);
    gfx_fill_rrect(s, page, r.w / 14, RGB(255, 255, 255));
    for (int i = 0; i < 3; i++)
        gfx_fill_rrect(s, rect_make(page.x + page.w / 6, page.y + page.h * (28 + i * 20) / 100, page.w * (i == 2 ? 45 : 66) / 100,
                                    r.h * 4 / 100), r.h / 50, RGB(235, 180, 40));
}

static void open_app(void) {
    editing = -1;
    memset(&list_scroll, 0, sizeof(list_scroll));
    load_notes();
}

static void close_app(void) { save_current(); }

static int wants_keyboard(void) { return editing != -1; }

static rect_t add_button(rect_t c) { return rect_make(c.x + c.w - DP(32) - DP(84), c.y + DP(22), DP(84), DP(84)); }
static rect_t back_button(rect_t c) { return rect_make(c.x + DP(12), c.y + DP(8), DP(260), DP(80)); }
static rect_t del_button(rect_t c) { return rect_make(c.x + c.w - DP(212), c.y + DP(8), DP(200), DP(80)); }
static rect_t list_area(rect_t c) { return rect_make(c.x, c.y + DP(124), c.w, c.h - DP(124)); }
static int card_h(void) { return DP(170); }

static void format_when(time_t t, char *out, int len) {
    struct tm tm;
    localtime_r(&t, &tm);
    snprintf(out, (size_t)len, "%d-%s, %02d:%02d", tm.tm_mday, uz_months[tm.tm_mon], tm.tm_hour, tm.tm_min);
}

static void draw_list(surface_t *s, rect_t c) {
    text_draw(s, FONT_SEMIBOLD, DP(52), c.x + DP(32), c.y + DP(24), theme.text, "Eslatmalar");
    rect_t add = add_button(c);
    uint32_t addc = ui_pressed(add) ? color_mix(theme.accent, RGB(0, 0, 0), 40) : theme.accent;
    gfx_fill_circle(s, add.x + add.w / 2.0f, add.y + add.h / 2.0f, add.w / 2.0f, addc);
    float cx = add.x + add.w / 2.0f, cy = add.y + add.h / 2.0f;
    gfx_line(s, cx - DP(16), cy, cx + DP(16), cy, DP(6), RGB(255, 255, 255));
    gfx_line(s, cx, cy - DP(16), cx, cy + DP(16), DP(6), RGB(255, 255, 255));

    rect_t area = list_area(c);
    if (nnotes == 0) {
        text_draw_in(s, FONT_MEDIUM, DP(32), rect_make(c.x, area.y + DP(240), c.w, DP(50)), ALIGN_CENTER, theme.text,
                     "Hali eslatma yoʻq");
        text_draw_in(s, FONT_REGULAR, DP(26), rect_make(c.x, area.y + DP(300), c.w, DP(40)), ALIGN_CENTER, theme.text2,
                     "Yangi eslatma uchun + tugmasini bosing");
        return;
    }
    gfx_set_clip(s, area);
    int y = area.y - (int)list_scroll.offset;
    char when[48];
    for (int i = 0; i < nnotes; i++, y += card_h() + DP(18)) {
        rect_t card = rect_make(c.x + DP(24), y, c.w - DP(48), card_h());
        if (card.y + card.h < area.y || card.y > area.y + area.h) continue;
        uint32_t bg = ui_pressed(card) && !list_scroll.moved ? theme.surface2 : theme.surface;
        gfx_fill_rrect(s, card, DP(28), bg);
        /* Birinchi qator — sarlavha, qolgani — qisqa ko'rinish */
        const char *t = notes[i].text;
        const char *nl = strchr(t, '\n');
        char title[96];
        int tl = nl ? (int)(nl - t) : (int)strlen(t);
        if (tl > (int)sizeof(title) - 1) tl = sizeof(title) - 1;
        memcpy(title, t, (size_t)tl);
        title[tl] = 0;
        rect_t inner = rect_make(card.x + DP(28), card.y + DP(20), card.w - DP(56), card.h);
        text_wrap(s, FONT_SEMIBOLD, DP(30), inner, DP(40), theme.text, title, 1, NULL, NULL);
        if (nl) text_wrap(s, FONT_REGULAR, DP(25), rect_make(inner.x, card.y + DP(66), inner.w, 0), DP(34),
                          theme.text2, nl + 1, 1, NULL, NULL);
        format_when(notes[i].mtime, when, sizeof(when));
        text_draw(s, FONT_REGULAR, DP(22), inner.x, card.y + card.h - DP(50), theme.text2, when);
    }
    gfx_reset_clip(s);
}

static void draw_editor(surface_t *s, rect_t c) {
    rect_t back = back_button(c), del = del_button(c);
    if (ui_pressed(back)) gfx_fill_rrect(s, back, DP(20), theme.surface2);
    text_draw_in(s, FONT_MEDIUM, DP(30), rect_inset(back, DP(16)), ALIGN_LEFT, theme.accent, "‹ Eslatmalar");
    if (editing >= 0) {
        if (ui_pressed(del)) gfx_fill_rrect(s, del, DP(20), theme.surface2);
        text_draw_in(s, FONT_MEDIUM, DP(28), rect_inset(del, DP(16)), ALIGN_RIGHT, theme.danger, "Oʻchirish");
    }
    rect_t area = rect_make(c.x + DP(32), c.y + DP(110), c.w - DP(64), c.h - DP(130));
    int line_h = DP(46), size = DP(32);
    int total = text_wrap(NULL, FONT_REGULAR, size, area, line_h, 0, buf, 0, NULL, NULL);
    int off = total > area.h ? total - area.h + line_h / 2 : 0;
    gfx_set_clip(s, area);
    rect_t txt = rect_make(area.x, area.y - off, area.w, area.h);
    int ex, ey;
    text_wrap(s, FONT_REGULAR, size, txt, line_h, theme.text, buf, 0, &ex, &ey);
    if (buf_len == 0)
        text_draw(s, FONT_REGULAR, size, area.x, area.y, theme.text2, "Yozishni boshlang...");
    /* Miltillovchi kursor */
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    if ((ts.tv_nsec / 500000000L) % 2 == 0 || ts.tv_sec - (long)opened_at < 1)
        gfx_fill_rect(s, rect_make(buf_len ? ex + DP(2) : area.x, ey + DP(6), DP(3), line_h - DP(10)), theme.accent);
    gfx_reset_clip(s);
}

static void draw(surface_t *s, rect_t c) {
    gfx_fill_rect(s, c, theme.bg);
    if (editing == -1) draw_list(s, c);
    else draw_editor(s, c);
}

static void backspace(void) {
    if (buf_len == 0) return;
    buf_len--;
    while (buf_len > 0 && ((unsigned char)buf[buf_len] & 0xC0) == 0x80) buf_len--;
    buf[buf_len] = 0;
}

static void append(const char *t) {
    int n = (int)strlen(t);
    if (buf_len + n >= MAX_TEXT - 1) return;
    memcpy(buf + buf_len, t, (size_t)n + 1);
    buf_len += n;
}

static void event(const event_t *ev, rect_t c) {
    if (editing != -1) {
        if (ev->type == EV_TEXT) append(ev->text);
        else if (ev->type == EV_KEY_PRESS && ev->key == KEY_BACKSPACE) backspace();
        else if (ev->type == EV_KEY_PRESS && (ev->key == KEY_ENTER || ev->key == KEY_KPENTER)) append("\n");
        else if (ui_tapped(ev, back_button(c))) save_current();
        else if (editing >= 0 && ui_tapped(ev, del_button(c))) delete_current();
        return;
    }
    if (ui_tapped(ev, add_button(c))) { start_edit(-2); return; }
    rect_t area = list_area(c);
    scroll_event(&list_scroll, ev, area);
    if (ev->type == EV_POINTER_UP && !list_scroll.moved && rect_contains(area, ev->x, ev->y)) {
        int y = ev->y - area.y + (int)list_scroll.offset;
        int idx = y / (card_h() + DP(18));
        if (idx >= 0 && idx < nnotes && y % (card_h() + DP(18)) < card_h()) start_edit(idx);
    }
}

static int tick(void) {
    if (editing != -1) return 1; /* kursor miltillashi */
    return scroll_tick(&list_scroll, nnotes * (card_h() + DP(18)));
}

const app_t app_notes = {
    .id = "notes", .title = "Eslatmalar",
    .c1 = RGB(255, 214, 90), .c2 = RGB(245, 170, 30),
    .icon = icon, .open = open_app, .close = close_app, .draw = draw, .event = event, .tick = tick,
    .wants_keyboard = wants_keyboard,
};

/* Test uchun: eslatmani dasturiy ochish (snapshot rejimi). */
void notes_debug_edit(const char *text) {
    start_edit(-2);
    snprintf(buf, sizeof(buf), "%s", text);
    buf_len = (int)strlen(buf);
}
