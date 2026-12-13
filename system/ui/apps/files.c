/* Nur OS — Fayllar: umumiy xotira (/data/media) bo'ylab yurish.
 *
 * Papkalar, saralash (nom / sana / hajm), yangi papka, nomini o'zgartirish, o'chirish,
 * nusxa olish va ko'chirish (qo'yish paneli bilan). Matn fayllari ichki muharrirda
 * ochiladi va saqlanadi, rasmlar (PNG/JPEG/GIF/BMP) ko'ruvchida, boshqalari haqida ma'lumot.
 * Ilova faqat umumiy xotirani ko'radi (PERM_STORAGE): boshqa ilovalar ma'lumotlari yopiq.
 */
#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

#include "../image.h"
#include "../notify.h"
#include "../prefs.h"
#include "../textedit.h"
#include "../ui.h"

#define MAX_ENTRIES 1024
#define MAX_TEXT    (256 * 1024)
#define NAME_MAX_B  120

typedef struct {
    char name[256];
    int dir;
    long long size;
    time_t mtime;
} entry_t;

enum { V_LIST, V_TEXT, V_IMAGE, V_INFO };
enum { M_NONE, M_ACTIONS, M_INPUT, M_CONFIRM, M_ADD };
enum { IN_MKDIR, IN_RENAME, IN_NEWFILE };
enum { K_DIR, K_TEXT, K_IMAGE, K_WEB, K_ARCHIVE, K_AUDIO, K_PKG, K_OTHER };

static char root[512];
static char rel[1024];           /* joriy papka ildizga nisbatan ("" — ildiz) */
static entry_t *ents;
static int nents, sort_mode;
static scroll_t sc;
static int view = V_LIST, modal = M_NONE, in_kind, sel = -1;

/* uzoq bosish */
static int press_i = -1, press_done;
static double press_t;
static int press_x, press_y;

/* kiritish oynasi */
static char in_buf[256];
static textedit_t in_te;
static char in_err[96];

/* qo'yish (nusxa/ko'chirish) */
static char clip_path[1900], clip_name[256];
static int clip_move; /* 0 — nusxa, 1 — ko'chirish; clip_path[0]==0 — bo'sh */

/* matn ko'ruvchi/muharrir */
static char *txt;
static textedit_t tte;
static int txt_dirty, txt_ro;
static char view_name[256];

/* rasm */
static uint32_t *img;
static int img_w, img_h, img_ow, img_oh;

static double now_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

/* ---------- Yo'llar ---------- */
static void abs_path(char *out, int len, const char *name) {
    if (rel[0] && name && name[0]) snprintf(out, (size_t)len, "%s/%s/%s", root, rel, name);
    else if (rel[0]) snprintf(out, (size_t)len, "%s/%s", root, rel);
    else if (name && name[0]) snprintf(out, (size_t)len, "%s/%s", root, name);
    else snprintf(out, (size_t)len, "%s", root);
}

static int valid_name(const char *n, char *err, int elen) {
    int l = (int)strlen(n);
    if (!l) { snprintf(err, (size_t)elen, "Nom boʻsh boʻlmasin"); return 0; }
    if (l > NAME_MAX_B) { snprintf(err, (size_t)elen, "Nom juda uzun"); return 0; }
    if (!strcmp(n, ".") || !strcmp(n, "..") || strchr(n, '/')) { snprintf(err, (size_t)elen, "Nomda / boʻlmasin"); return 0; }
    for (const char *p = n; *p; p++)
        if ((unsigned char)*p < 32) { snprintf(err, (size_t)elen, "Notoʻgʻri belgi"); return 0; }
    return 1;
}

static const char *ext_of(const char *n) {
    const char *d = strrchr(n, '.');
    return d && d != n ? d + 1 : "";
}

static int kind_of(const entry_t *e) {
    if (e->dir) return K_DIR;
    const char *x = ext_of(e->name);
    static const char *const text[] = { "txt", "md", "log", "json", "csv", "c", "h", "py", "js", "css", "sh", "conf",
                                        "ini", "xml", "yaml", "yml", "toml", "manifest", NULL };
    static const char *const imgs[] = { "png", "jpg", "jpeg", "gif", "bmp", NULL };
    static const char *const web[] = { "html", "htm", NULL };
    static const char *const arc[] = { "zip", "tar", "gz", "xz", "7z", "rar", NULL };
    static const char *const aud[] = { "mp3", "ogg", "wav", "flac", "m4a", NULL };
    for (int i = 0; text[i]; i++) if (!strcasecmp(x, text[i])) return K_TEXT;
    for (int i = 0; imgs[i]; i++) if (!strcasecmp(x, imgs[i])) return K_IMAGE;
    for (int i = 0; web[i]; i++) if (!strcasecmp(x, web[i])) return K_WEB;
    for (int i = 0; arc[i]; i++) if (!strcasecmp(x, arc[i])) return K_ARCHIVE;
    for (int i = 0; aud[i]; i++) if (!strcasecmp(x, aud[i])) return K_AUDIO;
    if (!strcasecmp(x, "nurpkg")) return K_PKG;
    return K_OTHER;
}

static const char *kind_name(int k) {
    static const char *const n[] = { "Papka", "Matn", "Rasm", "Veb sahifa", "Arxiv", "Audio", "Nur OS paketi", "Fayl" };
    return n[k];
}

static void fmt_size(long long b, char *out, int len) {
    if (b < 1024) snprintf(out, (size_t)len, "%lld B", b);
    else if (b < 1024 * 1024) snprintf(out, (size_t)len, "%.1f KB", b / 1024.0);
    else if (b < 1024LL * 1024 * 1024) snprintf(out, (size_t)len, "%.1f MB", b / 1048576.0);
    else snprintf(out, (size_t)len, "%.2f GB", b / 1073741824.0);
}

static void fmt_date(time_t t, char *out, int len) {
    struct tm tm, nw;
    time_t n = time(NULL);
    localtime_r(&t, &tm);
    localtime_r(&n, &nw);
    if (tm.tm_year == nw.tm_year && tm.tm_yday == nw.tm_yday) snprintf(out, (size_t)len, "Bugun, %02d:%02d", tm.tm_hour, tm.tm_min);
    else if (tm.tm_year == nw.tm_year) snprintf(out, (size_t)len, "%d-%s", tm.tm_mday, uz_months[tm.tm_mon]);
    else snprintf(out, (size_t)len, "%d-%s %d", tm.tm_mday, uz_months[tm.tm_mon], tm.tm_year + 1900);
}

