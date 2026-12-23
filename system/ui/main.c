/* Nur OS — "shell": tizimning grafik qobig'i.
 *
 * Bosh ekran, ilovalarni ochish/yopish, holat paneli va ishora (gesture)
 * boshqaruvi. Ekranga DRM/KMS orqali chizadi, kiritishni /dev/input'dan oladi.
 *
 * Kompozitor: har bir ilova alohida jarayonda (apphost) ishlaydi va umumiy
 * xotiradagi buferga chizadi; shell tayyor kadrlarni ekranga joylaydi
 * (protokol: ipc.h). Ilova yiqilsa — shell ishlashda davom etadi.
 *
 * Test rejimi (ekransiz):  shell --snapshot out.ppm [--open ID] [--tap X,Y] [--text MATN]
 *                          [--panel] [--notify MATN] [--dark] [--wait SONIYA]
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "../pkg/pkgfmt.h"
#include "apps.h"
#include "display.h"
#include "audio.h"
#include "runtime.h"
#include "ipc.h"
#include "keyboard.h"
#include "net.h"
#include "notify.h"
#include "perms.h"
#include "pkgdb.h"
#include "prefs.h"
#include "repo.h"
#include "shell/lock.h"
#include "sysinfo.h"
#include "ui.h"

/* Bosh ekrandagi ilovalar: ichki ilovalar + /data/pkg dan o'rnatilganlar. */
#define MAX_APPS 48
static const app_t *apps[MAX_APPS];
static int napps;
#define NAPPS napps
static pkg_app_t installed[PKGDB_MAX];
static int ninstalled;
static long long pkg_stamp = -1;

static int W, H;
static surface_t *frame, *wallpaper, *layer;
static const app_t *current;      /* ochiq ilova yoki NULL (bosh ekran) */
static const app_t *closing;      /* yopilayotgan ilova (animatsiya) */
static double anim_start = -1;    /* animatsiya boshlangan vaqt */
static int anim_opening;
#define ANIM_TIME 0.26

static double now_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

static int status_h(void) { return DP(56); }
static int gesture_h(void) { return DP(48); }

/* ---------- Bosh ekran ---------- */
static void build_wallpaper(void) {
    wallpaper = surface_create(W, H);
    gfx_vgradient(wallpaper, rect_make(0, 0, W, H), RGB(18, 22, 58), RGB(62, 28, 92));
    /* Yumshoq yorug'lik dog'lari */
    gfx_shadow(wallpaper, rect_make(-W / 4, H / 10, W * 3 / 4, W * 3 / 4), W, W / 2, RGBA(70, 110, 255, 90));
    gfx_shadow(wallpaper, rect_make(W / 2, H / 2, W * 3 / 4, W * 3 / 4), W, W / 2, RGBA(255, 90, 150, 70));
    gfx_shadow(wallpaper, rect_make(W / 6, H * 3 / 4, W / 2, W / 2), W, W / 3, RGBA(255, 170, 60, 45));
}

typedef struct { int cols, icon, cell_w, cell_h, x0, y0; } grid_t;

static grid_t home_grid(void) {
    grid_t g;
    g.cols = 4;
    g.icon = DP(120);
    g.cell_w = (W - DP(48)) / g.cols;
    g.cell_h = g.icon + DP(76);
    g.x0 = DP(24);
    g.y0 = DP(660);
    return g;
}

/* Bosh ekran sahifalari: 0-sahifada soat va tizim kartasi ostida, keyingilarida yuqoridan.
 * Yonga surib almashtiriladi; pastda sahifa nuqtalari. */
static int home_page, home_down, home_drag;
static float home_dx; /* surish / animatsiya siljishi, px */

static int page_rows(const grid_t *g, int page, int *y0) {
    int y = page == 0 ? g->y0 : status_h() + DP(72);
    int rows = (H - gesture_h() - DP(52) - y) / g->cell_h;
    if (rows < 1) rows = 1;
    if (y0) *y0 = y;
    return rows;
}

static int home_pages(void) {
    grid_t g = home_grid();
    int left = NAPPS, p = 0;
    while (left > 0 && p < 64) left -= g.cols * page_rows(&g, p++, NULL);
    return p < 1 ? 1 : p;
}

static rect_t icon_rect(const grid_t *g, int i) {
    int page = 0, y0 = g->y0;
    for (; page < 64; page++) {
        int cap = g->cols * page_rows(g, page, &y0);
        if (i < cap) break;
        i -= cap;
    }
    int col = i % g->cols, row = i / g->cols;
    int xo = (page - home_page) * W + (int)home_dx;
    return rect_make(xo + g->x0 + col * g->cell_w + (g->cell_w - g->icon) / 2, y0 + row * g->cell_h, g->icon, g->icon);
}

static int home_tick(void) {
    if (home_drag || home_dx == 0) return 0;
    home_dx *= 0.72f;
    if (fabsf(home_dx) < 1.0f || !ui_animations()) home_dx = 0;
    return 1;
}

/* 1 — hodisa sahifa surishga ishlatildi. */
static int home_swipe(const event_t *ev) {
    int pages = home_pages();
    if (pages > 1 && home_page >= pages) home_page = pages - 1;
    if (ev->type == EV_POINTER_DOWN) { home_down = 1; home_drag = 0; return 0; }
    if (ev->type == EV_POINTER_MOVE && home_down) {
        int dx = ev->x - ptr.start_x, dy = ev->y - ptr.start_y;
        if (!home_drag && pages > 1 && abs(dx) > DP(24) && abs(dx) > abs(dy)) home_drag = 1;
        if (!home_drag) return 0;
        float d = (float)dx;
        if ((home_page == 0 && d > 0) || (home_page == pages - 1 && d < 0)) d *= 0.3f;
        home_dx = d;
        return 1;
    }
    if (ev->type == EV_POINTER_UP && home_down) {
        home_down = 0;
        if (!home_drag) return 0;
        home_drag = 0;
        int np = home_page;
        if (home_dx < -W / 6 && np < pages - 1) np++;
        else if (home_dx > W / 6 && np > 0) np--;
        home_dx += (float)((np - home_page) * W);
        home_page = np;
        return 1;
    }
    return 0;
}

static void draw_home(surface_t *s) {
    surface_copy(s, wallpaper);
    gfx_reset_clip(s);
    uint32_t white = RGB(255, 255, 255);

    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    char buf[64];
    int x0 = (int)home_dx - home_page * W; /* 0-sahifa siljishi */
    snprintf(buf, sizeof(buf), "%02d:%02d", tm.tm_hour, tm.tm_min);
    text_draw_in(s, FONT_LIGHT, DP(168), rect_make(x0, DP(110), W, DP(200)), ALIGN_CENTER, white, buf);
    snprintf(buf, sizeof(buf), "%s, %d-%s", uz_weekdays[tm.tm_wday], tm.tm_mday, uz_months[tm.tm_mon]);
    text_draw_in(s, FONT_MEDIUM, DP(30), rect_make(x0, DP(300), W, DP(44)), ALIGN_CENTER, WITH_ALPHA(white, 220), buf);

    /* Tizim kartasi */
    rect_t card = rect_make(x0 + DP(32), DP(410), W - DP(64), DP(180));
    gfx_fill_rrect(s, card, DP(36), RGBA(255, 255, 255, 34));
    static float cpu;
    static time_t last;
    if (t != last) { cpu = sys_cpu_usage(); last = t; }
    meminfo_t m = { 0 };
    sys_meminfo(&m);
    float mem = m.total_kb ? (float)(m.total_kb - m.available_kb) / m.total_kb : 0;
    int half = (card.w - DP(84)) / 2;
    const char *labels[2] = { "Protsessor", "Xotira" };
    float vals[2] = { cpu, mem };
    uint32_t cols[2] = { RGB(120, 170, 255), RGB(255, 150, 200) };
    for (int i = 0; i < 2; i++) {
        int x = card.x + DP(28) + i * (half + DP(28));
        text_draw(s, FONT_MEDIUM, DP(24), x, card.y + DP(28), WITH_ALPHA(white, 200), labels[i]);
        snprintf(buf, sizeof(buf), "%d%%", (int)(vals[i] * 100 + 0.5f));
        text_draw(s, FONT_SEMIBOLD, DP(44), x, card.y + DP(64), white, buf);
        ui_progress(s, rect_make(x, card.y + DP(136), half, DP(12)), vals[i], cols[i], RGBA(255, 255, 255, 50));
    }

    /* Ilovalar */
    grid_t g = home_grid();
    for (int i = 0; i < NAPPS; i++) {
        rect_t r = icon_rect(&g, i);
        if (r.x + r.w + DP(40) < 0 || r.x - DP(40) > W) continue;
        int pressed = !current && !home_drag && ui_pressed(r);
        if (pressed) r = rect_inset(r, DP(6));
        ui_app_icon(s, apps[i], r);
        rect_t label = rect_make(r.x - DP(30), icon_rect(&g, i).y + g.icon + DP(10), r.w + DP(60), DP(40));
        text_draw_in(s, FONT_MEDIUM, DP(23), label, ALIGN_CENTER, white, apps[i]->title);
    }
    int pages = home_pages();
    if (pages > 1) {
        float gap = DP(28), cx0 = W * 0.5f - (pages - 1) * gap / 2, cy = H - gesture_h() - DP(26);
        float pos = home_page - home_dx / W; /* nuqta silliq siljiydi */
        for (int p = 0; p < pages; p++) gfx_fill_circle(s, cx0 + p * gap, cy, DP(7), RGBA(255, 255, 255, 90));
        if (pos < 0) pos = 0;
        if (pos > pages - 1) pos = (float)(pages - 1);
        gfx_fill_circle(s, cx0 + pos * gap, cy, DP(7), white);
    }

    ui_status_bar(s, status_h(), white);
}

