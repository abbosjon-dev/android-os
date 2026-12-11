/* Nur OS — matn tahrirlash maydoni. */
#include "textedit.h"

#include <linux/input-event-codes.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ui.h"

static double now_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

static int is_cont(char c) { return ((unsigned char)c & 0xC0) == 0x80; }
static int next_pos(const textedit_t *t, int p) {
    if (p >= t->len) return t->len;
    p++;
    while (p < t->len && is_cont(t->buf[p])) p++;
    return p;
}
static int prev_pos(const textedit_t *t, int p) {
    if (p <= 0) return 0;
    p--;
    while (p > 0 && is_cont(t->buf[p])) p--;
    return p;
}
static int sel_a(const textedit_t *t) { return t->cur < t->anchor ? t->cur : t->anchor; }
static int sel_b(const textedit_t *t) { return t->cur < t->anchor ? t->anchor : t->cur; }
static int has_sel(const textedit_t *t) { return t->cur != t->anchor; }
static int fsize(const textedit_t *t) { return t->size ? t->size : DP(32); }
static int lineh(const textedit_t *t) { return t->line_h ? t->line_h : (t->multiline ? DP(46) : (int)(fsize(t) * 1.2f)); }

void te_init(textedit_t *t, char *buf, int cap, int multiline) {
    int *ls = t->ls, *le = t->le, lcap = t->lcap;
    memset(t, 0, sizeof(*t));
    t->ls = ls; t->le = le; t->lcap = lcap;
    t->buf = buf;
    t->cap = cap;
    t->multiline = multiline;
    t->font = FONT_REGULAR;
    t->len = (int)strnlen(buf, (size_t)cap - 1);
    buf[t->len] = 0;
    t->cur = t->anchor = t->len;
    t->want_x = -1;
    t->ver = 1;
}

void te_free(textedit_t *t) {
    free(t->ls);
    free(t->le);
    t->ls = t->le = NULL;
    t->lcap = 0;
}

void te_set(textedit_t *t, const char *text) {
    int n = (int)strlen(text);
    if (n > t->cap - 1) n = t->cap - 1;
    while (n > 0 && n < (int)strlen(text) && is_cont(text[n])) n--;
    memmove(t->buf, text, (size_t)n);
    t->buf[n] = 0;
    t->len = n;
    t->cur = t->anchor = n;
    t->scroll = 0;
    t->menu = 0;
    t->ver++;
    t->keep_visible = 1;
}

void te_focus(textedit_t *t, int on) {
    t->focused = on;
    if (!on) { t->menu = 0; t->anchor = t->cur; t->pressing = 0; t->drag = 0; }
    t->blink_t = now_s();
}

void te_select_all(textedit_t *t) {
    t->anchor = 0;
    t->cur = t->len;
}

/* ---------- Ko'rinadigan matn (parolda — nuqtalar) ---------- */
static char *pw_buf;
static int pw_cap;

static int nchars(const char *s, int n) {
    int c = 0;
    for (int i = 0; i < n; i++)
        if (!is_cont(s[i])) c++;
    return c;
}

static const char *vis_text(const textedit_t *t) {
    if (!t->password) return t->buf;
    int n = nchars(t->buf, t->len);
    if (n * 3 + 1 > pw_cap) {
        pw_cap = n * 3 + 64;
        pw_buf = realloc(pw_buf, (size_t)pw_cap);
    }
    for (int i = 0; i < n; i++) memcpy(pw_buf + i * 3, "•", 3);
    pw_buf[n * 3] = 0;
    return pw_buf;
}
static int b2v(const textedit_t *t, int p) { return t->password ? nchars(t->buf, p) * 3 : p; }
static int v2b(const textedit_t *t, int v) {
    if (!t->password) return v;
    int want = v / 3, c = 0, i = 0;
    while (i < t->len && c < want) { i = next_pos(t, i); c++; }
    return i;
}
static int vis_len(const textedit_t *t) { return b2v(t, t->len); }