/* ---------- Ro'yxat ---------- */
static int cmp_ent(const void *a, const void *b) {
    const entry_t *x = a, *y = b;
    if (x->dir != y->dir) return y->dir - x->dir;
    if (sort_mode == 1 && x->mtime != y->mtime) return x->mtime < y->mtime ? 1 : -1;
    if (sort_mode == 2 && !x->dir && x->size != y->size) return x->size < y->size ? 1 : -1;
    return strcasecmp(x->name, y->name);
}

static void reload(void) {
    if (!ents) ents = calloc(MAX_ENTRIES, sizeof(entry_t));
    nents = 0;
    if (!ents) return;
    char dir[1600];
    abs_path(dir, sizeof(dir), NULL);
    DIR *d = opendir(dir);
    if (!d && rel[0]) { rel[0] = 0; abs_path(dir, sizeof(dir), NULL); d = opendir(dir); }
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) && nents < MAX_ENTRIES) {
        if (e->d_name[0] == '.') continue; /* yashirin va maxsus */
        size_t nl = strlen(e->d_name);
        if (nl > 4 && !strcmp(e->d_name + nl - 4, ".tmp")) continue;
        char p[1900];
        snprintf(p, sizeof(p), "%s/%s", dir, e->d_name);
        struct stat st;
        if (lstat(p, &st) < 0 || S_ISLNK(st.st_mode)) continue;
        if (!S_ISDIR(st.st_mode) && !S_ISREG(st.st_mode)) continue;
        entry_t *en = &ents[nents++];
        snprintf(en->name, sizeof(en->name), "%s", e->d_name);
        en->dir = S_ISDIR(st.st_mode);
        en->size = st.st_size;
        en->mtime = st.st_mtime;
    }
    closedir(d);
    qsort(ents, (size_t)nents, sizeof(entry_t), cmp_ent);
}

static void go_into(const char *name) {
    char nr[1400];
    if (rel[0]) snprintf(nr, sizeof(nr), "%s/%s", rel, name);
    else snprintf(nr, sizeof(nr), "%s", name);
    if (strlen(nr) > 900) return;
    snprintf(rel, sizeof(rel), "%s", nr);
    memset(&sc, 0, sizeof(sc));
    reload();
}

static void go_up(void) {
    char *s = strrchr(rel, '/');
    if (s) *s = 0;
    else rel[0] = 0;
    memset(&sc, 0, sizeof(sc));
    reload();
}

/* ---------- Fayl amallari ---------- */
static int rm_rf(const char *p, int depth) {
    struct stat st;
    if (lstat(p, &st) < 0) return -1;
    if (!S_ISDIR(st.st_mode)) return unlink(p);
    if (depth > 32) return -1;
    DIR *d = opendir(p);
    if (!d) return -1;
    struct dirent *e;
    int rc = 0;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char c[2048];
        if (snprintf(c, sizeof(c), "%s/%s", p, e->d_name) >= (int)sizeof(c)) { rc = -1; continue; }
        if (rm_rf(c, depth + 1) < 0) rc = -1;
    }
    closedir(d);
    return rmdir(p) < 0 ? -1 : rc;
}

static int copy_file(const char *src, const char *dst) {
    int in = open(src, O_RDONLY | O_CLOEXEC);
    if (in < 0) return -1;
    int out = open(dst, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0660);
    if (out < 0) { close(in); return -1; }
    char buf[65536];
    ssize_t n;
    int rc = 0;
    while ((n = read(in, buf, sizeof(buf))) > 0) {
        char *p = buf;
        while (n > 0) {
            ssize_t w = write(out, p, (size_t)n);
            if (w <= 0) { rc = -1; break; }
            p += w;
            n -= w;
        }
        if (rc) break;
    }
    if (n < 0) rc = -1;
    close(in);
    if (close(out) < 0) rc = -1;
    if (rc) unlink(dst);
    return rc;
}

static int copy_tree(const char *src, const char *dst, int depth) {
    struct stat st;
    if (lstat(src, &st) < 0) return -1;
    if (S_ISREG(st.st_mode)) return copy_file(src, dst);
    if (!S_ISDIR(st.st_mode) || depth > 32) return -1;
    if (mkdir(dst, 02770) < 0) return -1;
    DIR *d = opendir(src);
    if (!d) return -1;
    struct dirent *e;
    int rc = 0;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char a[2048], b[2048];
        if (snprintf(a, sizeof(a), "%s/%s", src, e->d_name) >= (int)sizeof(a) ||
            snprintf(b, sizeof(b), "%s/%s", dst, e->d_name) >= (int)sizeof(b)) { rc = -1; continue; }
        if (copy_tree(a, b, depth + 1) < 0) rc = -1;
    }
    closedir(d);
    return rc;
}

/* "nom (2).txt" — band bo'lmagan nom */
static void free_name(const char *dir, const char *name, char *out, int len) {
    char p[2048];
    snprintf(out, (size_t)len, "%s", name);
    snprintf(p, sizeof(p), "%s/%s", dir, out);
    if (access(p, F_OK) != 0) return;
    const char *dot = strrchr(name, '.');
    int base = dot && dot != name ? (int)(dot - name) : (int)strlen(name);
    for (int i = 2; i < 1000; i++) {
        snprintf(out, (size_t)len, "%.*s (%d)%s", base, name, i, name + base);
        snprintf(p, sizeof(p), "%s/%s", dir, out);
        if (access(p, F_OK) != 0) return;
    }
}

static void paste_here(void) {
    if (!clip_path[0]) return;
    char dir[1600], name[300], dst[2048];
    abs_path(dir, sizeof(dir), NULL);
    /* papkani o'z ichiga ko'chirish/nusxalashga yo'l qo'ymaymiz */
    size_t cl = strlen(clip_path);
    if (!strncmp(dir, clip_path, cl) && (dir[cl] == '/' || dir[cl] == 0)) {
        notify_post("Fayllar", "Papkani oʻz ichiga qoʻyib boʻlmaydi");
        return;
    }
    free_name(dir, clip_name, name, sizeof(name));
    snprintf(dst, sizeof(dst), "%s/%s", dir, name);
    int rc;
    if (clip_move) {
        rc = rename(clip_path, dst);
        if (rc < 0 && errno == EXDEV) rc = copy_tree(clip_path, dst, 0) == 0 ? rm_rf(clip_path, 0) : -1;
    } else rc = copy_tree(clip_path, dst, 0);
    char msg[160];
    snprintf(msg, sizeof(msg), rc == 0 ? (clip_move ? "Koʻchirildi: %.100s" : "Nusxa olindi: %.100s") : "Xato: %.100s", name);
    notify_post("Fayllar", msg);
    clip_path[0] = 0;
    sync();
    reload();
}