/* ---------- Ilova jarayonlari (kompozitor) ---------- */
#define APPHOST "/system/bin/apphost"

typedef struct {
    const app_t *app;          /* qaysi ilova (bo'sh joy — NULL) */
    pid_t pid;
    int sock;
    uint32_t *shm;
    surface_t *cache;          /* oxirgi tayyor kadr */
    int has_frame;
    int wants_kbd, sent_kbd, sent_dark, sent_anim;
    int done_pending;          /* FRAME_DONE yuborilmagan (ilova fonda) */
    audio_ring_t *aring;       /* ovoz halqasi (fd 5, mikserga ulangan) */
} remote_t;

static remote_t remotes[32];
static int use_remote;          /* 1 — ilovalar alohida jarayonlarda */

#define NREMOTES ((int)(sizeof(remotes) / sizeof(remotes[0])))

static remote_t *remote_of(const app_t *a) {
    if (!use_remote || !a) return NULL;
    for (int i = 0; i < NREMOTES; i++)
        if (remotes[i].app == a) return &remotes[i];
    for (int i = 0; i < NREMOTES; i++)
        if (!remotes[i].app && remotes[i].pid <= 0) {
            remotes[i].app = a;
            remotes[i].has_frame = 0;
            return &remotes[i];
        }
    return NULL;
}

/* Ilovaning uid'i: o'rnatilganlarda manifestdan, ichkilarda tartib raqamidan. */
static int app_uid(const app_t *a) {
    if (a->uid) return a->uid;
    for (int i = 0; i < nur_app_count; i++)
        if (nur_apps[i] == a) return sandbox_uid(i);
    return -1;
}

/* Ilova haqiqatda oladigan ruxsatlar: so'ralgan + foydalanuvchi ruxsat bergan. */
static unsigned effective_perms(const app_t *a) {
    unsigned p = a->perms;
    if (a->exec) p &= PERM_USER_MASK; /* paketlarga tizim ruxsatlari berilmaydi */
    if ((p & PERM_INTERNET) && perm_get(a->id, PERM_INTERNET) != 1) p &= ~(unsigned)PERM_INTERNET;
    return p;
}

static void remote_send(remote_t *r, ipc_msg_t *m) {
    if (r->pid > 0) send(r->sock, m, sizeof(*m), MSG_NOSIGNAL | MSG_DONTWAIT);
}

static rect_t content_for(int kbd) {
    return rect_make(0, status_h(), W, H - status_h() - gesture_h() - (kbd ? kbd_height() : 0));
}

static void remote_configure(remote_t *r) {
    rect_t c = content_for(r->wants_kbd);
    ipc_msg_t m = { .type = MSG_CONFIGURE, .a = W, .b = H, .rx = c.x, .ry = c.y, .rw = c.w, .rh = c.h,
                    .dark = theme.dark, .anim = ui_animations() };
    r->sent_kbd = r->wants_kbd;
    r->sent_dark = theme.dark;
    r->sent_anim = ui_animations();
    remote_send(r, &m);
}

static int remote_start(const app_t *a, remote_t *r) {
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) < 0) return -1;
    int mfd = memfd_create(a->id, MFD_CLOEXEC);
    size_t size = (size_t)W * H * 4;
    if (mfd < 0 || ftruncate(mfd, (off_t)size) < 0) { close(sv[0]); close(sv[1]); if (mfd >= 0) close(mfd); return -1; }
    void *mem = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, mfd, 0);
    if (mem == MAP_FAILED) { close(sv[0]); close(sv[1]); close(mfd); return -1; }
    /* Ovoz halqasi: alohida memfd (ilova faqat shu xotiraga yozadi) */
    int afd = memfd_create("audio", MFD_CLOEXEC);
    audio_ring_t *aring = NULL;
    if (afd >= 0 && ftruncate(afd, (off_t)AUDIO_RING_SIZE) == 0) {
        void *am = mmap(NULL, AUDIO_RING_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, afd, 0);
        if (am != MAP_FAILED) aring = am;
    }
    if (aring) { aring->rate = 44100; aring->volume = 1000; }
    pid_t pid = fork();
    if (pid == 0) {
        /* fd 3 — soket, fd 4 — umumiy xotira, fd 5 — ovoz (avval yuqori raqamlarga ko'chiramiz) */
        int s2 = fcntl(sv[1], F_DUPFD, 10), m2 = fcntl(mfd, F_DUPFD, 10);
        int a2 = (aring && afd >= 0) ? fcntl(afd, F_DUPFD, 10) : -1;
        dup2(s2, IPC_SOCK_FD);
        dup2(m2, IPC_SHM_FD);
        if (a2 >= 0) dup2(a2, IPC_AUDIO_FD);
        /* Cheklovlar: alohida uid, shaxsiy papka, ruxsatlar, seccomp (sandbox.c) */
        if (sandbox_enter(a->id, app_uid(a), effective_perms(a)) < 0) _exit(126);
        if (a->exec) { /* paketdagi resurslar: <exec papkasi>/res (res.h) */
            char rd[400];
            const char *sl = strrchr(a->exec, '/');
            snprintf(rd, sizeof(rd), "%.*s/res", sl ? (int)(sl - a->exec) : 0, a->exec);
            setenv("NUR_APP_RES", rd, 1);
            execl(a->exec, a->id, (char *)NULL);
        }
        else execl(APPHOST, a->id, a->id, (char *)NULL);
        _exit(127);
    }
    close(sv[1]);
    close(mfd);
    if (afd >= 0) close(afd);
    if (pid < 0) {
        close(sv[0]);
        munmap(mem, size);
        if (aring) munmap(aring, AUDIO_RING_SIZE);
        return -1;
    }
    r->aring = aring;
    if (aring) mixer_add(aring);
    r->pid = pid;
    r->sock = sv[0];
    r->shm = mem;
    if (!r->cache) r->cache = surface_create(W, H);
    r->has_frame = 0;
    r->wants_kbd = 0;
    r->done_pending = 0;
    remote_configure(r);
    fprintf(stderr, "shell: %s ilovasi ishga tushdi (pid %d)\n", a->id, pid);
    return 0;
}

/* ---------- Media sessiya ("hozir yangramoqda") ---------- */
static struct {
    const app_t *app;   /* NULL — shell ichidagi ilova (NUR_INPROC / rasm rejimi) */
    int state, permille;
    char title[64], artist[96];
} media;

static void media_sync_lock(void) {
    lock_media.active = media.state != MEDIA_NONE;
    lock_media.playing = media.state == MEDIA_PLAYING;
    lock_media.permille = media.permille;
    snprintf(lock_media.title, sizeof(lock_media.title), "%s", media.title);
    snprintf(lock_media.artist, sizeof(lock_media.artist), "%s", media.artist);
}

static void media_set(const app_t *a, const char *title, const char *artist, int state, int permille) {
    media.app = a;
    media.state = state == MEDIA_PLAYING || state == MEDIA_PAUSED ? state : MEDIA_NONE;
    media.permille = permille < 0 ? 0 : permille > 1000 ? 1000 : permille;
    snprintf(media.title, sizeof(media.title), "%s", title);
    snprintf(media.artist, sizeof(media.artist), "%s", artist);
    media_sync_lock();
}

static void inproc_media_hook(const char *title, const char *artist, int state, int permille) {
    media_set(NULL, title, artist, state, permille);
}

static void remote_send(remote_t *r, ipc_msg_t *m);
static remote_t *remote_of(const app_t *a);

static void media_command(int cmd) {
    if (media.state == MEDIA_NONE) return;
    if (media.app) {
        remote_t *r = remote_of(media.app);
        if (r && r->pid > 0) {
            ipc_msg_t m = { .type = MSG_MEDIA_CMD, .a = cmd };
            remote_send(r, &m);
        }
        return;
    }
    for (int i = 0; i < nur_app_count; i++)
        if (nur_apps[i]->media) nur_apps[i]->media(cmd);
}

static void remote_stop(remote_t *r) {
    if (media.app && media.app == r->app) media_set(NULL, "", "", MEDIA_NONE, 0);
    if (r->aring) {
        mixer_remove(r->aring); /* mikser endi tegmaydi — xotirani bo'shatish xavfsiz */
        munmap(r->aring, AUDIO_RING_SIZE);
        r->aring = NULL;
    }
    if (r->sock > 0) close(r->sock);
    if (r->shm) munmap(r->shm, (size_t)W * H * 4);
    r->app = NULL;
    r->pid = 0;
    r->sock = -1;
    r->shm = NULL;
    r->has_frame = 0;
}

/* ---------- Paket menejeri (pkg) ishlari ---------- */
#define PKG_BIN "/system/bin/pkg"