/* ---------- Qatorlarga bo'lish (ko'rinadigan matn ofsetlarida) ---------- */
static void add_line(textedit_t *t, int a, int b) {
    if (t->nlines >= t->lcap) {
        t->lcap = t->lcap ? t->lcap * 2 : 64;
        t->ls = realloc(t->ls, sizeof(int) * (size_t)t->lcap);
        t->le = realloc(t->le, sizeof(int) * (size_t)t->lcap);
    }
    t->ls[t->nlines] = a;
    t->le[t->nlines] = b;
    t->nlines++;
}

static void layout(textedit_t *t, int w) {
    if (t->lay_ver == t->ver && t->lay_w == w && t->ls) return;
    t->lay_ver = t->ver;
    t->lay_w = w;
    t->nlines = 0;
    const char *s = vis_text(t);
    int n = vis_len(t), size = fsize(t);
    if (!t->multiline) { add_line(t, 0, n); return; }
    int p = 0;
    for (;;) {
        int e = p;
        while (e < n && s[e] != '\n') e++;
        /* [p, e) — paragraf */
        int a = p;
        while (1) {
            if (text_width_n(t->font, size, s + a, e - a) <= w) { add_line(t, a, e); break; }
            int i = a, best = a, last_space = -1;
            while (i < e) {
                int j = i + 1;
                while (j < e && is_cont(s[j])) j++;
                if (text_width_n(t->font, size, s + a, j - a) > w) break;
                if (s[i] == ' ') last_space = i;
                best = j;
                i = j;
            }
            if (best == a) { best = a + 1; while (best < e && is_cont(s[best])) best++; }
            if (last_space > a) { add_line(t, a, last_space); a = last_space + 1; }
            else { add_line(t, a, best); a = best; }
        }
        if (e >= n) break;
        p = e + 1;
    }
}

static int line_of(const textedit_t *t, int v) {
    int l = 0;
    for (int i = 0; i < t->nlines; i++)
        if (t->ls[i] <= v) l = i;
    return l;
}

static int x_of(const textedit_t *t, int line, int v) {
    const char *s = vis_text(t);
    return text_width_n(t->font, fsize(t), s + t->ls[line], v - t->ls[line]);
}

/* Matn sohasining chap-yuqori nuqtasi (surishni hisobga olib). */
static void origin(const textedit_t *t, rect_t r, int *ox, int *oy) {
    if (t->multiline) { *ox = r.x; *oy = r.y - (int)t->scroll; }
    else { *ox = r.x - (int)t->scroll; *oy = r.y + (r.h - lineh(t)) / 2; }
}

/* Ekran nuqtasidagi baytli pozitsiya. */
static int hit(textedit_t *t, rect_t r, int x, int y) {
    layout(t, r.w);
    int ox, oy;
    origin(t, r, &ox, &oy);
    int line = (y - oy) / lineh(t);
    if (y < oy) line = 0;
    if (line >= t->nlines) line = t->nlines - 1;
    if (line < 0) line = 0;
    const char *s = vis_text(t);
    int a = t->ls[line], b = t->le[line], best = a, bestd = 1 << 30;
    for (int v = a; v <= b;) {
        int d = abs(ox + text_width_n(t->font, fsize(t), s + a, v - a) - x);
        if (d < bestd) { bestd = d; best = v; }
        if (v == b) break;
        v++;
        while (v < b && is_cont(s[v])) v++;
    }
    return v2b(t, best);
}

/* ---------- Tahrirlash ---------- */
static void changed(textedit_t *t) {
    t->ver++;
    t->menu = 0;
    t->keep_visible = 1;
    t->want_x = -1;
    t->blink_t = now_s();
}

static void delete_range(textedit_t *t, int a, int b) {
    if (b <= a) return;
    memmove(t->buf + a, t->buf + b, (size_t)(t->len - b + 1));
    t->len -= b - a;
    t->cur = t->anchor = a;
}

static void insert(textedit_t *t, const char *s, int n) {
    if (has_sel(t)) delete_range(t, sel_a(t), sel_b(t));
    if (n > t->cap - 1 - t->len) {
        n = t->cap - 1 - t->len;
        while (n > 0 && is_cont(s[n])) n--;
    }
    if (n <= 0) return;
    memmove(t->buf + t->cur + n, t->buf + t->cur, (size_t)(t->len - t->cur + 1));
    for (int i = 0; i < n; i++) t->buf[t->cur + i] = (!t->multiline && s[i] == '\n') ? ' ' : s[i];
    t->len += n;
    t->cur = t->anchor = t->cur + n;
}