/* ---------- Ko'ruvchilar ---------- */
static void close_viewer(void) {
    free(txt); txt = NULL;
    te_free(&tte);
    memset(&tte, 0, sizeof(tte));
    free(img); img = NULL;
    view = V_LIST;
    reload();
}

static int open_text(const char *path, long long size) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    txt = calloc(1, MAX_TEXT + 1);
    if (!txt) { fclose(f); return -1; }
    size_t n = fread(txt, 1, MAX_TEXT, f);
    fclose(f);
    txt[n] = 0;
    txt_ro = size > MAX_TEXT || memchr(txt, 0, n) != NULL; /* katta yoki binar — faqat o'qish */
    for (size_t i = 0; i < n; i++) if (!txt[i]) txt[i] = ' ';
    te_init(&tte, txt, MAX_TEXT + 1, 1);
    tte.size = DP(27);
    tte.len = (int)strlen(txt);
    tte.cur = tte.anchor = 0;
    txt_dirty = 0;
    view = V_TEXT;
    return 0;
}

static int open_image(const char *path, int max_w) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > (32L << 20)) { fclose(f); return -1; }
    unsigned char *data = malloc((size_t)sz);
    if (!data) { fclose(f); return -1; }
    size_t n = fread(data, 1, (size_t)sz, f);
    fclose(f);
    img = image_decode(data, n, max_w, 16 << 20, &img_w, &img_h, &img_ow, &img_oh);
    free(data);
    if (!img) return -1;
    view = V_IMAGE;
    return 0;
}

static void open_entry(int i, rect_t c) {
    entry_t *e = &ents[i];
    if (e->dir) { go_into(e->name); return; }
    char p[1900];
    abs_path(p, sizeof(p), e->name);
    snprintf(view_name, sizeof(view_name), "%s", e->name);
    sel = i;
    int k = kind_of(e);
    if ((k == K_TEXT || k == K_WEB || (k == K_OTHER && e->size < 65536)) && open_text(p, e->size) == 0) return;
    if (k == K_IMAGE && open_image(p, c.w) == 0) return;
    view = V_INFO;
}

static void save_text(void) {
    if (!txt || txt_ro) return;
    char p[1900];
    abs_path(p, sizeof(p), view_name);
    if (write_file_atomic(p, txt, tte.len) == 0) {
        txt_dirty = 0;
        notify_post("Fayllar", "Saqlandi");
    } else notify_post("Fayllar", "Xato: saqlanmadi");
    sync();
}

/* ---------- Oynalar ---------- */
static void begin_input(int kind) {
    modal = M_INPUT;
    in_kind = kind;
    in_err[0] = 0;
    if (kind == IN_RENAME && sel >= 0) snprintf(in_buf, sizeof(in_buf), "%s", ents[sel].name);
    else in_buf[0] = 0;
    te_init(&in_te, in_buf, NAME_MAX_B + 1, 0);
    in_te.placeholder = kind == IN_MKDIR ? "Papka nomi" : kind == IN_NEWFILE ? "fayl.txt" : "Yangi nom";
    in_te.len = (int)strlen(in_buf);
    te_focus(&in_te, 1);
    if (kind == IN_RENAME) {
        /* kengaytmadan oldingi qismni belgilaymiz */
        const char *dot = strrchr(in_buf, '.');
        in_te.anchor = 0;
        in_te.cur = dot && dot != in_buf && !ents[sel].dir ? (int)(dot - in_buf) : in_te.len;
    }
}

static void finish_input(void) {
    in_buf[in_te.len] = 0;
    if (!valid_name(in_buf, in_err, sizeof(in_err))) return;
    char p[1900], q[1900];
    abs_path(p, sizeof(p), in_buf);
    if (access(p, F_OK) == 0 && !(in_kind == IN_RENAME && sel >= 0 && !strcmp(ents[sel].name, in_buf))) {
        snprintf(in_err, sizeof(in_err), "Bu nom band");
        return;
    }
    int rc = 0;
    if (in_kind == IN_MKDIR) rc = mkdir(p, 02770);
    else if (in_kind == IN_NEWFILE) {
        int fd = open(p, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0660);
        rc = fd < 0 ? -1 : close(fd);
    } else if (sel >= 0) {
        abs_path(q, sizeof(q), ents[sel].name);
        rc = rename(q, p);
    }
    if (rc < 0) { snprintf(in_err, sizeof(in_err), "Xato: %.60s", strerror(errno)); return; }
    te_focus(&in_te, 0);
    modal = M_NONE;
    sync();
    char made[256];
    snprintf(made, sizeof(made), "%.250s", in_buf);
    reload();
    if (in_kind == IN_NEWFILE)
        for (int i = 0; i < nents; i++)
            if (!strcmp(ents[i].name, made)) { sel = i; snprintf(view_name, sizeof(view_name), "%s", made); open_text(p, 0); break; }
}

static void do_delete(void) {
    if (sel < 0 || sel >= nents) return;
    char p[1900];
    abs_path(p, sizeof(p), ents[sel].name);
    char msg[200];
    snprintf(msg, sizeof(msg), rm_rf(p, 0) == 0 ? "Oʻchirildi: %.120s" : "Oʻchirib boʻlmadi: %.120s", ents[sel].name);
    notify_post("Fayllar", msg);
    sync();
    modal = M_NONE;
    sel = -1;
    if (view != V_LIST) close_viewer();
    reload();
}

/* ---------- Maket ---------- */
#define ROW_H DP(112)
static rect_t back_btn(rect_t c) { return rect_make(c.x + DP(12), c.y + DP(16), DP(84), DP(84)); }
static rect_t sort_btn(rect_t c) { return rect_make(c.x + c.w - DP(300), c.y + DP(22), DP(170), DP(72)); }
static rect_t add_btn(rect_t c) { return rect_make(c.x + c.w - DP(112), c.y + DP(16), DP(84), DP(84)); }
static int top_h(void) { return rel[0] ? DP(170) : DP(300); }
static rect_t list_rect(rect_t c) {
    int bottom = clip_path[0] ? DP(120) : 0;
    return rect_make(c.x, c.y + top_h(), c.w, c.h - top_h() - bottom);
}
static rect_t paste_bar(rect_t c) { return rect_make(c.x + DP(16), c.y + c.h - DP(110), c.w - DP(32), DP(96)); }
static rect_t paste_ok(rect_t c) { rect_t b = paste_bar(c); return rect_make(b.x + b.w - DP(360), b.y + DP(12), DP(200), b.h - DP(24)); }
static rect_t paste_no(rect_t c) { rect_t b = paste_bar(c); return rect_make(b.x + b.w - DP(150), b.y + DP(12), DP(138), b.h - DP(24)); }

