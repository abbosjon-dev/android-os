/* Nur OS — ekran klaviaturasi. */
#include "keyboard.h"

/* Jadvallarda qisqa yozuv { "q" } — qolgan maydonlar 0 (K_CHAR, kenglik 1). */
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"

#include <linux/input-event-codes.h>
#include <stdio.h>
#include <string.h>

#include "prefs.h"
#include "ui.h"

typedef enum { K_CHAR, K_SHIFT, K_BACK, K_LAYER, K_SPACE, K_ENTER, K_LANG, K_LEFT, K_RIGHT } kind_t;

typedef struct {
    const char *label;   /* ko'rinishi (kichik harfda) */
    kind_t kind;
    float weight;        /* nisbiy kenglik */
} key_t_;

#define ROWS 4
#define MAXK 12

static const key_t_ letters[ROWS][MAXK] = {
    { { "q" }, { "w" }, { "e" }, { "r" }, { "t" }, { "y" }, { "u" }, { "i" }, { "o" }, { "p" } },
    { { "a" }, { "s" }, { "d" }, { "f" }, { "g" }, { "h" }, { "j" }, { "k" }, { "l" } },
    { { "⇧", K_SHIFT, 1.5f }, { "z" }, { "x" }, { "c" }, { "v" }, { "b" }, { "n" }, { "m" }, { "⌫", K_BACK, 1.5f } },
    { { "123", K_LAYER, 1.4f }, { "Кир", K_LANG, 1.2f }, { "oʻ" }, { "gʻ" }, { "", K_SPACE, 3.6f }, { "." },
      { "↵", K_ENTER, 1.4f } },
};

/* O'zbek kirill alifbosi */
static const key_t_ cyrillic[ROWS][MAXK] = {
    { { "й" }, { "ц" }, { "у" }, { "к" }, { "е" }, { "н" }, { "г" }, { "ш" }, { "ў" }, { "з" }, { "х" } },
    { { "ф" }, { "қ" }, { "в" }, { "а" }, { "п" }, { "р" }, { "о" }, { "л" }, { "д" }, { "ж" }, { "э" } },
    { { "⇧", K_SHIFT, 1.4f }, { "я" }, { "ч" }, { "с" }, { "м" }, { "и" }, { "т" }, { "ь" }, { "б" }, { "ю" },
      { "⌫", K_BACK, 1.4f } },
    { { "123", K_LAYER, 1.4f }, { "Lot", K_LANG, 1.2f }, { "ё" }, { "ғ" }, { "ҳ" }, { "", K_SPACE, 3.0f }, { "ъ" },
      { "." }, { "↵", K_ENTER, 1.4f } },
};

static const key_t_ symbols[ROWS][MAXK] = {
    { { "1" }, { "2" }, { "3" }, { "4" }, { "5" }, { "6" }, { "7" }, { "8" }, { "9" }, { "0" } },
    { { "-" }, { "/" }, { ":" }, { ";" }, { "(" }, { ")" }, { "?" }, { "!" }, { "@" }, { "#" } },
    { { "ʻ", K_CHAR, 1.5f }, { "'" }, { "\"" }, { "%" }, { "+" }, { "=" }, { "*" }, { "&" }, { "⌫", K_BACK, 1.5f } },
    { { "ABC", K_LAYER, 1.4f }, { "←", K_LEFT, 1.1f }, { "→", K_RIGHT, 1.1f }, { "", K_SPACE, 3.2f }, { "," },
      { "." }, { "↵", K_ENTER, 1.4f } },
};

static int shift, layer, cyr = -1;

static int is_cyr(void) {
    if (cyr < 0) cyr = prefs_get_int("kbd_cyrillic", 0);
    return cyr;
}

static const key_t_ (*cur_layer(void))[MAXK] { return layer ? symbols : (is_cyr() ? cyrillic : letters); }

int kbd_height(void) { return DP(4 * 92 + 5 * 14 + 16); }

void kbd_reset(void) { shift = 0; layer = 0; }

static int row_len(const key_t_ *row) {
    int n = 0;
    while (n < MAXK && row[n].label) n++;
    return n;
}