typedef struct { pid_t pid; int fd; char out[512]; int len; char file[320]; } pkg_job_t;
static pkg_job_t pkg_jobs[4];

static void run_pkg(const char *cmd, const char *arg) {
    pkg_job_t *j = NULL;
    for (int i = 0; i < 4; i++)
        if (pkg_jobs[i].pid <= 0) { j = &pkg_jobs[i]; break; }
    int pfd[2];
    if (!j || pipe2(pfd, O_CLOEXEC) < 0) { notify_post("Ilovalar", "Hozir bajarib boʻlmaydi, keyinroq urinib koʻring"); return; }
    pid_t pid = fork();
    if (pid == 0) {
        dup2(pfd[1], 1);
        execl(PKG_BIN, "pkg", cmd, arg, (char *)NULL);
        printf("pkg topilmadi\n");
        _exit(127);
    }
    close(pfd[1]);
    if (pid < 0) { close(pfd[0]); return; }
    fcntl(pfd[0], F_SETFL, O_NONBLOCK);
    j->pid = pid;
    j->fd = pfd[0];
    j->len = 0;
    /* o'rnatish fayli ishdan keyin o'chiriladi (Do'kon shu orqali tugaganini biladi) */
    snprintf(j->file, sizeof(j->file), "%s", strcmp(cmd, "install") ? "" : arg);
    fprintf(stderr, "shell: pkg %s %s (pid %d)\n", cmd, arg, pid);
}

static void pkg_job_read(pkg_job_t *j) {
    ssize_t n;
    while (j->fd >= 0 && (n = read(j->fd, j->out + j->len, sizeof(j->out) - 1 - (size_t)j->len)) > 0) j->len += (int)n;
    j->out[j->len] = 0;
}

/* pkg tugadi: natijaning oxirgi qatorini bildirishnoma qilib ko'rsatamiz. */
static int pkg_job_done(pid_t pid) {
    for (int i = 0; i < 4; i++) {
        pkg_job_t *j = &pkg_jobs[i];
        if (j->pid != pid) continue;
        pkg_job_read(j);
        close(j->fd);
        j->fd = -1;
        j->pid = 0;
        if (j->file[0]) { unlink(j->file); j->file[0] = 0; }
        while (j->len > 0 && (j->out[j->len - 1] == '\n' || j->out[j->len - 1] == ' ')) j->out[--j->len] = 0;
        char *last = strrchr(j->out, '\n');
        notify_post("Ilovalar", last ? last + 1 : (j->out[0] ? j->out : "Tayyor"));
        pkg_stamp = -1; /* ro'yxatni qayta o'qish */
        return 1;
    }
    return 0;
}

static void remote_kill(remote_t *r) {
    if (r->pid > 0) kill(r->pid, SIGKILL);
}

/* Ilovaning ruxsati o'zgardi — jarayonni qayta ishga tushirish kerak (yangi cheklovlar bilan). */
static void restart_app(const char *id) {
    for (int i = 0; i < NREMOTES; i++)
        if (remotes[i].app && remotes[i].pid > 0 && !strcmp(remotes[i].app->id, id)) remote_kill(&remotes[i]);
}

/* Ilova o'z papkasidagi faylni yuborganini tekshiradi (boshqa joydagi faylni o'rnattirib bo'lmaydi). */
static int path_in_app_dir(const app_t *a, const char *path) {
    char dir[512], real[PATH_MAX];
    sandbox_app_dir(a->id, dir, sizeof(dir));
    if (!realpath(path, real)) return 0;
    size_t n = strlen(dir);
    return strncmp(real, dir, n) == 0 && real[n] == '/';
}

/* Ilovadan kelgan xabarlarni o'qiydi. Ekran yangilanishi kerak bo'lsa 1. */
static void alert_from(const app_t *a);

static int remote_read(const app_t *a, remote_t *r) {
    int changed = 0;
    static ipc_big_t big;
    ipc_msg_t m;
    ssize_t n;
    while (r->pid > 0 && (n = recv(r->sock, &big, sizeof(big), MSG_DONTWAIT)) >= (ssize_t)sizeof(m)) {
        m = big.m;
        switch (m.type) {
        case MSG_CLIP_SET: {
            int len = (int)(n - (ssize_t)sizeof(m));
            if (len > m.a) len = m.a;
            ui_clip_store(big.data, len);
            break;
        }
        case MSG_WIFI: {
            int len = (int)(n - (ssize_t)sizeof(m));
            if (len > m.a) len = m.a;
            if (len < 0 || len > 1000) break;
            char cmd[1024];
            memcpy(cmd, big.data, (size_t)len);
            cmd[len] = 0;
            if (!(a->perms & PERM_SYSTEM) || a->exec) {
                notify_post(a->title, "Bu amal uchun ruxsat yoʻq");
                changed = 1;
            } else if (wifi_send(cmd) < 0) {
                fprintf(stderr, "shell: wifid buyrug'i yuborilmadi\n");
            }
            break;
        }
        case MSG_LOCK:
            if (!(a->perms & PERM_SYSTEM) || a->exec) {
                notify_post(a->title, "Bu amal uchun ruxsat yoʻq");
            } else if (m.a == LOCK_OP_SET || m.a == LOCK_OP_REMOVE) {
                lock_setup(m.a);
            }
            changed = 1;
            break;
        case MSG_CLIP_GET:
            if (a == current) { /* fondagi ilova buferni o'qiy olmaydi */
                static ipc_big_t out;
                memset(&out.m, 0, sizeof(out.m));
                out.m.type = MSG_CLIP_DATA;
                const char *t = ui_clip_text();
                out.m.a = (int)strlen(t);
                memcpy(out.data, t, (size_t)out.m.a);
                send(r->sock, &out, sizeof(out.m) + (size_t)out.m.a, MSG_NOSIGNAL | MSG_DONTWAIT);
            }
            break;
        case MSG_COMMIT: {
            int y0 = status_h(), y1 = H - gesture_h();
            memcpy(r->cache->px + (size_t)y0 * W, r->shm + (size_t)y0 * W, (size_t)(y1 - y0) * W * 4);
            r->has_frame = 1;
            r->wants_kbd = m.a;
            if (r->wants_kbd != r->sent_kbd) remote_configure(r);
            if (a == current) {
                ipc_msg_t d = { .type = MSG_FRAME_DONE };
                remote_send(r, &d);
            } else {
                r->done_pending = 1; /* fonda — keyingi kadr kerak emas */
            }
            changed = 1;
            break;
        }
        case MSG_NOTIFY:
            notify_post(m.text, m.text2);
            changed = 1;
            break;
        case MSG_SET_PREF:
            m.text[sizeof(m.text) - 1] = 0;
            if (!strncmp(m.text, PREF_SECURE_PREFIX, strlen(PREF_SECURE_PREFIX)) && (!(a->perms & PERM_SYSTEM) || a->exec)) {
                notify_post(a->title, "Bu amal uchun ruxsat yoʻq");
                changed = 1;
                break;
            }
            prefs_set_int(m.text, m.a);
            if (!strcmp(m.text, "dark_mode")) theme_set(m.a);
            changed = 1;
            break;
        case MSG_SYSTEM:
            if (!(a->perms & PERM_SYSTEM)) {
                fprintf(stderr, "shell: %s ilovasida tizim ruxsati yo'q — so'rov rad etildi\n", a->id);
                notify_post(a->title, "Bu amal uchun ruxsat yoʻq");
                changed = 1;
            } else if (m.a == SYS_REQ_REBOOT) {
                ui_request_reboot();
            } else if (m.a == SYS_REQ_POWEROFF) {
                ui_request_poweroff();
            }
            break;
        case MSG_SET_PERM:
        case MSG_UNINSTALL:
            m.text[sizeof(m.text) - 1] = 0;
            if (!(a->perms & PERM_SYSTEM) || a->exec) {
                notify_post(a->title, "Bu amal uchun ruxsat yoʻq");
            } else if (m.type == MSG_SET_PERM) {
                perm_set(m.text, (unsigned)m.a, m.b);
                restart_app(m.text);
            } else {
                run_pkg("remove", m.text);
            }
            changed = 1;
            break;
        case MSG_ALERT:
            if (a->bg && !a->exec) alert_from(a);
            changed = 1;
            break;
        case MSG_MEDIA:
            m.text[sizeof(m.text) - 1] = 0;
            m.text2[sizeof(m.text2) - 1] = 0;
            /* boshqa ilova o'ynayotgan bo'lsa, faqat u to'xtagach yangisi egallaydi */
            if (media.state == MEDIA_PLAYING && media.app && media.app != a && m.a != MEDIA_PLAYING) break;
            if (m.a == MEDIA_NONE && media.app != a) break;
            media_set(a, m.text, m.text2, m.a, m.b);
            changed = 1;
            break;
        case MSG_INSTALL:
            m.text2[sizeof(m.text2) - 1] = 0;
            if (!(a->perms & PERM_INSTALL) || a->exec) notify_post(a->title, "Bu amal uchun ruxsat yoʻq");
            else if (!path_in_app_dir(a, m.text2)) notify_post(a->title, "Paket fayli notoʻgʻri joyda");
            else run_pkg("install", m.text2);
            changed = 1;
            break;
        }
    }
    return changed;
}