static void ellipsize(font_weight_t f, int size, const char *s, int maxw, char *out, int len) {
    snprintf(out, (size_t)len, "%s", s);
    if (text_width(f, size, out) <= maxw) return;
    int n = (int)strlen(out);
    while (n > 0) {
        n--;
        while (n > 0 && ((unsigned char)out[n] & 0xC0) == 0x80) n--;
        char tmp[300];
        snprintf(tmp, sizeof(tmp), "%.*s…", n, out);
        if (text_width(f, size, tmp) <= maxw || n == 0) { snprintf(out, (size_t)len, "%s", tmp); return; }
    }
}

/* ---------- Ikonkalar ---------- */
static uint32_t kind_color(int k) {
    static const uint32_t c[] = { RGB(255, 186, 60), RGB(90, 140, 255), RGB(70, 190, 120), RGB(255, 120, 70),
                                  RGB(160, 110, 230), RGB(230, 80, 150), RGB(40, 180, 200), RGB(140, 148, 165) };
    return c[k];
}

static void kind_icon(surface_t *s, rect_t r, int k) {
    uint32_t c = kind_color(k), w = RGB(255, 255, 255);
    if (k == K_DIR) {
        gfx_fill_rrect(s, rect_make(r.x, r.y + r.h / 6, r.w * 5 / 11, r.h / 4), r.w / 12, color_mix(c, RGB(0, 0, 0), 30));
        gfx_fill_rrect(s, rect_make(r.x, r.y + r.h / 4, r.w, r.h * 2 / 3), r.w / 10, c);
        return;
    }
    rect_t page = rect_make(r.x + r.w / 8, r.y, r.w * 3 / 4, r.h);
    gfx_fill_rrect(s, page, r.w / 9, c);
    gfx_fill_rect(s, rect_make(page.x + page.w - r.w / 5, page.y, r.w / 5, r.w / 5), color_mix(c, RGB(255, 255, 255), 90));
    float cx = page.x + page.w * 0.5f, cy = page.y + page.h * 0.58f, u = r.w / 20.0f;
    switch (k) {
    case K_TEXT:
        for (int i = 0; i < 3; i++)
            gfx_fill_rect(s, rect_make(page.x + page.w / 5, (int)(cy - 4 * u + i * 4 * u), page.w * (i == 2 ? 2 : 3) / 5, (int)(u * 1.6f) + 1), w);
        break;
    case K_IMAGE:
        gfx_fill_circle(s, cx - 3 * u, cy - 3 * u, 2 * u, w);
        gfx_line(s, cx - 6 * u, cy + 5 * u, cx - 1 * u, cy, 2 * u, w);
        gfx_line(s, cx - 1 * u, cy, cx + 6 * u, cy + 5 * u, 2 * u, w);
        break;
    case K_WEB:
        gfx_line(s, cx - 2 * u, cy - 5 * u, cx - 6 * u, cy, 1.8f * u, w);
        gfx_line(s, cx - 6 * u, cy, cx - 2 * u, cy + 5 * u, 1.8f * u, w);
        gfx_line(s, cx + 2 * u, cy - 5 * u, cx + 6 * u, cy, 1.8f * u, w);
        gfx_line(s, cx + 6 * u, cy, cx + 2 * u, cy + 5 * u, 1.8f * u, w);
        break;
    case K_ARCHIVE:
        for (int i = 0; i < 5; i++) gfx_fill_rect(s, rect_make((int)(cx - u + (i % 2) * u), (int)(page.y + u * 2 + i * 2.2f * u), (int)u + 1, (int)(1.6f * u) + 1), w);
        break;
    case K_AUDIO:
        gfx_fill_circle(s, cx - 2 * u, cy + 4 * u, 2.2f * u, w);
        gfx_line(s, cx - 0.2f * u, cy + 4 * u, cx - 0.2f * u, cy - 6 * u, 1.4f * u, w);
        gfx_line(s, cx - 0.2f * u, cy - 6 * u, cx + 4 * u, cy - 4 * u, 1.4f * u, w);
        break;
    case K_PKG:
        gfx_fill_rrect(s, rect_make((int)(cx - 5 * u), (int)(cy - 4 * u), (int)(10 * u), (int)(9 * u)), (int)u, w);
        gfx_fill_rect(s, rect_make((int)(cx - 5 * u), (int)(cy - u), (int)(10 * u), (int)u + 1), c);
        break;
    default:
        gfx_fill_circle(s, cx, cy, 1.4f * u, w);
        gfx_fill_circle(s, cx - 4 * u, cy, 1.4f * u, w);
        gfx_fill_circle(s, cx + 4 * u, cy, 1.4f * u, w);
    }
}

static void app_icon(surface_t *s, rect_t r) {
    rect_t f = rect_make(r.x + r.w * 22 / 100, r.y + r.h * 26 / 100, r.w * 56 / 100, r.h * 48 / 100);
    gfx_fill_rrect(s, rect_make(f.x, f.y - f.h / 8, f.w * 4 / 9, f.h / 4), r.w / 30, RGB(255, 236, 190));
    gfx_fill_rrect(s, f, r.w / 20, RGB(255, 255, 255));
    gfx_fill_rect(s, rect_make(f.x + f.w / 5, f.y + f.h * 4 / 10, f.w * 3 / 5, r.h / 28 + 1), RGB(70, 140, 250));
    gfx_fill_rect(s, rect_make(f.x + f.w / 5, f.y + f.h * 6 / 10, f.w * 2 / 5, r.h / 28 + 1), RGB(70, 140, 250));
}

/* ---------- Chizish ---------- */
static void draw_back(surface_t *s, rect_t b) {
    if (ui_pressed(b)) gfx_fill_circle(s, b.x + b.w / 2.0f, b.y + b.h / 2.0f, b.w / 2.0f, theme.surface2);
    float cx = b.x + b.w * 0.46f, cy = b.y + b.h * 0.5f;
    gfx_line(s, cx + DP(10), cy - DP(18), cx - DP(8), cy, DP(6), theme.accent);
    gfx_line(s, cx - DP(8), cy, cx + DP(10), cy + DP(18), DP(6), theme.accent);
}