/* i-chi tugmaning to'rtburchagi. */
static rect_t key_rect(rect_t r, int row, int i) {
    const key_t_ *keys = cur_layer()[row];
    int n = row_len(keys);
    int pad = DP(8), gap = DP(is_cyr() && !layer ? 7 : 10), kh = DP(92), vgap = DP(14);
    int cols = row_len(cur_layer()[0]) > row_len(cur_layer()[1]) ? row_len(cur_layer()[0]) : row_len(cur_layer()[1]);
    if (cols < 10) cols = 10;
    int unit = (r.w - 2 * pad - (cols - 1) * gap) / cols;
    int y = r.y + DP(16) + row * (kh + vgap);
    if (row < 2) {
        int total = n * unit + (n - 1) * gap;
        int x = r.x + (r.w - total) / 2 + i * (unit + gap);
        return rect_make(x, y, unit, kh);
    }
    float wsum = 0;
    for (int k = 0; k < n; k++) wsum += keys[k].weight > 0 ? keys[k].weight : 1.0f;
    float avail = (float)(r.w - 2 * pad - (n - 1) * gap);
    float x = (float)(r.x + pad);
    for (int k = 0; k < i; k++) x += (keys[k].weight > 0 ? keys[k].weight : 1.0f) * avail / wsum + gap;
    float w = (keys[i].weight > 0 ? keys[i].weight : 1.0f) * avail / wsum;
    return rect_make((int)x, y, (int)w, kh);
}

/* Shift bilan katta harf: lotin va kirill (birinchi belgi). */
static void apply_shift(const char *in, char *out, int len) {
    snprintf(out, (size_t)len, "%s", in);
    if (!shift) return;
    unsigned char *u = (unsigned char *)out;
    if (u[0] >= 'a' && u[0] <= 'z') { u[0] = (unsigned char)(u[0] - 32); return; }
    if ((u[0] & 0xE0) != 0xC0 || !u[1]) return;
    unsigned cp = ((u[0] & 0x1Fu) << 6) | (u[1] & 0x3Fu);
    if (cp >= 0x430 && cp <= 0x44F) cp -= 0x20;        /* а-я */
    else if (cp >= 0x450 && cp <= 0x45F) cp -= 0x50;   /* ё, ў ... */
    else if (cp >= 0x490 && cp <= 0x4FF && (cp & 1)) cp -= 1; /* ғ, қ, ҳ ... */
    else return;
    u[0] = (unsigned char)(0xC0 | (cp >> 6));
    u[1] = (unsigned char)(0x80 | (cp & 0x3F));
}

void kbd_draw(surface_t *s, rect_t r) {
    gfx_fill_rect(s, r, theme.dark ? RGB(22, 24, 31) : RGB(214, 217, 226));
    for (int row = 0; row < ROWS; row++) {
        const key_t_ *keys = cur_layer()[row];
        int n = row_len(keys);
        for (int i = 0; i < n; i++) {
            rect_t k = key_rect(r, row, i);
            int special = keys[i].kind != K_CHAR && keys[i].kind != K_SPACE;
            uint32_t bg = special ? theme.surface2 : theme.surface;
            if (keys[i].kind == K_SHIFT && shift) bg = theme.accent;
            if (keys[i].kind == K_ENTER) bg = theme.accent;
            uint32_t fg = (keys[i].kind == K_ENTER || (keys[i].kind == K_SHIFT && shift)) ? RGB(255, 255, 255) : theme.text;
            if (ui_pressed(k)) bg = color_mix(bg, theme.dark ? RGB(255, 255, 255) : RGB(0, 0, 0), 45);
            gfx_fill_rrect(s, rect_make(k.x, k.y + DP(2), k.w, k.h), DP(14), RGBA(0, 0, 0, theme.dark ? 80 : 40));
            gfx_fill_rrect(s, k, DP(14), bg);
            char label[16];
            apply_shift(keys[i].label, label, sizeof(label));
            int size = keys[i].kind == K_CHAR ? DP(38) : DP(30);
            if (keys[i].kind == K_SPACE || keys[i].kind == K_LAYER || keys[i].kind == K_LANG) size = DP(26);
            if (keys[i].kind == K_SPACE) snprintf(label, sizeof(label), is_cyr() && !layer ? "Ўзбекча" : "boʻsh joy");
            text_draw_in(s, keys[i].kind == K_CHAR ? FONT_REGULAR : FONT_MEDIUM, size, k, ALIGN_CENTER,
                         keys[i].kind == K_SPACE ? theme.text2 : fg, label);
        }
    }
}