/* ---------- Yangilanishlar (yuklangandan 90 s keyin, so'ng har 6 soatda) ----------
 * Indeks imzosi tekshiriladi. "Avtomatik yangilash" yoqilgan bo'lsa (Sozlamalar → Ilovalar),
 * yangi versiyalar navbat bilan /data/system/updates/ ga yuklanib, SHA-256 indeksdagi bilan
 * solishtiriladi va pkg orqali o'rnatiladi (pkg imzo, muallif kaliti va versiyani yana tekshiradi).
 * Hozir ochiq turgan ilova yangilanmaydi — keyingi tekshiruvda. O'chirilgan bo'lsa faqat bildirishnoma. */
static repo_item_t upd_items[REPO_MAX];
static int upd_n, upd_next = -1; /* upd_next — navbatdagi element, -1 — navbat yo'q */
static fetch_t upd_dl;
static char upd_path[320];

static int pkg_job_running(void) {
    for (int i = 0; i < 4; i++)
        if (pkg_jobs[i].pid > 0) return 1;
    return 0;
}

static void auto_update_step(void) {
    if (upd_dl.busy) {
        if (!fetch_poll(&upd_dl)) return;
    } else if (upd_path[0]) {
        fetch_poll(&upd_dl);
    }
    if (upd_path[0] && !upd_dl.busy) { /* yuklash tugadi */
        repo_item_t *it = &upd_items[upd_next];
        char sha[65] = "";
        if (upd_dl.status == 200 && pkg_file_sha256(upd_path, sha) == 0 && !strcmp(sha, it->sha256)) {
            fprintf(stderr, "shell: avtomatik yangilash: %s %s\n", it->id, it->version);
            run_pkg("install", upd_path); /* fayl ish tugagach o'chiriladi */
        } else {
            fprintf(stderr, "shell: %s yuklanmadi yoki SHA-256 mos emas (HTTP %d %s)\n", it->id, upd_dl.status,
                    upd_dl.err);
            unlink(upd_path);
        }
        upd_path[0] = 0;
        upd_next++;
        return;
    }
    if (upd_next < 0 || pkg_job_running()) return;
    for (; upd_next < upd_n; upd_next++) {
        repo_item_t *it = &upd_items[upd_next];
        int cur = pkgdb_version(it->id);
        if (cur < 0 || cur >= it->vcode || !it->sha256[0]) continue;
        if (current && !strcmp(current->id, it->id)) continue; /* foydalanuvchi hozir ishlatmoqda */
        size_t fl = strlen(it->file);
        if (fl < 8 || strchr(it->file, '/') || it->file[0] == '.' || strcmp(it->file + fl - 7, ".nurpkg")) continue;
        char dir[256], url[384];
        snprintf(dir, sizeof(dir), "%s/system/updates", data_dir());
        mkdir(dir, 0700);
        snprintf(upd_path, sizeof(upd_path), "%s/%s", dir, it->file);
        repo_file_url(it->file, url, sizeof(url));
        fetch_download(&upd_dl, url, upd_path);
        return;
    }
    upd_next = -1; /* navbat tugadi */
}

static void update_check(void) {
    static fetch_t f, fs;
    static time_t next;
    static int notified = -1, got_f, got_s;
    time_t now = time(NULL);
    auto_update_step();
    if (!next) next = now + 90;
    if (now >= next && !f.busy && !fs.busy && upd_next < 0) {
        char url[384];
        repo_file_url("index.txt", url, sizeof(url));
        fetch_start(&f, url);
        got_f = got_s = 0;
        next = now + 6 * 3600;
    }
    if (fetch_poll(&f)) {
        got_f = 1;
        if (f.status == 200) { /* imzo — indeksdan keyin */
            char url[384];
            repo_file_url("index.txt.sig", url, sizeof(url));
            fetch_start(&fs, url);
        } else got_s = 1;
    }
    got_s |= fetch_poll(&fs);
    if (!got_f || !got_s) return;
    got_f = got_s = 0;
    char verr[96];
    if (f.status == 200 && repo_verify(f.body, fs.status == 200 ? fs.body : NULL, NULL, 0, verr, sizeof(verr)) < 0)
        fprintf(stderr, "shell: ombor indeksi rad etildi: %s\n", verr);
    else if (f.status == 200) {
        upd_n = repo_parse(f.body, upd_items, REPO_MAX);
        int up = repo_updates(upd_items, upd_n);
        if (up > 0 && prefs_get_int(PREF_AUTO_UPDATE, 1)) {
            upd_next = 0; /* fonda o'rnatish; har biri tugaganda pkg natijasi bildirishnoma bo'ladi */
        } else if (up > 0 && up != notified) {
            char msg[96];
            snprintf(msg, sizeof(msg), "%d ta ilova uchun yangilanish bor — Doʻkonni oching", up);
            notify_post("Doʻkon", msg);
        }
        notified = up;
    }
}

/* ---------- Ilovalar ro'yxati ---------- */
static void go_home(void);

/* Ichki ilovalar + o'rnatilganlar. /data/pkg o'zgargan bo'lsa qayta o'qiydi; o'zgarsa 1. */
static int apps_refresh(void) {
    long long st = use_remote ? pkgdb_stamp() : 0;
    if (st == pkg_stamp && napps) return 0;
    pkg_stamp = st;
    /* O'rnatilgan ilovalarning jarayonlari eski fayldan ishlayotgan bo'lishi mumkin — to'xtatamiz. */
    for (int i = 0; i < NREMOTES; i++) {
        remote_t *r = &remotes[i];
        if (!r->app || !r->app->exec) continue;
        if (current == r->app) { current = NULL; closing = NULL; anim_start = -1; }
        if (r->pid > 0) {
            kill(r->pid, SIGKILL);
            waitpid(r->pid, NULL, 0);
        }
        remote_stop(r);
    }
    if (current && current->exec) { current = NULL; closing = NULL; }
    napps = 0;
    for (int i = 0; i < nur_app_count && napps < MAX_APPS; i++) apps[napps++] = nur_apps[i];
    ninstalled = use_remote ? pkgdb_load(installed, PKGDB_MAX) : 0;
    for (int i = 0; i < ninstalled && napps < MAX_APPS; i++) apps[napps++] = &installed[i].app;
    return 1;
}

/* ---------- Ilova qatlami ---------- */
static int kbd_on(void) {
    remote_t *r = remote_of(current);
    if (r) return r->wants_kbd;
    return current && current->wants_keyboard && current->wants_keyboard();
}
static rect_t kbd_rect(void) { return rect_make(0, H - gesture_h() - kbd_height(), W, kbd_height()); }
static uint32_t kbd_bg(void) { return theme.dark ? RGB(22, 24, 31) : RGB(214, 217, 226); }

static rect_t app_content(void) {
    int h = H - status_h() - gesture_h() - (kbd_on() ? kbd_height() : 0);
    return rect_make(0, status_h(), W, h);
}

static void draw_app(surface_t *s, const app_t *a) {
    gfx_reset_clip(s);
    gfx_fill_rect(s, rect_make(0, 0, W, H), theme.bg);
    rect_t c = a == current ? app_content() : rect_make(0, status_h(), W, H - status_h() - gesture_h());
    remote_t *r = remote_of(a);
    if (r) {
        /* Ilova jarayonining oxirgi kadri */
        if (r->has_frame) {
            int y0 = status_h(), y1 = H - gesture_h() - (a == current && kbd_on() ? kbd_height() : 0);
            for (int y = y0; y < y1; y++)
                memcpy(s->px + (size_t)y * s->stride, r->cache->px + (size_t)y * W, (size_t)W * 4);
        } else {
            text_draw_in(s, FONT_REGULAR, DP(28), c, ALIGN_CENTER, theme.text2, "Yuklanmoqda...");
        }
    } else {
        gfx_set_clip(s, c);
        a->draw(s, c);
    }
    gfx_reset_clip(s);
    if (a == current && kbd_on()) {
        gfx_fill_rect(s, rect_make(0, H - gesture_h(), W, gesture_h()), kbd_bg());
        kbd_draw(s, kbd_rect());
    }
    ui_status_bar(s, status_h(), theme.text);
    /* Pastki ishora chizig'i: bosish yoki yuqoriga surish — bosh ekranga */
    gfx_fill_rrect(s, rect_make((W - DP(150)) / 2, H - gesture_h() / 2 - DP(5), DP(150), DP(10)), DP(5),
                   WITH_ALPHA(theme.text, 160));
}