static void draw_list(surface_t *s, rect_t c) {
    char buf[300], b2[64];
    if (rel[0]) {
        draw_back(s, back_btn(c));
        const char *nm = strrchr(rel, '/');
        nm = nm ? nm + 1 : rel;
        ellipsize(FONT_SEMIBOLD, DP(44), nm, c.w - DP(440), buf, sizeof(buf));
        text_draw(s, FONT_SEMIBOLD, DP(44), c.x + DP(104), c.y + DP(26), theme.text, buf);
        char crumb[1100];
        snprintf(crumb, sizeof(crumb), "Xotira / %s", rel);
        ellipsize(FONT_REGULAR, DP(24), crumb, c.w - DP(64), buf, sizeof(buf));
        text_draw(s, FONT_REGULAR, DP(24), c.x + DP(32), c.y + DP(112), theme.text2, buf);
    } else {
        ui_header(s, c, "Fayllar");
        /* xotira kartasi */
        struct statvfs v;
        rect_t card = rect_make(c.x + DP(24), c.y + DP(112), c.w - DP(48), DP(150));
        gfx_fill_rrect(s, card, DP(28), theme.surface);
        if (statvfs(root, &v) == 0 && v.f_blocks) {
            double tot = (double)v.f_blocks * v.f_frsize, fr = (double)v.f_bavail * v.f_frsize;
            char a[32], t[32];
            fmt_size((long long)(tot - fr), a, sizeof(a));
            fmt_size((long long)tot, t, sizeof(t));
            snprintf(buf, sizeof(buf), "%s / %s band", a, t);
            text_draw(s, FONT_MEDIUM, DP(30), card.x + DP(28), card.y + DP(22), theme.text, "Ichki xotira");
            text_draw_in(s, FONT_REGULAR, DP(24), rect_make(card.x, card.y + DP(26), card.w - DP(28), DP(32)), ALIGN_RIGHT,
                         theme.text2, buf);
            ui_progress(s, rect_make(card.x + DP(28), card.y + DP(92), card.w - DP(56), DP(18)), (float)((tot - fr) / tot),
                        theme.accent, theme.surface2);
        }
    }
    static const char *const sorts[3] = { "Nomi", "Sana", "Hajmi" };
    rect_t sb = sort_btn(c), ab = add_btn(c);
    gfx_fill_rrect(s, sb, sb.h / 2, ui_pressed(sb) ? theme.surface2 : theme.surface);
    snprintf(buf, sizeof(buf), "↕ %s", sorts[sort_mode]);
    text_draw_in(s, FONT_MEDIUM, DP(25), sb, ALIGN_CENTER, theme.text, buf);
    gfx_fill_circle(s, ab.x + ab.w / 2.0f, ab.y + ab.h / 2.0f, ab.w / 2.0f,
                    ui_pressed(ab) ? color_mix(theme.accent, RGB(0, 0, 0), 40) : theme.accent);
    float cx = ab.x + ab.w / 2.0f, cy = ab.y + ab.h / 2.0f;
    gfx_line(s, cx - DP(16), cy, cx + DP(16), cy, DP(6), RGB(255, 255, 255));
    gfx_line(s, cx, cy - DP(16), cx, cy + DP(16), DP(6), RGB(255, 255, 255));

    rect_t area = list_rect(c);
    if (!nents) {
        text_draw_in(s, FONT_REGULAR, DP(28), rect_make(c.x, area.y + DP(160), c.w, DP(50)), ALIGN_CENTER, theme.text2,
                     "Bu papka boʻsh");
    }
    rect_t save = s->clip;
    gfx_set_clip(s, rect_intersect(save, area));
    int y = area.y - (int)sc.offset;
    for (int i = 0; i < nents; i++, y += ROW_H) {
        if (y + ROW_H < area.y || y > area.y + area.h) continue;
        entry_t *e = &ents[i];
        rect_t row = rect_make(c.x, y, c.w, ROW_H);
        if ((ui_pressed(row) && !sc.moved) || (modal == M_ACTIONS && sel == i)) gfx_fill_rect(s, row, theme.surface2);
        int k = kind_of(e);
        kind_icon(s, rect_make(c.x + DP(32), y + DP(22), DP(66), DP(66)), k);
        ellipsize(FONT_MEDIUM, DP(29), e->name, c.w - DP(240), buf, sizeof(buf));
        text_draw(s, FONT_MEDIUM, DP(29), c.x + DP(124), y + DP(18), theme.text, buf);
        fmt_date(e->mtime, b2, sizeof(b2));
        if (e->dir) snprintf(buf, sizeof(buf), "%s", b2);
        else { char sz[32]; fmt_size(e->size, sz, sizeof(sz)); snprintf(buf, sizeof(buf), "%s  ·  %s", sz, b2); }
        text_draw(s, FONT_REGULAR, DP(23), c.x + DP(124), y + DP(62), theme.text2, buf);
        /* "⋮" */
        float mx = c.x + c.w - DP(48), my = y + ROW_H / 2.0f;
        for (int d = -1; d <= 1; d++) gfx_fill_circle(s, mx, my + d * DP(12), DP(4), theme.text2);
        if (i) gfx_fill_rect(s, rect_make(c.x + DP(124), y, c.w - DP(124), 1), theme.divider);
    }
    s->clip = save;

    if (clip_path[0]) {
        rect_t b = paste_bar(c);
        gfx_shadow(s, b, DP(28), DP(16), RGBA(0, 0, 0, 50));
        gfx_fill_rrect(s, b, DP(28), theme.surface);
        ellipsize(FONT_REGULAR, DP(24), clip_name, b.w - DP(420), buf, sizeof(buf));
        text_draw(s, FONT_MEDIUM, DP(24), b.x + DP(24), b.y + DP(14), theme.text2, clip_move ? "Koʻchirish:" : "Nusxa:");
        text_draw(s, FONT_REGULAR, DP(24), b.x + DP(24), b.y + DP(50), theme.text, buf);
        ui_button(s, paste_ok(c), "Bu yerga", theme.accent, theme.on_accent, DP(26));
        ui_button(s, paste_no(c), "Bekor", theme.surface2, theme.text, DP(26));
    }
}