int kbd_event(const event_t *ev, rect_t r, event_t *out) {
    if (ev->type != EV_POINTER_UP) return 0;
    for (int row = 0; row < ROWS; row++) {
        const key_t_ *keys = cur_layer()[row];
        int n = row_len(keys);
        for (int i = 0; i < n; i++) {
            if (!ui_tapped(ev, key_rect(r, row, i))) continue;
            memset(out, 0, sizeof(*out));
            switch (keys[i].kind) {
            case K_SHIFT: shift = !shift; return 0;
            case K_LAYER: layer = !layer; shift = 0; return 0;
            case K_LANG:
                cyr = !is_cyr();
                shift = 0;
                prefs_set_int("kbd_cyrillic", cyr);
                return 0;
            case K_LEFT: out->type = EV_KEY_PRESS; out->key = KEY_LEFT; return 1;
            case K_RIGHT: out->type = EV_KEY_PRESS; out->key = KEY_RIGHT; return 1;
            case K_BACK: out->type = EV_KEY_PRESS; out->key = KEY_BACKSPACE; return 1;
            case K_ENTER: out->type = EV_KEY_PRESS; out->key = KEY_ENTER; return 1;
            case K_SPACE: out->type = EV_TEXT; snprintf(out->text, sizeof(out->text), " "); return 1;
            case K_CHAR:
                out->type = EV_TEXT;
                apply_shift(keys[i].label, out->text, sizeof(out->text));
                shift = 0;
                return 1;
            }
        }
    }
    return 0;
}

int keymap_text(int key, int sh, char *out, int len) {
    static const struct { int key; char lo, up; } map[] = {
        { KEY_A, 'a', 'A' }, { KEY_B, 'b', 'B' }, { KEY_C, 'c', 'C' }, { KEY_D, 'd', 'D' }, { KEY_E, 'e', 'E' },
        { KEY_F, 'f', 'F' }, { KEY_G, 'g', 'G' }, { KEY_H, 'h', 'H' }, { KEY_I, 'i', 'I' }, { KEY_J, 'j', 'J' },
        { KEY_K, 'k', 'K' }, { KEY_L, 'l', 'L' }, { KEY_M, 'm', 'M' }, { KEY_N, 'n', 'N' }, { KEY_O, 'o', 'O' },
        { KEY_P, 'p', 'P' }, { KEY_Q, 'q', 'Q' }, { KEY_R, 'r', 'R' }, { KEY_S, 's', 'S' }, { KEY_T, 't', 'T' },
        { KEY_U, 'u', 'U' }, { KEY_V, 'v', 'V' }, { KEY_W, 'w', 'W' }, { KEY_X, 'x', 'X' }, { KEY_Y, 'y', 'Y' },
        { KEY_Z, 'z', 'Z' }, { KEY_1, '1', '!' }, { KEY_2, '2', '@' }, { KEY_3, '3', '#' }, { KEY_4, '4', '$' },
        { KEY_5, '5', '%' }, { KEY_6, '6', '^' }, { KEY_7, '7', '&' }, { KEY_8, '8', '*' }, { KEY_9, '9', '(' },
        { KEY_0, '0', ')' }, { KEY_SPACE, ' ', ' ' }, { KEY_MINUS, '-', '_' }, { KEY_EQUAL, '=', '+' },
        { KEY_COMMA, ',', '<' }, { KEY_DOT, '.', '>' }, { KEY_SLASH, '/', '?' }, { KEY_SEMICOLON, ';', ':' },
        { KEY_APOSTROPHE, '\'', '"' }, { KEY_LEFTBRACE, '[', '{' }, { KEY_RIGHTBRACE, ']', '}' },
        { KEY_GRAVE, '`', '~' },
    };
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++)
        if (map[i].key == key) {
            snprintf(out, (size_t)len, "%c", sh ? map[i].up : map[i].lo);
            return 1;
        }
    return 0;
}