/* src qatlamini dst ustiga alpha (0..1), vertikal siljish va masshtab bilan qo'yadi. */
static void composite(surface_t *dst, const surface_t *src, float alpha, int dy, float scale) {
    uint32_t a = (uint32_t)(alpha * 255);
    if (a == 0) return;
    float cx = W * 0.5f, cy = H * 0.5f;
    for (int y = 0; y < H; y++) {
        int sy = (int)((y - dy - cy) / scale + cy);
        if (sy < 0 || sy >= H) continue;
        uint32_t *d = dst->px + (size_t)y * dst->stride;
        const uint32_t *sp = src->px + (size_t)sy * src->stride;
        for (int x = 0; x < W; x++) {
            int sx = scale == 1.0f ? x : (int)((x - cx) / scale + cx);
            if (sx < 0 || sx >= W) continue;
            uint32_t sv = sp[sx], dv = d[x];
            if (a >= 255) { d[x] = sv; continue; }
            uint32_t ia = 255 - a;
            uint32_t rb = (((sv & 0xFF00FF) * a + (dv & 0xFF00FF) * ia) >> 8) & 0xFF00FF;
            uint32_t g = (((sv & 0x00FF00) * a + (dv & 0x00FF00) * ia) >> 8) & 0x00FF00;
            d[x] = 0xFF000000u | rb | g;
        }
    }
}

static float ease_out(float t) { return 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t); }

static int animating(void) { return anim_start >= 0; }

/* ---------- Ruxsat so'rovi ---------- */
static const app_t *perm_ask;     /* ruxsat so'ralayotgan ilova (oyna ochiq) */

typedef struct { rect_t card, icon, deny, allow; } perm_layout_t;

static perm_layout_t perm_layout(void) {
    perm_layout_t l;
    int h = DP(560);
    l.card = rect_make(DP(28), (H - h) / 2, W - DP(56), h);
    l.icon = rect_make((W - DP(112)) / 2, l.card.y + DP(44), DP(112), DP(112));
    int bw = (l.card.w - DP(48) - DP(16)) / 2, by = l.card.y + l.card.h - DP(24) - DP(88);
    l.deny = rect_make(l.card.x + DP(24), by, bw, DP(88));
    l.allow = rect_make(l.deny.x + bw + DP(16), by, bw, DP(88));
    return l;
}

static void draw_perm_dialog(surface_t *s) {
    if (!perm_ask) return;
    gfx_reset_clip(s);
    gfx_fill_rect(s, rect_make(0, 0, W, H), RGBA(0, 0, 0, 140));
    perm_layout_t l = perm_layout();
    gfx_shadow(s, l.card, DP(40), DP(40), RGBA(0, 0, 0, 90));
    gfx_fill_rrect(s, l.card, DP(40), theme.surface);
    ui_app_icon(s, perm_ask, l.icon);
    char buf[128];
    snprintf(buf, sizeof(buf), "«%s»", perm_ask->title);
    text_draw_in(s, FONT_SEMIBOLD, DP(36), rect_make(l.card.x, l.icon.y + l.icon.h + DP(24), l.card.w, DP(50)),
                 ALIGN_CENTER, theme.text, buf);
    text_draw_in(s, FONT_MEDIUM, DP(28), rect_make(l.card.x, l.icon.y + l.icon.h + DP(78), l.card.w, DP(42)),
                 ALIGN_CENTER, theme.text, "internetdan foydalanishga ruxsat soʻrayapti");
    text_wrap(s, FONT_REGULAR, DP(24), rect_make(l.card.x + DP(40), l.icon.y + l.icon.h + DP(140), l.card.w - DP(80), DP(120)),
              DP(34), theme.text2,
              "Ruxsat bersangiz, ilova internetdan maʼlumot olishi va yuborishi mumkin. "
              "Buni keyin Sozlamalar → Ilovalar va ruxsatlar boʻlimida oʻzgartirasiz.",
              3, NULL, NULL);
    ui_button(s, l.deny, "Rad etish", theme.surface2, theme.text, DP(27));
    ui_button(s, l.allow, "Ruxsat berish", theme.accent, RGB(255, 255, 255), DP(27));
}

static void open_app(const app_t *a);

/* Oyna ochiq bo'lsa, hodisani o'zi oladi (1). */
static int perm_handle(const event_t *ev) {
    if (!perm_ask) return 0;
    if (ev->type == EV_KEY_PRESS && (ev->key == KEY_ESC || ev->key == KEY_BACK)) {
        perm_ask = NULL; /* qaror qilinmadi — keyingi safar yana so'raladi */
        return 1;
    }
    perm_layout_t l = perm_layout();
    int allow = ui_tapped(ev, l.allow), deny = ui_tapped(ev, l.deny);
    if (allow || deny) {
        const app_t *a = perm_ask;
        perm_ask = NULL;
        perm_set(a->id, PERM_INTERNET, allow);
        fprintf(stderr, "shell: %s — internet ruxsati %s\n", a->id, allow ? "berildi" : "rad etildi");
        open_app(a);
    }
    return 1;
}

static void open_app(const app_t *a) {
    if ((a->perms & PERM_INTERNET) && perm_get(a->id, PERM_INTERNET) < 0) {
        perm_ask = a; /* avval foydalanuvchidan so'raymiz */
        return;
    }
    remote_t *r = remote_of(a);
    if (r) {
        if (r->pid <= 0 && remote_start(a, r) < 0) {
            notify_post(a->title, "Ilovani ishga tushirib boʻlmadi");
            return;
        }
        ipc_msg_t m = { .type = MSG_OPEN };
        remote_send(r, &m);
        if (r->done_pending) {
            ipc_msg_t d = { .type = MSG_FRAME_DONE };
            remote_send(r, &d);
            r->done_pending = 0;
        }
    } else if (a->open) {
        a->open();
    }
    kbd_reset();
    current = a;
    closing = NULL;
    anim_opening = 1;
    anim_start = ui_animations() ? now_s() : -1;
}

static void go_home(void) {
    if (!current) return;
    remote_t *r = remote_of(current);
    if (r) {
        /* Bosilgan tugmalar "osilib" qolmasligi uchun bosishni bekor qilamiz */
        ipc_msg_t m = { .type = MSG_EVENT, .ev = { .type = EV_POINTER_UP, .x = -10000, .y = -10000 } };
        remote_send(r, &m);
        ipc_msg_t c = { .type = MSG_CLOSE };
        remote_send(r, &c);
    } else if (current->close) {
        current->close();
    }
    kbd_reset();
    closing = ui_animations() ? current : NULL;
    current = NULL;
    anim_opening = 0;
    anim_start = ui_animations() ? now_s() : -1;
}

/* ---------- Tezkor panel (yuqoridan pastga surish) ---------- */
static float panel_pos, panel_target;
static int panel_drag;

static int panel_media(void) { return media.state != MEDIA_NONE; }
static int panel_h(void) { return DP(820) + (panel_media() ? DP(210) : 0); }
static int panel_y(void) { return (int)((panel_pos - 1.0f) * panel_h()); }
static int panel_visible(void) { return panel_pos > 0.001f || panel_drag; }
static int panel_moving(void) { return !panel_drag && fabsf(panel_pos - panel_target) > 0.001f; }

typedef struct { rect_t card, dark, anim, clear, media; int ny; } panel_layout_t;

static panel_layout_t panel_layout(void) {
    panel_layout_t l;
    int y0 = panel_y();
    l.card = rect_make(0, y0, W, panel_h());
    int tw = (W - DP(64) - DP(20)) / 2;
    l.dark = rect_make(DP(32), y0 + DP(220), tw, DP(120));
    l.anim = rect_make(DP(32) + tw + DP(20), y0 + DP(220), tw, DP(120));
    int my = panel_media() ? DP(210) : 0;
    l.media = rect_make(DP(32), y0 + DP(370), W - DP(64), DP(180));
    l.clear = rect_make(W - DP(32) - DP(170), y0 + DP(380) + my, DP(170), DP(56));
    l.ny = y0 + my; /* bildirishnomalar bo'limi siljiydi */
    return l;
}

static void panel_tile(surface_t *s, rect_t r, const char *label, const char *state, int on) {
    uint32_t bg = on ? theme.accent : theme.surface2;
    if (ui_pressed(r)) bg = color_mix(bg, RGB(0, 0, 0), 30);
    gfx_fill_rrect(s, r, DP(30), bg);
    uint32_t fg = on ? RGB(255, 255, 255) : theme.text;
    text_draw(s, FONT_SEMIBOLD, DP(27), r.x + DP(28), r.y + DP(22), fg, label);
    text_draw(s, FONT_REGULAR, DP(23), r.x + DP(28), r.y + DP(64), on ? RGBA(255, 255, 255, 210) : theme.text2, state);
}