/* Amallar varag'i */
enum { A_OPEN, A_RENAME, A_COPY, A_MOVE, A_DELETE, A_INFO, NACT };
static const char *const act_names[NACT] = { "Ochish", "Nomini oʻzgartirish", "Nusxa olish", "Koʻchirish", "Oʻchirish", "Maʼlumot" };
static rect_t sheet_rect(rect_t c) { int h = DP(130) + NACT * DP(92); return rect_make(c.x, c.y + c.h - h, c.w, h); }
static rect_t act_rect(rect_t c, int i) { rect_t s = sheet_rect(c); return rect_make(s.x + DP(16), s.y + DP(116) + i * DP(92), s.w - DP(32), DP(88)); }

static void draw_sheet(surface_t *s, rect_t c) {
    gfx_fill_rect(s, c, RGBA(0, 0, 0, 110));
    rect_t sh = sheet_rect(c);
    gfx_fill_rrect(s, rect_make(sh.x, sh.y, sh.w, sh.h + DP(40)), DP(36), theme.bg);
    gfx_fill_rrect(s, rect_make(sh.x + sh.w / 2 - DP(36), sh.y + DP(14), DP(72), DP(8)), DP(4), theme.divider);
    if (sel < 0 || sel >= nents) return;
    char buf[300];
    kind_icon(s, rect_make(sh.x + DP(32), sh.y + DP(38), DP(58), DP(58)), kind_of(&ents[sel]));
    ellipsize(FONT_SEMIBOLD, DP(30), ents[sel].name, sh.w - DP(160), buf, sizeof(buf));
    text_draw(s, FONT_SEMIBOLD, DP(30), sh.x + DP(112), sh.y + DP(46), theme.text, buf);
    for (int i = 0; i < NACT; i++) {
        rect_t r = act_rect(c, i);
        if (ui_pressed(r)) gfx_fill_rrect(s, r, DP(20), theme.surface2);
        text_draw_in(s, FONT_REGULAR, DP(30), rect_make(r.x + DP(24), r.y, r.w, r.h), ALIGN_LEFT,
                     i == A_DELETE ? theme.danger : theme.text, act_names[i]);
    }
}

/* "+" varag'i: yangi papka yoki matn fayli */
static rect_t add_sheet(rect_t c) { return rect_make(c.x, c.y + c.h - DP(330), c.w, DP(330)); }
static rect_t add_rect(rect_t c, int i) { rect_t s = add_sheet(c); return rect_make(s.x + DP(16), s.y + DP(110) + i * DP(100), s.w - DP(32), DP(96)); }

static void draw_add_sheet(surface_t *s, rect_t c) {
    gfx_fill_rect(s, c, RGBA(0, 0, 0, 110));
    rect_t sh = add_sheet(c);
    gfx_fill_rrect(s, rect_make(sh.x, sh.y, sh.w, sh.h + DP(40)), DP(36), theme.bg);
    gfx_fill_rrect(s, rect_make(sh.x + sh.w / 2 - DP(36), sh.y + DP(14), DP(72), DP(8)), DP(4), theme.divider);
    text_draw(s, FONT_SEMIBOLD, DP(32), sh.x + DP(32), sh.y + DP(44), theme.text, "Yaratish");
    static const char *const lab[2] = { "Yangi papka", "Yangi matn fayli" };
    for (int i = 0; i < 2; i++) {
        rect_t r = add_rect(c, i);
        if (ui_pressed(r)) gfx_fill_rrect(s, r, DP(20), theme.surface2);
        kind_icon(s, rect_make(r.x + DP(20), r.y + DP(18), DP(60), DP(60)), i ? K_TEXT : K_DIR);
        text_draw_in(s, FONT_REGULAR, DP(30), rect_make(r.x + DP(104), r.y, r.w, r.h), ALIGN_LEFT, theme.text, lab[i]);
    }
}

typedef struct { rect_t box, field, ok, cancel; } dlg_t;
static dlg_t dlg_layout(rect_t c) {
    dlg_t d;
    d.box = rect_make(c.x + DP(40), c.y + DP(220), c.w - DP(80), DP(400));
    d.field = rect_make(d.box.x + DP(32), d.box.y + DP(110), d.box.w - DP(64), DP(84));
    int bw = (d.box.w - DP(64) - DP(16)) / 2;
    d.cancel = rect_make(d.box.x + DP(32), d.box.y + d.box.h - DP(120), bw, DP(88));
    d.ok = rect_make(d.cancel.x + bw + DP(16), d.cancel.y, bw, DP(88));
    return d;
}

static void draw_dialog(surface_t *s, rect_t c) {
    gfx_fill_rect(s, c, RGBA(0, 0, 0, 110));
    dlg_t d = dlg_layout(c);
    gfx_fill_rrect(s, d.box, DP(36), theme.bg);
    if (modal == M_INPUT) {
        const char *t = in_kind == IN_MKDIR ? "Yangi papka" : in_kind == IN_NEWFILE ? "Yangi matn fayli" : "Nomini oʻzgartirish";
        text_draw(s, FONT_SEMIBOLD, DP(34), d.box.x + DP(32), d.box.y + DP(36), theme.text, t);
        gfx_fill_rrect(s, d.field, DP(18), theme.accent);
        gfx_fill_rrect(s, rect_inset(d.field, DP(2)), DP(16), theme.surface);
        rect_t save = s->clip;
        te_draw(s, &in_te, rect_inset(d.field, DP(18)));
        s->clip = save;
        if (in_err[0]) text_draw(s, FONT_REGULAR, DP(24), d.field.x, d.field.y + d.field.h + DP(14), theme.danger, in_err);
        ui_button(s, d.cancel, "Bekor qilish", theme.surface2, theme.text, DP(28));
        ui_button(s, d.ok, in_kind == IN_RENAME ? "Saqlash" : "Yaratish", theme.accent, theme.on_accent, DP(28));
    } else {
        char buf[300], nm[200];
        text_draw(s, FONT_SEMIBOLD, DP(34), d.box.x + DP(32), d.box.y + DP(36), theme.text, "Oʻchirilsinmi?");
        ellipsize(FONT_REGULAR, DP(27), sel >= 0 ? ents[sel].name : "", d.box.w - DP(64), nm, sizeof(nm));
        text_draw(s, FONT_REGULAR, DP(27), d.box.x + DP(32), d.box.y + DP(112), theme.text, nm);
        snprintf(buf, sizeof(buf), "%s", sel >= 0 && ents[sel].dir ? "Papka ichidagi hamma narsa ham oʻchadi." : "Buni qaytarib boʻlmaydi.");
        text_draw(s, FONT_REGULAR, DP(24), d.box.x + DP(32), d.box.y + DP(166), theme.text2, buf);
        ui_button(s, d.cancel, "Bekor qilish", theme.surface2, theme.text, DP(28));
        ui_button(s, d.ok, "Oʻchirish", theme.danger, RGB(255, 255, 255), DP(28));
    }
}

