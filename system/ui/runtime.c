/* Nur OS — ilova jarayonining ish sikli (SDK'ning yuragi).
 *
 * Ichki ilovalar (/system/bin/apphost <id>) ham, paketdan o'rnatilgan ilovalar ham
 * shu funksiya orqali ishlaydi: shell bilan fd 3 orqali gaplashadi va fd 4 dagi
 * umumiy buferga chizadi (protokol: ipc.h).
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "audio.h"
#include "ipc.h"
#include "net.h"
#include "notify.h"
#include "prefs.h"
#include "ui.h"

static int sock = IPC_SOCK_FD;

static void send_msg(ipc_msg_t *m) {
    while (send(sock, m, sizeof(*m), MSG_NOSIGNAL) < 0 && errno == EINTR) {}
}

static void pref_hook(const char *key, int value) {
    ipc_msg_t m = { .type = MSG_SET_PREF, .a = value };
    snprintf(m.text, sizeof(m.text), "%s", key);
    send_msg(&m);
}

static void system_hook(int what) {
    ipc_msg_t m = { .type = MSG_SYSTEM, .a = what };
    send_msg(&m);
}

static void notify_hook(const char *app, const char *text) {
    ipc_msg_t m = { .type = MSG_NOTIFY };
    snprintf(m.text, sizeof(m.text), "%s", app);
    snprintf(m.text2, sizeof(m.text2), "%s", text);
    send_msg(&m);
}

static void sysreq_hook(int type, const char *text, int a, int b) {
    ipc_msg_t m = { .type = (uint32_t)type, .a = a, .b = b };
    if (type == MSG_INSTALL) snprintf(m.text2, sizeof(m.text2), "%s", text);
    else snprintf(m.text, sizeof(m.text), "%s", text);
    send_msg(&m);
}

static void clip_hook(int get, const char *text, int len) {
    static ipc_big_t b;
    memset(&b.m, 0, sizeof(b.m));
    b.m.type = get ? MSG_CLIP_GET : MSG_CLIP_SET;
    if (len > (int)sizeof(b.data)) len = sizeof(b.data);
    b.m.a = get ? 0 : len;
    if (!get) memcpy(b.data, text, (size_t)len);
    while (send(sock, &b, sizeof(b.m) + (size_t)b.m.a, MSG_NOSIGNAL) < 0 && errno == EINTR) {}
}

static void media_hook(const char *title, const char *artist, int state, int permille) {
    ipc_msg_t m = { .type = MSG_MEDIA, .a = state, .b = permille };
    snprintf(m.text, sizeof(m.text), "%s", title);
    snprintf(m.text2, sizeof(m.text2), "%s", artist);
    send_msg(&m);
}

static void wifi_hook(const char *cmd) {
    static ipc_big_t b;
    memset(&b.m, 0, sizeof(b.m));
    b.m.type = MSG_WIFI;
    int len = (int)strlen(cmd);
    if (len > 1024) return;
    b.m.a = len;
    memcpy(b.data, cmd, (size_t)len);
    while (send(sock, &b, sizeof(b.m) + (size_t)len, MSG_NOSIGNAL) < 0 && errno == EINTR) {}
}

int nur_app_process; /* 1 — ilova alohida jarayonda (nur_app_run) */

int nur_audio_pump(const app_t *app) {
    if (!app->audio || !audio_available()) return 0;
    static int16_t buf[4096 * 2];
    int total = 0;
    while (total < 48000) {
        int want = audio_space();
        if (want < 512) break;
        if (want > 4096) want = 4096;
        int n = app->audio(buf, want);
        if (n <= 0) break;
        if (n > want) n = want;
        audio_write(buf, n);
        total += n;
    }
    return total > 0 || audio_queued() > 0;
}