static void draw_panel(surface_t *s) {
    if (!panel_visible()) return;
    gfx_fill_rect(s, rect_make(0, 0, W, H), RGBA(0, 0, 0, (int)(150 * panel_pos)));
    panel_layout_t l = panel_layout();
    gfx_shadow(s, l.card, DP(48), DP(40), RGBA(0, 0, 0, 90));
    gfx_fill_rrect(s, rect_make(0, l.card.y - DP(60), W, panel_h() + DP(60)), DP(48), theme.surface);

    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    char buf[64];
    snprintf(buf, sizeof(buf), "%02d:%02d", tm.tm_hour, tm.tm_min);
    text_draw(s, FONT_LIGHT, DP(84), DP(32), l.card.y + DP(56), theme.text, buf);
    snprintf(buf, sizeof(buf), "%s, %d-%s", uz_weekdays[tm.tm_wday], tm.tm_mday, uz_months[tm.tm_mon]);
    text_draw(s, FONT_MEDIUM, DP(26), DP(36), l.card.y + DP(160), theme.text2, buf);

    panel_tile(s, l.dark, "Tungi rejim", theme.dark ? "Yoqilgan" : "Oʻchiq", theme.dark);
    panel_tile(s, l.anim, "Animatsiyalar", ui_animations() ? "Yoqilgan" : "Oʻchiq", ui_animations());

    if (panel_media())
        ui_media_card(s, l.media, media.title, media.artist[0] ? media.artist : "Nomaʼlum ijrochi", media.state == MEDIA_PLAYING,
                      media.permille, theme.bg, theme.text, theme.text2);
    text_draw(s, FONT_SEMIBOLD, DP(22), DP(36), l.ny + DP(392), theme.text2, "BILDIRISHNOMALAR");
    int n = notify_count();
    if (n > 0) text_draw_in(s, FONT_MEDIUM, DP(24), l.clear, ALIGN_RIGHT, theme.accent, "Tozalash");
    if (n == 0)
        text_draw_in(s, FONT_REGULAR, DP(26), rect_make(0, l.ny + DP(500), W, DP(60)), ALIGN_CENTER, theme.text2,
                     "Yangi bildirishnoma yoʻq");
    for (int i = 0; i < n && i < 3; i++) {
        const notification_t *nt = notify_get(i);
        rect_t r = rect_make(DP(32), l.ny + DP(450) + i * DP(104), W - DP(64), DP(92));
        gfx_fill_rrect(s, r, DP(24), theme.bg);
        text_draw(s, FONT_SEMIBOLD, DP(23), r.x + DP(24), r.y + DP(12), theme.text, nt->app);
        text_draw(s, FONT_REGULAR, DP(23), r.x + DP(24), r.y + DP(48), theme.text2, nt->text);
        struct tm wt;
        localtime_r(&nt->when, &wt);
        snprintf(buf, sizeof(buf), "%02d:%02d", wt.tm_hour, wt.tm_min);
        text_draw_in(s, FONT_REGULAR, DP(22), rect_make(r.x, r.y + DP(12), r.w - DP(24), DP(32)), ALIGN_RIGHT, theme.text2, buf);
    }
    gfx_fill_rrect(s, rect_make((W - DP(90)) / 2, l.card.y + panel_h() - DP(28), DP(90), DP(10)), DP(5), theme.surface2);
}

/* Tezkor panel hodisani o'ziga olsa 1 qaytaradi. */
static int panel_handle(const event_t *ev) {
    if (ev->type == EV_POINTER_DOWN && !panel_visible() && ev->y < status_h() + DP(16)) {
        panel_drag = 1;
        panel_pos = 0;
        return 1;
    }
    if (panel_drag) {
        if (ev->type == EV_POINTER_MOVE || ev->type == EV_POINTER_UP) {
            float base = panel_target;
            float p = base + (float)(ev->y - ptr.start_y) / panel_h();
            panel_pos = p < 0 ? 0 : (p > 1 ? 1 : p);
        }
        if (ev->type == EV_POINTER_UP) {
            panel_drag = 0;
            int tap = abs(ev->y - ptr.start_y) < DP(28);
            if (panel_target == 1 && tap) {
                /* Ochiq paneldagi teginish */
                panel_pos = 1;
                panel_layout_t l = panel_layout();
                if (ui_tapped(ev, l.dark)) theme_toggle();
                else if (ui_tapped(ev, l.anim)) ui_set_animations(!ui_animations());
                else if (notify_count() > 0 && ui_tapped(ev, l.clear)) notify_clear();
                else if (panel_media() && ui_media_card_hit(l.media, ev->x, ev->y)) media_command(ui_media_card_hit(l.media, ev->x, ev->y));
                else if (panel_media() && media.app && rect_contains(l.media, ev->x, ev->y)) { panel_target = 0; open_app(media.app); }
                else if (!rect_contains(l.card, ev->x, ev->y)) panel_target = 0;
            } else {
                panel_target = panel_pos > (panel_target == 1 ? 0.75f : 0.3f) ? 1.0f : 0.0f;
            }
            if (!ui_animations()) panel_pos = panel_target;
        }
        return 1;
    }
    if (panel_target == 1 && ev->type == EV_POINTER_DOWN) {
        panel_drag = 1;
        return 1;
    }
    return panel_visible();
}

static void panel_step(void) {
    if (!panel_moving()) return;
    panel_pos += (panel_target - panel_pos) * 0.3f;
    if (fabsf(panel_pos - panel_target) < 0.002f) panel_pos = panel_target;
}

/* ---------- Bildirishnoma banneri ---------- */
static int draw_banner(surface_t *s) {
    float v;
    const notification_t *nt = notify_banner(&v);
    if (!nt || panel_visible()) return nt != NULL;
    int y = status_h() + DP(8) - (int)((1.0f - ease_out(v)) * DP(40));
    uint32_t a = (uint32_t)(255 * v);
    rect_t r = rect_make(DP(24), y, W - DP(48), DP(108));
    gfx_shadow(s, rect_make(r.x, r.y + DP(8), r.w, r.h), DP(32), DP(30), RGBA(0, 0, 0, (int)(70 * v)));
    gfx_fill_rrect(s, r, DP(32), WITH_ALPHA(theme.surface, a));
    gfx_fill_circle(s, r.x + DP(54), r.y + r.h / 2.0f, DP(26), WITH_ALPHA(theme.accent, a));
    text_draw_in(s, FONT_SEMIBOLD, DP(28), rect_make(r.x + DP(28), r.y, DP(52), r.h), ALIGN_CENTER, RGBA(255, 255, 255, a), "!");
    text_draw(s, FONT_SEMIBOLD, DP(24), r.x + DP(100), r.y + DP(16), WITH_ALPHA(theme.text, a), nt->app);
    text_draw(s, FONT_REGULAR, DP(24), r.x + DP(100), r.y + DP(54), WITH_ALPHA(theme.text2, a), nt->text);
    return 1;
}

static int render(void) {
    int busy = 0;
    draw_home(frame);
    const app_t *a = current ? current : closing;
    if (a) {
        float t = 1.0f;
        if (animating()) {
            t = (float)((now_s() - anim_start) / ANIM_TIME);
            if (t >= 1.0f) {
                t = 1.0f;
                anim_start = -1;
                closing = NULL;
            }
            t = ease_out(t);
            if (!anim_opening) t = 1.0f - t;
        }
        if (closing || current) {
            if (t >= 1.0f) {
                draw_app(frame, a);
            } else {
                draw_app(layer, a);
                composite(frame, layer, t, (int)((1.0f - t) * DP(80)), 0.92f + 0.08f * t);
            }
        }
    }
    draw_perm_dialog(frame);
    panel_step();
    draw_panel(frame);
    busy |= lock_draw(frame, wallpaper, status_h());
    busy |= draw_banner(frame);
    busy |= panel_moving() || animating();
    if (!current) busy |= home_tick();
    return busy;
}

/* ---------- Hodisalar ---------- */
static int shift_down, ctrl_down;

/* ---------- Ekranni o'chirish va qulflash ---------- */
static int screen_off, swallow_ptr;
static double last_input;

static void screen_sleep(void) {
    screen_off = 1;
    panel_pos = panel_target = 0;
    lock_engage();
    fprintf(stderr, "shell: ekran o'chdi\n");
}

static void screen_wake(void) {
    screen_off = 0;
    last_input = now_s();
}

/* Budilnik/taymer: ekranni yoqadi va ilovani ochadi (qulf bo'lsa — qulf ochilgandan keyin). */
static const app_t *pending_alert;

static void alert_from(const app_t *a) {
    fprintf(stderr, "shell: %s diqqat so'radi\n", a->id);
    if (screen_off) screen_wake();
    last_input = now_s();
    if (lock_active()) { pending_alert = a; return; }
    pending_alert = NULL;
    if (current != a) {
        if (current) go_home();
        open_app(a);
        anim_start = -1;
        closing = NULL;
    }
}

static void inproc_alert(void) {
    /* shell ichida: qaysi ilova so'raganini bilmaymiz — fon ishi bor yagona ilova soat */
    const app_t *a = app_find("clock");
    if (a) alert_from(a);
}

/* Fon ishi bor ichki ilovalar: jarayon rejimida fonda ishga tushiriladi (yiqilsa 30 s dan keyin qayta),
 * shell ichida esa bg() ni o'zimiz chaqiramiz. */
/* Ovoz: shell ichidagi ilovalarni to'ldirish (NUR_INPROC, rasm rejimi), balandlik.
 * Qaytaradi: hozir ovoz chiqyaptimi (holat qatoridagi belgi uchun). */
static audio_ring_t *local_ring;
static int audio_step(void) {
    mixer_set_master(prefs_get_int(PREF_VOLUME, VOLUME_DEFAULT));
    if (!use_remote) {
        if (!local_ring) {
            local_ring = calloc(1, AUDIO_RING_SIZE);
            if (!local_ring) return 0;
            audio_attach(local_ring);
            mixer_add(local_ring);
        }
        for (int i = 0; i < nur_app_count; i++) nur_audio_pump(nur_apps[i]);
    }
    if (!use_remote) ui_status_audio = mixer_active(); /* rasm rejimi: holat qatori */
    return mixer_active();
}

static void notify_sound(void) {
    if (prefs_get_int(PREF_SOUNDS, 1)) mixer_chime(0);
}