/* Ko'ruvchilar */
static rect_t save_btn(rect_t c) { return rect_make(c.x + c.w - DP(200), c.y + DP(18), DP(176), DP(76)); }
static rect_t text_area(rect_t c) { return rect_make(c.x + DP(24), c.y + DP(116), c.w - DP(48), c.h - DP(132)); }
static rect_t info_del(rect_t c) { return rect_make(c.x + DP(32), c.y + DP(760), c.w - DP(64), DP(92)); }

static void viewer_header(surface_t *s, rect_t c, int right_space) {
    draw_back(s, back_btn(c));
    char buf[300];
    ellipsize(FONT_SEMIBOLD, DP(34), view_name, c.w - DP(124) - right_space, buf, sizeof(buf));
    text_draw(s, FONT_SEMIBOLD, DP(34), c.x + DP(104), c.y + DP(34), theme.text, buf);
}

static void draw_text_view(surface_t *s, rect_t c) {
    viewer_header(s, c, DP(220));
    rect_t sb = save_btn(c);
    if (txt_ro) text_draw_in(s, FONT_REGULAR, DP(24), sb, ALIGN_RIGHT, theme.text2, "faqat oʻqish");
    else if (txt_dirty) ui_button(s, sb, "Saqlash", theme.accent, theme.on_accent, DP(27));
    rect_t a = text_area(c);
    gfx_fill_rrect(s, a, DP(24), theme.surface);
    rect_t save = s->clip;
    te_draw(s, &tte, rect_inset(a, DP(20)));
    s->clip = save;
}

static void draw_image_view(surface_t *s, rect_t c) {
    gfx_fill_rect(s, c, RGB(12, 12, 14));
    rect_t area = rect_make(c.x, c.y + DP(116), c.w, c.h - DP(200));
    if (img) {
        float k = fminf((float)area.w / img_w, (float)area.h / img_h);
        if (k > 1 && img_w * k > area.w) k = (float)area.w / img_w;
        int dw = (int)(img_w * k), dh = (int)(img_h * k);
        if (dw < 1) dw = 1;
        if (dh < 1) dh = 1;
        uint32_t *sp = (dw == img_w && dh == img_h) ? NULL : image_scale(img, img_w, img_h, dw, dh);
        gfx_blit(s, area.x + (area.w - dw) / 2, area.y + (area.h - dh) / 2, dw, dh, sp ? sp : img, dw);
        free(sp);
    }
    draw_back(s, back_btn(c));
    char buf[300], sz[32];
    ellipsize(FONT_SEMIBOLD, DP(32), view_name, c.w - DP(140), buf, sizeof(buf));
    text_draw(s, FONT_SEMIBOLD, DP(32), c.x + DP(104), c.y + DP(34), RGB(240, 240, 240), buf);
    fmt_size(sel >= 0 && sel < nents ? ents[sel].size : 0, sz, sizeof(sz));
    snprintf(buf, sizeof(buf), "%d × %d  ·  %s", img_ow, img_oh, sz);
    text_draw_in(s, FONT_REGULAR, DP(26), rect_make(c.x, c.y + c.h - DP(70), c.w, DP(40)), ALIGN_CENTER, RGB(190, 190, 196), buf);
}

static void draw_info(surface_t *s, rect_t c) {
    viewer_header(s, c, 0);
    if (sel < 0 || sel >= nents) return;
    entry_t *e = &ents[sel];
    int k = kind_of(e);
    kind_icon(s, rect_make(c.x + c.w / 2 - DP(80), c.y + DP(160), DP(160), DP(160)), k);
    char buf[300], v[64];
    ellipsize(FONT_MEDIUM, DP(32), e->name, c.w - DP(64), buf, sizeof(buf));
    text_draw_in(s, FONT_MEDIUM, DP(32), rect_make(c.x, c.y + DP(350), c.w, DP(50)), ALIGN_CENTER, theme.text, buf);
    rect_t card = rect_make(c.x + DP(32), c.y + DP(430), c.w - DP(64), DP(290));
    gfx_fill_rrect(s, card, DP(28), theme.surface);
    const char *labels[3] = { "Turi", "Hajmi", "Oʻzgartirilgan" };
    for (int i = 0; i < 3; i++) {
        if (i == 0) snprintf(v, sizeof(v), "%s%s%s", kind_name(k), ext_of(e->name)[0] ? " · ." : "", ext_of(e->name));
        else if (i == 1) { if (e->dir) snprintf(v, sizeof(v), "—"); else fmt_size(e->size, v, sizeof(v)); }
        else {
            struct tm tm;
            localtime_r(&e->mtime, &tm);
            snprintf(v, sizeof(v), "%d-%s %d, %02d:%02d", tm.tm_mday, uz_months[tm.tm_mon], tm.tm_year + 1900, tm.tm_hour, tm.tm_min);
        }
        int y = card.y + DP(28) + i * DP(84);
        text_draw(s, FONT_REGULAR, DP(26), card.x + DP(28), y + DP(10), theme.text2, labels[i]);
        text_draw_in(s, FONT_MEDIUM, DP(26), rect_make(card.x, y, card.w - DP(28), DP(56)), ALIGN_RIGHT, theme.text, v);
    }
    if (k == K_PKG)
        text_draw_in(s, FONT_REGULAR, DP(24), rect_make(c.x, card.y + card.h + DP(4), c.w, DP(36)), ALIGN_CENTER, theme.text2,
                     "Paketlar Doʻkon orqali oʻrnatiladi");
    ui_button(s, info_del(c), "Oʻchirish", theme.surface, theme.danger, DP(28));
}

static void draw(surface_t *s, rect_t c) {
    gfx_fill_rect(s, c, theme.bg);
    switch (view) {
    case V_TEXT: draw_text_view(s, c); break;
    case V_IMAGE: draw_image_view(s, c); break;
    case V_INFO: draw_info(s, c); break;
    default: draw_list(s, c);
    }
    if (modal == M_ACTIONS) draw_sheet(s, c);
    else if (modal == M_ADD) draw_add_sheet(s, c);
    else if (modal == M_INPUT || modal == M_CONFIRM) draw_dialog(s, c);
}

