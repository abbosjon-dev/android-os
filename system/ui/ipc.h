/* Nur OS — shell (kompozitor) va ilova jarayonlari orasidagi protokol.
 *
 * Har bir ilova alohida jarayonda ishlaydi (/system/bin/apphost <id>).
 * shell uni ishga tushirganda ikki fayl deskriptor beradi:
 *   fd 3 — SOCK_SEQPACKET juftligi (xabarlar chegarasi saqlanadi);
 *   fd 4 — umumiy xotira (memfd), ekran o'lchamidagi XRGB8888 bufer.
 *
 * Kadr sikli:  ilova buferga chizadi → MSG_COMMIT → shell kadrni nusxalaydi
 *              → MSG_FRAME_DONE → ilova keyingi kadrni chizishi mumkin.
 */
#ifndef NUR_IPC_H
#define NUR_IPC_H

#include <stdint.h>

#include "input.h"

#define IPC_SOCK_FD 3
#define IPC_SHM_FD  4

enum {
    /* shell → ilova */
    MSG_CONFIGURE = 1,  /* a=w b=h; rect = ilova sohasi; dark, anim */
    MSG_OPEN,           /* ilova ekranga chiqdi */
    MSG_CLOSE,          /* bosh ekranga qaytildi */
    MSG_EVENT,          /* kiritish hodisasi (ekran koordinatalarida) */
    MSG_CLIP_DATA,      /* almashinuv buferi (xabardan keyin a bayt matn) */
    MSG_FRAME_DONE,     /* oldingi kadr olindi, yangisini chizish mumkin */
    MSG_PREF,           /* shell sozlamani o'zgartirdi: text = kalit, a = qiymat */
    MSG_MEDIA_CMD,      /* media boshqaruvi (panel yoki qulf ekranidan): a = MEDIA_CMD_* */
    /* ilova → shell */
    MSG_COMMIT = 100,   /* kadr tayyor; a = klaviatura kerakmi */
    MSG_NOTIFY,         /* bildirishnoma: text = ilova nomi, text2 = matn */
    MSG_SET_PREF,       /* sozlama: text = kalit, a = qiymat */
    MSG_SYSTEM,         /* a = SYS_REQ_REBOOT / SYS_REQ_POWEROFF (PERM_SYSTEM kerak) */
    MSG_SET_PERM,       /* text = ilova id, a = ruxsat (PERM_*), b = 0/1 (PERM_SYSTEM kerak) */
    MSG_UNINSTALL,      /* text = ilova id (PERM_SYSTEM kerak) */
    MSG_INSTALL,        /* text2 = paket fayli ilovaning o'z papkasida (PERM_INSTALL kerak) */
    MSG_CLIP_SET,       /* almashinuv buferiga yozish (xabardan keyin a bayt matn) */
    MSG_CLIP_GET,       /* buferni so'rash → MSG_CLIP_DATA (faqat oldingi plandagi ilova) */
    MSG_WIFI,           /* wifid buyrug'i (xabardan keyin a bayt matn; PERM_SYSTEM kerak) */
    MSG_LOCK,           /* a = LOCK_OP_SET / LOCK_OP_REMOVE: shell PIN oynasini ochadi (PERM_SYSTEM kerak) */
    MSG_ALERT,          /* ekranni yoqib, ilovani ochish (budilnik); faqat app_t.bg bor ichki ilovalar */
    MSG_MEDIA,          /* hozir yangramoqda: text = sarlavha, text2 = ijrochi, a = MEDIA_*, b = jarayon 0..1000 */
};

typedef struct {
    uint32_t type;
    int32_t a, b;
    int32_t rx, ry, rw, rh;   /* ilova sohasi */
    int32_t dark, anim;
    event_t ev;
    char text[64];
    char text2[96];
} ipc_msg_t;

/* Qo'shimcha ma'lumotli xabar (MSG_CLIP_*, MSG_WIFI): sarlavha + matn. */
typedef struct {
    ipc_msg_t m;
    char data[8192];
} ipc_big_t;

#endif