static int background_step(void) {
    static double last_run, last_try[64];
    double t = now_s();
    if (t - last_run < 1.0) return 0;
    last_run = t;
    int changed = 0;
    if (pending_alert && !lock_active()) {
        const app_t *a = pending_alert;
        alert_from(a);
        changed = 1;
    }
    for (int i = 0; i < nur_app_count && i < 64; i++) {
        const app_t *a = nur_apps[i];
        if (!a->bg) continue;
        if (!use_remote) {
            if (a->bg() && current == a) changed = 1;
            continue;
        }
        remote_t *r = remote_of(a);
        if (!r || r->pid > 0) continue;
        if (last_try[i] > 0 && t - last_try[i] < 30) continue;
        last_try[i] = t;
        if (remote_start(a, r) == 0) fprintf(stderr, "shell: %s fonda ishga tushirildi\n", a->id);
    }
    return changed;
}

/* Faolsizlik: "screen_timeout" soniyadan keyin ekran o'chadi va qulflanadi. */
static int idle_check(void) {
    int t = prefs_get_int(PREF_SCREEN_TIMEOUT, SCREEN_TIMEOUT_DEFAULT);
    if (screen_off || t <= 0 || lock_active()) return 0;
    if (last_input <= 0) last_input = now_s();
    if (now_s() - last_input < t) return 0;
    screen_sleep();
    return 1;
}

static void lock_changed(const char *msg) {
    int v = lock_has_pin();
    prefs_set_int(PREF_LOCK_PIN, v);
    for (int i = 0; i < NREMOTES; i++) {
        if (remotes[i].pid <= 0) continue;
        ipc_msg_t m = { .type = MSG_PREF, .a = v };
        snprintf(m.text, sizeof(m.text), "%s", PREF_LOCK_PIN);
        remote_send(&remotes[i], &m);
    }
    notify_post("Xavfsizlik", msg);
}

static void deliver(const event_t *ev) {
    if (!current || animating()) return;
    remote_t *r = remote_of(current);
    if (r) {
        ipc_msg_t m = { .type = MSG_EVENT, .ev = *ev };
        remote_send(r, &m);
    } else {
        current->event(ev, app_content());
    }
}

/* Yiqilgan ilova jarayonlarini aniqlaydi. */
static int reap_children(void) {
    int changed = 0, status;
    pid_t pid;
    while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
        if (pkg_job_done(pid)) { changed = 1; continue; }
        for (int i = 0; i < NREMOTES; i++) {
            if (remotes[i].pid != pid) continue;
            const app_t *a = remotes[i].app;
            int crashed = !(WIFEXITED(status) && WEXITSTATUS(status) == 0);
            int killed = WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL; /* shell o'zi to'xtatgan */
            fprintf(stderr, "shell: %s ilovasi to'xtadi (holat %d)\n", a ? a->id : "?", status);
            remote_stop(&remotes[i]);
            if (crashed && !killed && a) {
                char msg[96];
                snprintf(msg, sizeof(msg), "%s kutilmaganda toʻxtadi", a->title);
                notify_post("Tizim", msg);
            }
            if (a && current == a) {
                current = NULL;
                closing = NULL;
                anim_start = -1;
            }
            changed = 1;
        }
    }
    return changed;
}

static void handle(const event_t *ev) {
    if (ev->type == EV_KEY_PRESS || ev->type == EV_KEY_RELEASE) {
        if (ev->key == KEY_LEFTSHIFT || ev->key == KEY_RIGHTSHIFT) {
            shift_down = ev->type == EV_KEY_PRESS;
            return;
        }
        if (ev->key == KEY_LEFTCTRL || ev->key == KEY_RIGHTCTRL) {
            ctrl_down = ev->type == EV_KEY_PRESS;
            return;
        }
        if (ev->type == EV_KEY_RELEASE) return;
        event_t *e = (event_t *)ev;
        e->mods = (shift_down ? MOD_SHIFT : 0) | (ctrl_down ? MOD_CTRL : 0);
    }
    last_input = now_s();
    if (ev->type == EV_KEY_PRESS && ev->key == KEY_POWER) {
        if (screen_off) screen_wake();
        else screen_sleep();
        return;
    }
    if (screen_off) {
        /* Uyg'otuvchi teginish ilovaga yetib bormaydi; barmoq ko'tarilguncha hodisalar yutiladi */
        if (ev->type == EV_KEY_PRESS || ev->type == EV_POINTER_DOWN) screen_wake();
        if (ev->type == EV_POINTER_DOWN) swallow_ptr = 1;
        return;
    }
    if (swallow_ptr && ev->type <= EV_POINTER_UP) {
        if (ev->type == EV_POINTER_UP) swallow_ptr = 0;
        return;
    }
    if (ev->type != EV_TEXT && ev->type != EV_PINCH) ptr_update(ev);
    if (lock_handle(ev)) return;

    if (ev->type == EV_KEY_PRESS && (ev->key == KEY_ESC || ev->key == KEY_HOMEPAGE || ev->key == KEY_BACK)) {
        if (panel_target > 0) { panel_target = 0; if (!ui_animations()) panel_pos = 0; }
        else go_home();
        return;
    }
    if (perm_handle(ev)) return;
    if (ev->type <= EV_POINTER_UP && panel_handle(ev)) return;

    if (!current) {
        if (animating()) return;
        if (ev->type <= EV_POINTER_UP && home_swipe(ev)) return;
        if (home_dx != 0) return;
        grid_t g = home_grid();
        for (int i = 0; i < NAPPS; i++)
            if (ui_tapped(ev, icon_rect(&g, i))) open_app(apps[i]);
        return;
    }

    /* Pastdan yuqoriga surish yoki pastki chiziqqa teginish — bosh ekran */
    if (ev->type == EV_POINTER_UP && ptr.start_y >= H - gesture_h() - DP(24) &&
        (ptr.start_y - ev->y > DP(90) || ev->y >= H - gesture_h() - DP(24))) {
        go_home();
        return;
    }
    /* Ekran klaviaturasi */
    if (kbd_on() && ev->type <= EV_POINTER_UP && rect_contains(kbd_rect(), ptr.start_x, ptr.start_y)) {
        event_t out;
        if (kbd_event(ev, kbd_rect(), &out)) deliver(&out);
        return;
    }
    deliver(ev);
    /* Jismoniy klaviatura: harf tugmalari matnga aylantiriladi */
    if (ev->type == EV_KEY_PRESS && !ctrl_down) {
        event_t t = { .type = EV_TEXT };
        if (keymap_text(ev->key, shift_down, t.text, sizeof(t.text))) deliver(&t);
    }
}

static void draw_cursor(surface_t *s) {
    int x, y;
    if (!input_has_cursor(&x, &y)) return;
    gfx_fill_circle(s, x, y, DP(14), RGBA(0, 0, 0, 90));
    gfx_fill_circle(s, x, y, DP(11), RGBA(255, 255, 255, 230));
}

static void boot_splash(display_t *d) {
    double t0 = now_s();
    for (;;) {
        float t = (float)((now_s() - t0) / 1.4);
        if (t > 1) break;
        float a = t < 0.3f ? t / 0.3f : (t > 0.8f ? (1 - t) / 0.2f : 1);
        gfx_clear(frame, RGB(0, 0, 0));
        draw_logo(frame, W * 0.5f, H * 0.42f, DP(200) * (0.9f + 0.1f * ease_out(t)));
        text_draw_in(frame, FONT_SEMIBOLD, DP(44), rect_make(0, (int)(H * 0.42f) + DP(150), W, DP(60)), ALIGN_CENTER,
                     RGB(255, 255, 255), OS_NAME);
        /* Qoraga qarab xiralashtirish */
        gfx_fill_rect(frame, rect_make(0, 0, W, H), RGBA(0, 0, 0, (int)((1 - a) * 255)));
        display_present(d, frame);
        usleep(16000);
    }
}

/* ---------- Ishga tushirish ---------- */
static void setup(int w, int h, const char *fonts) {
    W = w; H = h;
    ui_scale = W / 720.0f;
    sandbox_migrate();
    sandbox_media_init();
    prefs_load();
    theme_set(prefs_get_int("dark_mode", 0));
    mixer_start();
    notify_sound_fn = notify_sound;
    if (font_init(fonts) < 0) fprintf(stderr, "shell: shriftlar yuklanmadi — matn ko'rinmaydi\n");
    frame = surface_create(W, H);
    layer = surface_create(W, H);
    build_wallpaper();
    sys_cpu_usage();
    apps_refresh();
    lock_init(W, H);
    lock_changed_hook = lock_changed;
    lock_media_cmd = media_command;
    ui_media_hook = inproc_media_hook;
    ui_lock_hook = lock_setup;
    ui_alert_hook = inproc_alert;
    if (prefs_get_int(PREF_LOCK_PIN, 0) != lock_has_pin()) prefs_set_int(PREF_LOCK_PIN, lock_has_pin());
}

static void tap(int x, int y) {
    event_t ev = { 0 };
    ev.x = x; ev.y = y;
    ev.type = EV_POINTER_DOWN; handle(&ev);
    ev.type = EV_POINTER_UP; handle(&ev);
    anim_start = -1;
    closing = NULL;
    panel_pos = panel_target;
}