/* ---------- Hodisalar ---------- */
static int row_at(rect_t c, int x, int y) {
    rect_t a = list_rect(c);
    if (!rect_contains(a, x, y)) return -1;
    int i = (y - a.y + (int)sc.offset) / ROW_H;
    return i >= 0 && i < nents ? i : -1;
}

static void run_action(int a, rect_t c) {
    modal = M_NONE;
    if (sel < 0 || sel >= nents) return;
    char p[1900];
    switch (a) {
    case A_OPEN: open_entry(sel, c); break;
    case A_RENAME: begin_input(IN_RENAME); break;
    case A_COPY:
    case A_MOVE:
        abs_path(p, sizeof(p), ents[sel].name);
        snprintf(clip_path, sizeof(clip_path), "%s", p);
        snprintf(clip_name, sizeof(clip_name), "%s", ents[sel].name);
        clip_move = a == A_MOVE;
        break;
    case A_DELETE: modal = M_CONFIRM; break;
    case A_INFO: snprintf(view_name, sizeof(view_name), "%s", ents[sel].name); view = V_INFO; break;
    }
}

static void event(const event_t *ev, rect_t c) {
    if (modal == M_ACTIONS) {
        for (int i = 0; i < NACT; i++)
            if (ui_tapped(ev, act_rect(c, i))) { run_action(i, c); return; }
        if (ev->type == EV_POINTER_UP && !rect_contains(sheet_rect(c), ev->x, ev->y)) modal = M_NONE;
        return;
    }
    if (modal == M_ADD) {
        for (int i = 0; i < 2; i++)
            if (ui_tapped(ev, add_rect(c, i))) { begin_input(i ? IN_NEWFILE : IN_MKDIR); return; }
        if (ev->type == EV_POINTER_UP && !rect_contains(add_sheet(c), ev->x, ev->y)) modal = M_NONE;
        return;
    }
    if (modal == M_INPUT || modal == M_CONFIRM) {
        dlg_t d = dlg_layout(c);
        if (modal == M_INPUT) {
            int r = te_event(&in_te, ev, rect_inset(d.field, DP(18)));
            if (r & TE_SUBMIT) { finish_input(); return; }
            if (r & TE_CHANGED) in_err[0] = 0;
            if (r & TE_USED) return;
        }
        if (ui_tapped(ev, d.cancel)) { modal = M_NONE; te_focus(&in_te, 0); }
        else if (ui_tapped(ev, d.ok)) { if (modal == M_INPUT) finish_input(); else do_delete(); }
        return;
    }
    if (view != V_LIST) {
        if (ui_tapped(ev, back_btn(c))) {
            if (view == V_TEXT && txt_dirty) save_text();
            close_viewer();
            return;
        }
        if (view == V_TEXT) {
            if (!txt_ro && txt_dirty && ui_tapped(ev, save_btn(c))) { save_text(); return; }
            if (txt_ro && (ev->type == EV_TEXT || ev->type == EV_KEY_PRESS || ev->type == EV_PASTE)) return;
            int r = te_event(&tte, ev, rect_inset(text_area(c), DP(20)));
            if ((r & TE_CHANGED) && !txt_ro) txt_dirty = 1;
        }
        if (view == V_INFO && ui_tapped(ev, info_del(c))) modal = M_CONFIRM;
        return;
    }
    /* ro'yxat */
    if (rel[0] && ui_tapped(ev, back_btn(c))) { go_up(); return; }
    if (ui_tapped(ev, sort_btn(c))) { sort_mode = (sort_mode + 1) % 3; ui_set_pref("files_sort", sort_mode); reload(); return; }
    if (ui_tapped(ev, add_btn(c))) { sel = -1; modal = M_ADD; return; }
    if (clip_path[0]) {
        if (ui_tapped(ev, paste_ok(c))) { paste_here(); return; }
        if (ui_tapped(ev, paste_no(c))) { clip_path[0] = 0; return; }
        if (rect_contains(paste_bar(c), ev->x, ev->y)) return;
    }
    rect_t area = list_rect(c);
    scroll_event(&sc, ev, area);
    if (ev->type == EV_POINTER_DOWN) {
        press_i = row_at(c, ev->x, ev->y);
        press_t = now_s();
        press_done = 0;
        press_x = ev->x;
        press_y = ev->y;
    } else if (ev->type == EV_POINTER_MOVE) {
        if (abs(ev->x - press_x) > DP(16) || abs(ev->y - press_y) > DP(16)) press_i = -1;
    } else if (ev->type == EV_POINTER_UP) {
        int i = press_i;
        press_i = -1;
        if (press_done || sc.moved || i < 0 || row_at(c, ev->x, ev->y) != i) return;
        sel = i;
        if (ev->x > c.x + c.w - DP(100)) modal = M_ACTIONS; /* "⋮" */
        else open_entry(i, c);
    }
}

static int tick(void) {
    int r = 0;
    if (press_i >= 0 && !press_done && !sc.moved && now_s() - press_t > 0.5) {
        press_done = 1;
        sel = press_i;
        modal = M_ACTIONS;
        r = 1;
    }
    if (modal == M_INPUT) r |= te_tick(&in_te);
    if (view == V_TEXT) r |= te_tick(&tte);
    if (view == V_LIST) r |= scroll_tick(&sc, nents * ROW_H + DP(40));
    return r;
}

static int wants_keyboard(void) { return modal == M_INPUT || (view == V_TEXT && !txt_ro && tte.focused); }

static void open_app(void) {
    media_dir(root, sizeof(root));
    mkdirs(root);
    sort_mode = prefs_get_int("files_sort", 0) % 3;
    if (view == V_LIST) reload();
    const char *t = getenv("NUR_FILES_PATH"); /* sinov uchun */
    if (t) { snprintf(rel, sizeof(rel), "%s", t); reload(); }
}

static void close_app(void) {
    if (view == V_TEXT && txt_dirty) save_text();
}

const app_t app_files = {
    .id = "files", .title = "Fayllar",
    .c1 = RGB(90, 170, 255), .c2 = RGB(40, 110, 235),
    .icon = app_icon, .open = open_app, .close = close_app, .draw = draw, .event = event, .tick = tick,
    .wants_keyboard = wants_keyboard, .perms = PERM_STORAGE,
};