int nur_app_run(const app_t *app) {
    if (fcntl(sock, F_GETFD) < 0) {
        fprintf(stderr, "%s: bu ilova Nur OS ichida ishga tushiriladi (shell orqali)\n", app->id);
        return 2;
    }
    prctl(PR_SET_NAME, app->id);
    nur_app_process = 1;
    prctl(PR_SET_PDEATHSIG, SIGTERM); /* shell o'lsa — biz ham to'xtaymiz */

    const char *fonts = getenv("NUR_FONTS") ? getenv("NUR_FONTS") : "/system/fonts";
    font_init(fonts);
    prefs_load();
    ui_pref_hook = pref_hook;
    notify_hook_fn = notify_hook;
    ui_system_hook = system_hook;
    ui_sysreq_hook = sysreq_hook;
    ui_clip_hook = clip_hook;
    wifi_cmd_hook = wifi_hook;
    ui_media_hook = media_hook;

    /* fd 5 — ovoz halqasi (shell bergan bo'lsa) */
    if (app->audio && fcntl(IPC_AUDIO_FD, F_GETFD) >= 0) {
        void *am = mmap(NULL, AUDIO_RING_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, IPC_AUDIO_FD, 0);
        if (am != MAP_FAILED) audio_attach(am);
    }

    surface_t surf = { 0 };
    rect_t content = { 0 };
    int configured = 0, can_draw = 1, dirty = 0;
    double last_bg = 0;

    for (;;) {
        if (app->bg) {
            struct timespec ts;
            clock_gettime(CLOCK_MONOTONIC, &ts);
            double t = ts.tv_sec + ts.tv_nsec / 1e9;
            if (t - last_bg >= 1.0) {
                last_bg = t;
                if (app->bg()) dirty = 1;
            }
        }
        if (configured && can_draw && !dirty && app->tick && app->tick()) dirty = 1;
        if (configured && can_draw && dirty) {
            gfx_reset_clip(&surf);
            gfx_set_clip(&surf, content);
            app->draw(&surf, content);
            ipc_msg_t m = { .type = MSG_COMMIT, .a = app->wants_keyboard ? app->wants_keyboard() : 0 };
            send_msg(&m);
            can_draw = 0;
            dirty = 0;
        }
        int timeout = (app->tick && can_draw) ? 33 : app->bg ? 1000 : -1;
        if (nur_audio_pump(app) && (timeout < 0 || timeout > 40)) timeout = 40; /* Web Audio: halqada ~0.12 s */
        struct pollfd p = { .fd = sock, .events = POLLIN };
        int r = poll(&p, 1, timeout);
        if (r < 0 && errno != EINTR) break;
        if (r <= 0) continue;
        if (p.revents & (POLLHUP | POLLERR)) break;

        static ipc_big_t big;
        ipc_msg_t m;
        ssize_t n = recv(sock, &big, sizeof(big), 0);
        if (n == 0) break; /* shell yopildi */
        if (n < (ssize_t)sizeof(m)) continue;
        m = big.m;
        switch (m.type) {
        case MSG_CONFIGURE: {
            if (!surf.px) {
                void *mem = mmap(NULL, (size_t)m.a * m.b * 4, PROT_READ | PROT_WRITE, MAP_SHARED, IPC_SHM_FD, 0);
                if (mem == MAP_FAILED) { perror("nur_app_run: mmap"); return 1; }
                surf.px = mem;
                surf.w = surf.stride = m.a;
                surf.h = m.b;
            }
            ui_scale = m.a / 720.0f;
            content = rect_make(m.rx, m.ry, m.rw, m.rh);
            theme_set(m.dark);
            prefs_set_local("dark_mode", m.dark);
            prefs_set_local("animations", m.anim);
            configured = 1;
            dirty = 1;
            break;
        }
        case MSG_OPEN:
            if (app->open) app->open();
            dirty = 1;
            break;
        case MSG_CLOSE:
            if (app->close) app->close();
            break;
        case MSG_EVENT:
            if (m.ev.type <= EV_POINTER_UP) ptr_update(&m.ev);
            app->event(&m.ev, content);
            dirty = 1;
            break;
        case MSG_CLIP_DATA: {
            int len = (int)(n - (ssize_t)sizeof(m));
            if (len > m.a) len = m.a;
            ui_clip_store(big.data, len < 0 ? 0 : len);
            event_t ev = { .type = EV_PASTE };
            app->event(&ev, content);
            dirty = 1;
            break;
        }
        case MSG_FRAME_DONE:
            can_draw = 1;
            break;
        case MSG_MEDIA_CMD:
            if (app->media) app->media(m.a);
            dirty = 1;
            break;
        case MSG_PREF:
            m.text[sizeof(m.text) - 1] = 0;
            prefs_set_local(m.text, m.a);
            dirty = 1;
            break;
        }
    }
    return 0;
}