static int run_snapshot(int argc, char **argv, const char *fonts) {
    const char *out = NULL;
    int w = 720, h = 1440;
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--size") && i + 1 < argc) sscanf(argv[++i], "%dx%d", &w, &h);
        else if (!strcmp(argv[i], "--snapshot") && i + 1 < argc) out = argv[++i];
    setup(w, h, fonts);
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--dark")) theme_set(1);
        else if (!strcmp(argv[i], "--panel")) panel_pos = panel_target = 1;
        else if (!strcmp(argv[i], "--lock")) lock_engage();
        else if (!strcmp(argv[i], "--pin") && i + 1 < argc) lock_set_pin(argv[++i]);
        else if (!strcmp(argv[i], "--swipe") && i + 1 < argc) {
            int x0, y0, x1, y1;
            if (sscanf(argv[++i], "%d,%d,%d,%d", &x0, &y0, &x1, &y1) != 4) continue;
            event_t ev = { .type = EV_POINTER_DOWN, .x = x0, .y = y0 };
            handle(&ev);
            for (int k = 1; k <= 8; k++) {
                ev.type = EV_POINTER_MOVE;
                ev.x = x0 + (x1 - x0) * k / 8;
                ev.y = y0 + (y1 - y0) * k / 8;
                handle(&ev);
            }
            ev.type = EV_POINTER_UP;
            handle(&ev);
        }
        else if (!strcmp(argv[i], "--pinch") && i + 1 < argc) {
            /* Ikki barmoq: markaz va oxirgi masshtab (masalan 360,700,2.5) */
            int x, y;
            float k;
            if (sscanf(argv[++i], "%d,%d,%f", &x, &y, &k) != 3) continue;
            event_t ev = { .type = EV_PINCH, .x = x, .y = y, .key = PINCH_BEGIN, .mods = 1000 };
            handle(&ev);
            for (int s = 1; s <= 8; s++) {
                ev.key = s == 8 ? PINCH_END : PINCH_UPDATE;
                ev.mods = (int)(1000 * (1 + (k - 1) * s / 8.0f));
                handle(&ev);
            }
        }
        else if (!strcmp(argv[i], "--notify") && i + 1 < argc) notify_post("Tizim", argv[++i]);
        else if (!strcmp(argv[i], "--open") && i + 1 < argc) {
            const char *id = argv[++i];
            for (int k = 0; k < NAPPS; k++)
                if (!strcmp(apps[k]->id, id)) open_app(apps[k]);
            anim_start = -1;
        } else if (!strcmp(argv[i], "--tap") && i + 1 < argc) {
            int x = 0, y = 0;
            sscanf(argv[++i], "%d,%d", &x, &y);
            tap(x, y);
        } else if (!strcmp(argv[i], "--wait") && i + 1 < argc) {
            /* Ilova fon ishlarini (masalan, tarmoq so'rovi) kutish */
            double until = now_s() + atof(argv[++i]);
            while (now_s() < until) {
                /* o'zgarish bo'lsa kadr chiziladi (animatsiyalar haqiqiy vaqtda ketadi) */
                if (current && current->tick && current->tick()) render();
                else if (!current && home_dx != 0) render();
                background_step();
                audio_step();
                usleep(50000);
            }
        } else if (!strcmp(argv[i], "--hold") && i + 1 < argc) {
            /* Uzoq bosish (belgilash uchun) */
            event_t ev = { .type = EV_POINTER_DOWN };
            sscanf(argv[++i], "%d,%d", &ev.x, &ev.y);
            handle(&ev);
            double until = now_s() + 0.7;
            while (now_s() < until) {
                if (current && current->tick) current->tick();
                usleep(50000);
            }
            ev.type = EV_POINTER_UP;
            handle(&ev);
        } else if (!strcmp(argv[i], "--key") && i + 1 < argc) {
            /* Jismoniy tugma: KOD yoki ctrl+KOD / shift+KOD (Linux KEY_* raqami) */
            const char *k = argv[++i];
            int mod = 0;
            if (!strncmp(k, "ctrl+", 5)) { mod = KEY_LEFTCTRL; k += 5; }
            else if (!strncmp(k, "shift+", 6)) { mod = KEY_LEFTSHIFT; k += 6; }
            event_t ev = { .type = EV_KEY_PRESS };
            if (mod) { ev.key = mod; handle(&ev); }
            ev.key = atoi(k);
            ev.type = EV_KEY_PRESS; handle(&ev);
            ev.type = EV_KEY_RELEASE; handle(&ev);
            if (mod) { ev.key = mod; handle(&ev); }
        } else if (!strcmp(argv[i], "--text") && i + 1 < argc) {
            /* Matnni ekran klaviaturasidan kiritilgandek yuboradi */
            const char *p = argv[++i];
            while (*p) {
                event_t ev = { .type = EV_TEXT };
                int n = 1;
                while (p[n] && ((unsigned char)p[n] & 0xC0) == 0x80) n++;
                if (*p == '\n') { ev.type = EV_KEY_PRESS; ev.key = KEY_ENTER; }
                else memcpy(ev.text, p, (size_t)n);
                handle(&ev);
                p += n;
            }
        }
    }
    render();
    return surface_write_ppm(frame, out) == 0 ? 0 : 1;
}

int main(int argc, char **argv) {
    const char *fonts = getenv("NUR_FONTS") ? getenv("NUR_FONTS") : "/system/fonts";
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--snapshot")) return run_snapshot(argc, argv, fonts);

    display_t *d = NULL;
    for (int tries = 0; tries < 50 && !(d = display_open()); tries++) usleep(100000);
    if (!d) {
        fprintf(stderr, "shell: ekran topilmadi\n");
        return 1;
    }
    setup(display_width(d), display_height(d), fonts);
    use_remote = !getenv("NUR_INPROC") && access(APPHOST, X_OK) == 0;
    pkg_stamp = -1;
    apps_refresh();
    fprintf(stderr, "shell: ilovalar %s\n", use_remote ? "alohida jarayonlarda" : "shell ichida");
    signal(SIGPIPE, SIG_IGN);
    int n = input_open(W, H);
    fprintf(stderr, "shell: %d ta kiritish qurilmasi\n", n);

    if (!getenv("NUR_NO_SPLASH")) boot_splash(d);
    if (lock_has_pin()) lock_engage();
    last_input = now_s();

    int dirty = 1, busy = 0;
    time_t last_sec = 0;
    for (;;) {
        time_t sec = time(NULL);
        if (sec != last_sec) { dirty = 1; last_sec = sec; }
        if (busy) dirty = 1;
        if (current && !remote_of(current) && !animating() && current->tick && current->tick()) dirty = 1;
        if (use_remote) {
            if (reap_children()) dirty = 1;
            if (apps_refresh()) dirty = 1;
            for (int i = 0; i < NREMOTES; i++) {
                remote_t *r = &remotes[i];
                if (r->pid <= 0) continue;
                if (r->sent_dark != theme.dark || r->sent_anim != ui_animations()) remote_configure(r);
                if (remote_read(r->app, r)) dirty = 1;
            }
            for (int i = 0; i < 4; i++)
                if (pkg_jobs[i].pid > 0) pkg_job_read(&pkg_jobs[i]);
            update_check();
        }
        if (background_step()) dirty = 1;
        if (idle_check()) dirty = 1;
        int audio_busy = audio_step();
        if (audio_busy != ui_status_audio) { ui_status_audio = audio_busy; dirty = 1; }
        if (screen_off) {
            if (dirty) { gfx_clear(frame, RGB(0, 0, 0)); display_present(d, frame); }
            dirty = 0;
            busy = 0;
        }
        if (dirty) {
            busy = render();
            draw_cursor(frame);
            display_present(d, frame);
            dirty = 0;
        }

        int timeout = 1000;
        if (busy) timeout = 12;
        else if (current && !remote_of(current) && current->tick) timeout = 33;
        else if (use_remote) timeout = 250; /* yiqilgan ilovalarni tekshirish uchun */
        if (!use_remote && audio_busy && timeout > 80) timeout = 80;

        struct pollfd pfd[INPUT_MAX_DEVICES + 32];
        int fds[INPUT_MAX_DEVICES];
        int nf = input_fds(fds, INPUT_MAX_DEVICES);
        for (int i = 0; i < nf; i++) { pfd[i].fd = fds[i]; pfd[i].events = POLLIN; pfd[i].revents = 0; }
        int ninput = nf;
        for (int i = 0; use_remote && i < NREMOTES; i++)
            if (remotes[i].pid > 0) { pfd[nf].fd = remotes[i].sock; pfd[nf].events = POLLIN; pfd[nf].revents = 0; nf++; }
        int r = poll(pfd, (nfds_t)nf, timeout);
        if (r < 0 && errno != EINTR) break;
        for (int i = ninput; r > 0 && i < nf; i++)
            if (pfd[i].revents) dirty = 1;
        if (r > 0) {
            event_t evs[64];
            int ne = input_read(evs, 64);
            for (int i = 0; i < ne; i++) handle(&evs[i]);
            if (ne > 0) dirty = 1;
        }
    }
    display_close(d);
    return 0;
}