static void copy_sel(textedit_t *t) {
    if (has_sel(t) && !t->password) ui_clip_set(t->buf + sel_a(t), sel_b(t) - sel_a(t));
}

static int paste(textedit_t *t) {
    if (ui_clip_request()) { /* bufer shu jarayonda */
        const char *c = ui_clip_text();
        if (!*c) return 0;
        insert(t, c, (int)strlen(c));
        changed(t);
        return 1;
    }
    return 0; /* EV_PASTE kutiladi */
}

static int word_char(char c) {
    unsigned char u = (unsigned char)c;
    return u >= 0x80 || (u >= '0' && u <= '9') || (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || u == '_' || u == '\'';
}

static void select_word(textedit_t *t, int p) {
    int a = p, b = p;
    while (a > 0 && word_char(t->buf[a - 1])) a--;
    while (b < t->len && word_char(t->buf[b])) b++;
    if (a == b && b < t->len) b = next_pos(t, b);
    t->anchor = a;
    t->cur = b;
}

/* ---------- Menyu ---------- */
enum { M_COPY = 1, M_CUT, M_PASTE, M_ALL };
typedef struct { int id; const char *label; rect_t r; } mitem_t;

static int menu_items(textedit_t *t, rect_t r, mitem_t *out) {
    int n = 0;
    if (has_sel(t) && !t->password) { out[n++].id = M_COPY; out[n++].id = M_CUT; }
    out[n++].id = M_PASTE;
    if (t->len && (sel_a(t) > 0 || sel_b(t) < t->len)) out[n++].id = M_ALL;
    static const char *names[] = { "", "Nusxa", "Kesish", "Qoʻyish", "Hammasi" };
    int fs = DP(26), pad = DP(24), total = 0;
    for (int i = 0; i < n; i++) {
        out[i].label = names[out[i].id];
        total += text_width(FONT_MEDIUM, fs, out[i].label) + 2 * pad;
    }
    layout(t, r.w);
    int ox, oy;
    origin(t, r, &ox, &oy);
    int v = b2v(t, sel_a(t)), line = line_of(t, v);
    int cx = ox + x_of(t, line, v), ly = oy + line * lineh(t);
    int h = DP(72), y = ly - h - DP(14);
    if (y < r.y - h - DP(20)) y = ly + lineh(t) + DP(30);
    int x = cx - total / 2;
    if (x + total > r.x + r.w) x = r.x + r.w - total;
    if (x < r.x) x = r.x;
    for (int i = 0; i < n; i++) {
        int w = text_width(FONT_MEDIUM, fs, out[i].label) + 2 * pad;
        out[i].r = rect_make(x, y, w, h);
        x += w;
    }
    return n;
}

static void menu_action(textedit_t *t, int id) {
    switch (id) {
    case M_COPY: copy_sel(t); t->anchor = t->cur; t->menu = 0; break;
    case M_CUT:
        copy_sel(t);
        delete_range(t, sel_a(t), sel_b(t));
        changed(t);
        break;
    case M_PASTE: paste(t); t->menu = 0; break;
    case M_ALL: te_select_all(t); t->menu = 1; break;
    }
}

/* Tutqichlar (belgilash chegaralari) markazlari. */
static void handle_pos(textedit_t *t, rect_t r, int p, int *hx, int *hy) {
    int ox, oy;
    origin(t, r, &ox, &oy);
    int v = b2v(t, p), line = line_of(t, v);
    *hx = ox + x_of(t, line, v);
    *hy = oy + (line + 1) * lineh(t) + DP(12);
}

/* ---------- Chizish ---------- */
void te_draw(surface_t *s, textedit_t *t, rect_t r) {
    t->rl = r;
    layout(t, r.w);
    int lh = lineh(t), size = fsize(t);
    /* Kursor ko'rinib tursin */
    if (t->keep_visible) {
        t->keep_visible = 0;
        int v = b2v(t, t->cur), line = line_of(t, v);
        if (t->multiline) {
            int cy = line * lh;
            if (cy < t->scroll) t->scroll = (float)cy;
            if (cy + lh > t->scroll + r.h) t->scroll = (float)(cy + lh - r.h);
        } else {
            int cx = x_of(t, 0, v);
            if (cx < t->scroll) t->scroll = (float)(cx - DP(40) > 0 ? cx - DP(40) : 0);
            if (cx > t->scroll + r.w - DP(6)) t->scroll = (float)(cx - r.w + DP(6));
        }
    }
    int content = t->multiline ? t->nlines * lh : text_width(t->font, size, vis_text(t)) + DP(8);
    int maxs = content - (t->multiline ? r.h : r.w);
    if (t->scroll > maxs) t->scroll = (float)(maxs > 0 ? maxs : 0);
    if (t->scroll < 0) t->scroll = 0;

    rect_t clip_save = s->clip;
    rect_t cl = rect_intersect(clip_save, r);
    gfx_set_clip(s, cl);
    int ox, oy;
    origin(t, r, &ox, &oy);
    const char *vt = vis_text(t);
    int va = b2v(t, sel_a(t)), vb = b2v(t, sel_b(t));
    uint32_t selc = RGBA((theme.accent >> 16) & 255, (theme.accent >> 8) & 255, theme.accent & 255, 70);
    int first = t->multiline ? (int)t->scroll / lh : 0;
    for (int i = first; i < t->nlines; i++) {
        int y = oy + i * lh;
        if (y > r.y + r.h) break;
        if (va != vb && t->focused) {
            int a = va > t->ls[i] ? va : t->ls[i];
            int b = vb < t->le[i] ? vb : t->le[i];
            int nl_sel = vb > t->le[i] && va <= t->le[i] && i + 1 < t->nlines; /* qator oxiri ham belgilangan */
            if (a < b || nl_sel) {
                int x0 = ox + x_of(t, i, a < b ? a : t->le[i]);
                int x1 = ox + x_of(t, i, a < b ? b : t->le[i]) + (nl_sel ? DP(10) : 0);
                gfx_fill_rect(s, rect_make(x0, y + DP(2), x1 - x0, lh - DP(4)), selc);
            }
        }
        int ty = y + (lh - (int)(size * 1.2f)) / 2;
        text_draw_n(s, t->font, size, ox, ty, theme.text, vt + t->ls[i], t->le[i] - t->ls[i]);
    }
    if (t->len == 0 && t->placeholder)
        text_draw(s, t->font, size, ox, oy + (lh - (int)(size * 1.2f)) / 2, theme.text2, t->placeholder);
    if (t->focused && !has_sel(t)) {
        double ph = now_s() - t->blink_t;
        if (ph < 0.6 || ((long)(ph / 0.5)) % 2 == 0) {
            int v = b2v(t, t->cur), line = line_of(t, v);
            int cx = ox + x_of(t, line, v);
            gfx_fill_rect(s, rect_make(cx, oy + line * lh + DP(5), DP(3), lh - DP(10)), theme.accent);
        }
    }
    gfx_set_clip(s, clip_save);
    /* Tutqichlar va menyu maydon chegarasidan chiqishi mumkin */
    if (t->focused && has_sel(t)) {
        int hx, hy;
        handle_pos(t, r, sel_a(t), &hx, &hy);
        if (hy - DP(12) <= r.y + r.h + DP(4) && hy >= r.y) gfx_fill_circle(s, hx, hy, DP(11), theme.accent);
        handle_pos(t, r, sel_b(t), &hx, &hy);
        if (hy - DP(12) <= r.y + r.h + DP(4) && hy >= r.y) gfx_fill_circle(s, hx, hy, DP(11), theme.accent);
    }
    if (t->focused && t->menu) {
        mitem_t it[4];
        int n = menu_items(t, r, it);
        if (n) {
            rect_t all = rect_make(it[0].r.x, it[0].r.y, it[n - 1].r.x + it[n - 1].r.w - it[0].r.x, it[0].r.h);
            gfx_fill_rrect(s, rect_make(all.x, all.y + DP(4), all.w, all.h), all.h / 2, RGBA(0, 0, 0, 60));
            gfx_fill_rrect(s, all, all.h / 2, RGB(44, 47, 58));
            for (int i = 0; i < n; i++) {
                if (t->menu_press == it[i].id && ui_pressed(it[i].r))
                    gfx_fill_rrect(s, rect_inset(it[i].r, DP(6)), DP(20), RGB(80, 84, 98));
                text_draw_in(s, FONT_MEDIUM, DP(26), it[i].r, ALIGN_CENTER, RGB(255, 255, 255), it[i].label);
            }
        }
    }
}

/* ---------- Hodisalar ---------- */
static int move_key(textedit_t *t, rect_t r, int key, int shift) {
    layout(t, r.w);
    int p = t->cur;
    if (!shift && has_sel(t) && (key == KEY_LEFT || key == KEY_RIGHT)) {
        p = key == KEY_LEFT ? sel_a(t) : sel_b(t);
    } else if (key == KEY_LEFT) p = prev_pos(t, p);
    else if (key == KEY_RIGHT) p = next_pos(t, p);
    else {
        int v = b2v(t, p), line = line_of(t, v);
        if (key == KEY_HOME) p = v2b(t, t->ls[line]);
        else if (key == KEY_END) p = v2b(t, t->le[line]);
        else if (key == KEY_UP || key == KEY_DOWN) {
            if (!t->multiline) p = key == KEY_UP ? 0 : t->len;
            else {
                int x = t->want_x >= 0 ? t->want_x : x_of(t, line, v);
                int nl = line + (key == KEY_UP ? -1 : 1);
                if (nl < 0) p = 0;
                else if (nl >= t->nlines) p = t->len;
                else {
                    int ox, oy;
                    origin(t, r, &ox, &oy);
                    p = hit(t, r, ox + x, oy + nl * lineh(t) + lineh(t) / 2);
                }
                t->want_x = x;
                t->cur = p;
                if (!shift) t->anchor = p;
                t->keep_visible = 1;
                t->blink_t = now_s();
                t->menu = 0;
                return 1;
            }
        } else return 0;
    }
    t->cur = p;
    if (!shift) t->anchor = p;
    t->want_x = -1;
    t->keep_visible = 1;
    t->blink_t = now_s();
    t->menu = 0;
    return 1;
}

int te_event(textedit_t *t, const event_t *ev, rect_t r) {
    t->rl = r;
    switch (ev->type) {
    case EV_TEXT:
        if (!t->focused) return 0;
        insert(t, ev->text, (int)strlen(ev->text));
        changed(t);
        return TE_USED | TE_CHANGED;
    case EV_PASTE: {
        if (!t->focused) return 0;
        const char *c = ui_clip_text();
        if (!*c) return TE_USED;
        insert(t, c, (int)strlen(c));
        changed(t);
        return TE_USED | TE_CHANGED;
    }
    case EV_KEY_PRESS: {
        if (!t->focused) return 0;
        int shift = ev->mods & MOD_SHIFT, ctrl = ev->mods & MOD_CTRL;
        if (ctrl) {
            if (ev->key == KEY_A) { te_select_all(t); return TE_USED; }
            if (ev->key == KEY_C) { copy_sel(t); return TE_USED; }
            if (ev->key == KEY_X) {
                if (!has_sel(t)) return TE_USED;
                copy_sel(t);
                delete_range(t, sel_a(t), sel_b(t));
                changed(t);
                return TE_USED | TE_CHANGED;
            }
            if (ev->key == KEY_V) return TE_USED | (paste(t) ? TE_CHANGED : 0);
        }
        switch (ev->key) {
        case KEY_BACKSPACE:
            if (has_sel(t)) delete_range(t, sel_a(t), sel_b(t));
            else if (t->cur > 0) delete_range(t, prev_pos(t, t->cur), t->cur);
            else return TE_USED;
            changed(t);
            return TE_USED | TE_CHANGED;
        case KEY_DELETE:
            if (has_sel(t)) delete_range(t, sel_a(t), sel_b(t));
            else if (t->cur < t->len) delete_range(t, t->cur, next_pos(t, t->cur));
            else return TE_USED;
            changed(t);
            return TE_USED | TE_CHANGED;
        case KEY_ENTER:
        case KEY_KPENTER:
            if (!t->multiline) return TE_USED | TE_SUBMIT;
            insert(t, "\n", 1);
            changed(t);
            return TE_USED | TE_CHANGED;
        case KEY_LEFT: case KEY_RIGHT: case KEY_UP: case KEY_DOWN: case KEY_HOME: case KEY_END:
            return move_key(t, r, ev->key, shift) ? TE_USED : 0;
        }
        return 0;
    }
    case EV_POINTER_DOWN: {
        if (t->focused && t->menu) {
            mitem_t it[4];
            int n = menu_items(t, r, it);
            for (int i = 0; i < n; i++)
                if (rect_contains(it[i].r, ev->x, ev->y)) { t->menu_press = it[i].id; return TE_USED; }
        }
        t->menu_press = 0;
        if (t->focused && has_sel(t)) {
            int hx, hy;
            for (int k = 0; k < 2; k++) {
                handle_pos(t, r, k ? sel_b(t) : sel_a(t), &hx, &hy);
                if (abs(ev->x - hx) < DP(40) && abs(ev->y - hy) < DP(40)) {
                    /* sudralayotgan uch — cur; qarama-qarshisi — anchor */
                    int other = k ? sel_a(t) : sel_b(t);
                    t->anchor = other;
                    t->cur = k ? sel_b(t) : sel_a(t);
                    if (t->cur == other) t->cur = k ? sel_b(t) : sel_a(t);
                    t->drag = 1;
                    t->menu = 0;
                    return TE_USED;
                }
            }
        }
        if (!rect_contains(r, ev->x, ev->y)) return 0;
        t->pressing = 1;
        t->moved = 0;
        t->long_done = 0;
        t->press_t = now_s();
        t->press_x = t->last_x = ev->x;
        t->press_y = t->last_y = ev->y;
        return TE_USED;
    }
    case EV_POINTER_MOVE:
        if (t->drag || (t->pressing && t->long_done)) {
            int ry = ev->y - (t->drag ? lineh(t) / 2 + DP(12) : 0);
            t->cur = hit(t, r, ev->x, ry);
            if (t->long_done && t->cur == t->anchor) t->cur = next_pos(t, t->anchor);
            return TE_USED;
        }
        if (!t->pressing) return 0;
        if (abs(ev->x - t->press_x) > DP(16) || abs(ev->y - t->press_y) > DP(16)) t->moved = 1;
        if (t->moved) {
            if (t->multiline) t->scroll -= (float)(ev->y - t->last_y);
            else t->scroll -= (float)(ev->x - t->last_x);
        }
        t->last_x = ev->x;
        t->last_y = ev->y;
        return TE_USED;
    case EV_POINTER_UP: {
        if (t->menu_press) {
            mitem_t it[4];
            int n = menu_items(t, r, it), id = t->menu_press;
            t->menu_press = 0;
            for (int i = 0; i < n; i++)
                if (it[i].id == id && rect_contains(it[i].r, ev->x, ev->y)) {
                    int before = t->ver;
                    menu_action(t, id);
                    return TE_USED | (t->ver != before ? TE_CHANGED : 0);
                }
            return TE_USED;
        }
        if (t->drag) { t->drag = 0; t->menu = 1; return TE_USED; }
        if (!t->pressing) return 0;
        t->pressing = 0;
        if (t->long_done) { t->menu = 1; return TE_USED; }
        if (t->moved) return TE_USED;
        int p = hit(t, r, ev->x, ev->y);
        if (t->focused && !has_sel(t) && p == t->cur) t->menu = !t->menu;
        else { t->cur = t->anchor = p; t->menu = 0; }
        if (!t->focused) te_focus(t, 1);
        t->blink_t = now_s();
        t->want_x = -1;
        return TE_USED;
    }
    default:
        return 0;
    }
}

int te_tick(textedit_t *t) {
    if (t->pressing && !t->moved && !t->long_done && now_s() - t->press_t > 0.5) {
        t->long_done = 1;
        if (!t->focused) te_focus(t, 1);
        select_word(t, hit(t, t->rl, t->press_x, t->press_y));
        t->menu = 1;
        return 1;
    }
    return t->focused;
}
