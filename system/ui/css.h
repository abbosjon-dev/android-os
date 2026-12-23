/* Nur OS — brauzer uchun kichik CSS dvijogi.
 *
 * Qo'llanadi:
 *   selektorlar  — teg, .klass, #id, *, ularning birikmasi (div.a#b), avlod (A B) va bola (A > B),
 *                  vergul bilan ro'yxat; psevdo-klass/atributli selektorlar e'tiborsiz qoldiriladi;
 *   kaskad       — o'ziga xoslik (specificity), manba tartibi, !important, style="" atributi;
 *   @media       — min-width / max-width (telefon kengligi deb ~400px olinadi), print chiqarib tashlanadi;
 *   xususiyatlar — color, background(-color), font-size, font-weight, font-style, font (qisman),
 *                  text-align, display, visibility, text-decoration, margin(-top/-bottom/-left, auto),
 *                  padding(-*), border(-top/-right/-bottom/-left/-width/-color/-style), border-radius,
 *                  max-width, width; flexbox: display:flex, flex-direction, flex-wrap, justify-content,
 *                  align-items, gap (row-gap/column-gap), flex (flex-grow/flex-basis);
 *                  position (static/relative/absolute/fixed/sticky), top/right/bottom/left, z-index,
 *                  height, min-height.
 * Rangga oid qiymatlar meros bo'yicha o'tadi (color, font-*, text-align); boshqalari — yo'q.
 */
#ifndef NUR_CSS_H
#define NUR_CSS_H

#include <stdint.h>

enum {
    CP_COLOR = 1 << 0, CP_BG = 1 << 1, CP_FSIZE = 1 << 2, CP_WEIGHT = 1 << 3, CP_ITALIC = 1 << 4,
    CP_ALIGN = 1 << 5, CP_DISPLAY = 1 << 6, CP_DECO = 1 << 7, CP_MT = 1 << 8, CP_MB = 1 << 9,
    CP_ML = 1 << 10, CP_VIS = 1 << 11, CP_PT = 1 << 12, CP_PR = 1 << 13, CP_PB = 1 << 14, CP_PL = 1 << 15,
    CP_BT = 1 << 16, CP_BR = 1 << 17, CP_BB = 1 << 18, CP_BL = 1 << 19, CP_BCOLOR = 1 << 20, CP_RADIUS = 1 << 21,
    CP_MAXW = 1 << 22, CP_MAUTO = 1 << 23,
    CP_FDIR = 1 << 24, CP_FWRAP = 1 << 25, CP_JUSTIFY = 1 << 26, CP_ALIGNI = 1 << 27, CP_GAP = 1 << 28,
    CP_GROW = 1 << 29, CP_BASIS = 1 << 30, CP_WIDTH = 1u << 31,
};
#define CP_PAD (CP_PT | CP_PR | CP_PB | CP_PL)
#define CP_BORDER (CP_BT | CP_BR | CP_BB | CP_BL)
enum { CSS_ALIGN_LEFT, CSS_ALIGN_CENTER, CSS_ALIGN_RIGHT };
enum { CSS_DISP_NONE, CSS_DISP_BLOCK, CSS_DISP_INLINE, CSS_DISP_FLEX, CSS_DISP_GRID };
/* grid ustunlari: birlik */
enum { CSS_TR_AUTO, CSS_TR_PX, CSS_TR_PCT, CSS_TR_FR };
#define CSS_MAX_AREAS 16
#define CSS_MAX_ROWS 32
#define CSS_MAX_TRACKS 12
enum { CSS_JC_START, CSS_JC_CENTER, CSS_JC_END, CSS_JC_BETWEEN, CSS_JC_AROUND, CSS_JC_EVENLY };
enum { CSS_AI_STRETCH, CSS_AI_START, CSS_AI_CENTER, CSS_AI_END };
enum { CSS_LEN_AUTO, CSS_LEN_PX, CSS_LEN_PCT };   /* width / flex-basis birligi */
enum { CSS_FS_PX, CSS_FS_EM }; /* font-size: CSS px yoki ota-onaga nisbatan */
/* Ikkinchi niqob (set2) */
enum {
    CP2_POS = 1 << 0, CP2_TOP = 1 << 1, CP2_RIGHT = 1 << 2, CP2_BOTTOM = 1 << 3, CP2_LEFT = 1 << 4,
    CP2_Z = 1 << 5, CP2_HEIGHT = 1 << 6, CP2_MINH = 1 << 7, CP2_OVERFLOW = 1 << 8,
    CP2_GRIDCOLS = 1 << 9, CP2_GRIDCOL = 1 << 10, CP2_MAXH = 1 << 11, CP2_TRANSFORM = 1 << 12,
    CP2_TORIGIN = 1 << 13, CP2_BOXSIZING = 1 << 14, CP2_GRIDROW = 1 << 15, CP2_AREAS = 1 << 16,
    CP2_GRIDAREA = 1 << 17, CP2_GRIDROWS = 1 << 18, CP2_AUTOROWS = 1 << 19, CP2_OPACITY = 1 << 20,
    CP2_ANIM = 1 << 21, CP2_TRANS = 1 << 22, CP2_CONTENT = 1 << 23, CP2_GRAD = 1 << 24, CP2_SHADOW = 1 << 25, CP2_FFAM = 1 << 26, CP2_TSHADOW = 1 << 27, CP2_FILTER = 1 << 28,
};
/* Vaqt funksiyasi (animation/transition-timing-function) */
enum { CSS_EASE_LINEAR, CSS_EASE_BEZIER, CSS_EASE_STEPS };
typedef struct {
    uint8_t kind;           /* CSS_EASE_* */
    uint8_t steps, jump;    /* steps(n, jump): 0 — end, 1 — start, 2 — none, 3 — both */
    float x1, y1, x2, y2;   /* cubic-bezier */
} css_ease_t;
/* animation-* qaysilari berilgan (anim_set) */
enum { CA_NAME = 1, CA_DUR = 2, CA_DELAY = 4, CA_ITER = 8, CA_DIR = 16, CA_FILL = 32, CA_EASE = 64, CA_PLAY = 128 };
enum { CSS_ADIR_NORMAL, CSS_ADIR_REVERSE, CSS_ADIR_ALT, CSS_ADIR_ALTREV };
enum { CSS_FILL_NONE, CSS_FILL_FWD, CSS_FILL_BACK, CSS_FILL_BOTH };
/* transition-* qaysilari berilgan (tr_set) */
enum { CT_PROP = 1, CT_DUR = 2, CT_DELAY = 4, CT_EASE = 8 };
/* transition-property elementi: o'zgaradigan xususiyatlar */
enum { CSS_TP_TRANSFORM = 1, CSS_TP_OPACITY = 2 };
#define CSS_MAX_TRANS 4
#define CSS_Z_AUTO (-32768)
enum { CSS_POS_STATIC, CSS_POS_RELATIVE, CSS_POS_ABSOLUTE, CSS_POS_FIXED, CSS_POS_STICKY };

/* background-image: linear-gradient / radial-gradient (repeating- ham — takrorlanmaydi) */
#define CSS_GRAD_STOPS 8
typedef struct {
    uint8_t kind;                  /* 0 — yo'q, 1 — chiziqli, 2 — radial */
    uint8_t n;                     /* to'xtash nuqtalari */
    int16_t angle;                 /* chiziqli: daraja (0 — yuqoriga, 180 — pastga) */
    uint32_t col[CSS_GRAD_STOPS];
    float off[CSS_GRAD_STOPS];     /* 0..1 (ko'rsatilmasa — teng taqsimlanadi) */
} css_grad_t;

/* box-shadow (birinchi tashqi soya) */
typedef struct {
    int16_t x, y, blur, spread;    /* CSS px */
    uint32_t color;                /* alfa 0 — yo'q */
} css_shadow_t;

/* filter: funksiyalar ketma-ketligi */
enum { CSS_F_BLUR = 1, CSS_F_BRIGHT, CSS_F_CONTRAST, CSS_F_GRAY, CSS_F_HUE, CSS_F_INVERT, CSS_F_OPACITY,
       CSS_F_SATURATE, CSS_F_SEPIA, CSS_F_DROP };
#define CSS_MAX_FILTER 6
typedef struct {
    uint8_t n;
    uint8_t op[CSS_MAX_FILTER];
    float v[CSS_MAX_FILTER];       /* blur/hue — px/daraja, qolganlari — ulush (1 = 100%) */
    css_shadow_t drop;             /* drop-shadow (bittasi) */
} css_filter_t;

/* @font-face qoidasi */
typedef struct {
    char family[48];               /* kichik harflarda */
    uint8_t bold, italic;
    char *url;                     /* jadval manziliga nisbiy bo'lishi mumkin */
    char *base;                    /* jadval manzili (NULL — hujjat) */
} css_face_t;

typedef struct {
    uint32_t set;        /* CP_* — qaysi xususiyatlar berilgan */
    uint32_t important;  /* CP_* — !important bilan berilganlar */
    uint32_t color, bg;  /* ARGB (alfa 0 — shaffof) */
    float fsize;
    uint8_t fsize_unit, bold, italic, align, display, underline, hidden;
    int16_t mt, mb, ml;  /* CSS px */
    int16_t pad[4];      /* padding: yuqori, o'ng, past, chap (CSS px) */
    uint8_t bw[4];       /* border kengligi: yuqori, o'ng, past, chap (CSS px) */
    uint32_t bcolor;     /* border rangi (alfa 0 — currentColor) */
    int16_t radius;      /* border-radius (CSS px) */
    int16_t maxw;        /* max-width (CSS px) */
    uint8_t mauto;       /* margin-left/right: auto — markazlash */
    /* flexbox */
    uint8_t fdir, fwrap, justify, aligni;  /* fdir: 0 — row, 1 — column */
    int16_t gap_r, gap_c;                  /* qatorlar va ustunlar orasidagi masofa (CSS px) */
    float grow;
    uint8_t basis_unit, width_unit;        /* CSS_LEN_* */
    int16_t basis, width;                  /* CSS px yoki foiz */
    /* joylashuv (set2) */
    uint32_t set2, important2;
    uint8_t pos;                           /* CSS_POS_* */
    uint8_t off_unit[4];                   /* top, right, bottom, left: CSS_LEN_* */
    int16_t off[4];                        /* CSS px (manfiy bo'lishi mumkin) yoki foiz */
    int16_t z;                             /* z-index (auto — 0, CP2_Z yo'q) */
    int16_t height, minh;                  /* CSS px */
    uint8_t overflow;                      /* 1 — x kesiladi, 2 — y kesiladi; 4 — x aylanadi, 8 — y aylanadi (auto/scroll) */
    int16_t maxh;                          /* max-height, CSS px */
    /* grid (set2): grid-template-columns va grid-column */
    uint8_t ntrack;                        /* ustunlar soni (autofill bo'lsa — 1 ta namuna) */
    uint8_t autofill;                      /* repeat(auto-fill|auto-fit, ...) — soni kenglikdan */
    uint8_t trk_unit[CSS_MAX_TRACKS];      /* CSS_TR_* */
    int16_t trk_v[CSS_MAX_TRACKS];         /* px, foiz yoki fr*100 */
    int16_t trk_min[CSS_MAX_TRACKS];       /* minmax() quyi chegarasi, px */
    int8_t gc_start, gc_end;               /* grid-column chiziqlari (0 — auto, manfiy — oxiridan) */
    uint8_t gc_span;                       /* span N (0 — 1) */
    /* transform (set2): faqat siljitish va masshtab. p' = s*p + t; t — px va o'z o'lchamiga nisbatan foiz */
    float tf[8];                           /* sx, sy, tx px, tx %, ty px, ty % (CSS px), burilish, qiyshayish (radian) */
    float tor[4];                          /* transform-origin: x %, x px, y %, y px (standart 50% 50%) */
    uint8_t bsz;                           /* box-sizing: 1 — border-box */
    /* grid qatorlari (set2) */
    int8_t gr_start, gr_end;               /* grid-row chiziqlari (0 — auto, manfiy — oxiridan) */
    uint8_t gr_span;
    uint32_t garea;                        /* grid-area: nom (xesh), 0 — yo'q */
    uint8_t nrtrack;                       /* grid-template-rows */
    uint8_t rtrk_unit[CSS_MAX_TRACKS];
    int16_t rtrk_v[CSS_MAX_TRACKS], rtrk_min[CSS_MAX_TRACKS];
    uint8_t rauto_unit;                    /* grid-auto-rows (bitta) */
    int16_t rauto_v, rauto_min;
    uint8_t narea, arows, acols;           /* grid-template-areas: nomlangan to'rtburchaklar (0 dan, oxiri kiritilgan) */
    struct { uint32_t h; uint8_t r0, c0, r1, c1; } area[CSS_MAX_AREAS];
    /* opacity va animatsiya (set2) */
    float opacity;                         /* 0..1 */
    uint8_t anim_set;                      /* CA_* */
    uint8_t anim_dir, anim_fill, anim_paused;
    uint32_t anim_name;                    /* @keyframes nomi (css_hash), 0 — none */
    float anim_dur, anim_delay, anim_iter; /* soniya; iter < 0 — infinite */
    css_ease_t anim_ease;
    uint8_t tr_set;                        /* CT_* */
    uint8_t tr_n, tr_nd, tr_ndl, tr_ne;    /* ro'yxatlar uzunligi */
    uint8_t tr_prop[CSS_MAX_TRANS];        /* CSS_TP_* niqobi (0 — bizda chizilmaydigan xususiyat) */
    float tr_dur[CSS_MAX_TRANS], tr_delay[CSS_MAX_TRANS];
    css_ease_t tr_ease[CSS_MAX_TRANS];
    /* content (set2, ::before/::after): UTF-8; attr(x) — "\x01x\x01" ko'rinishida. none — content_none */
    char content[48];
    uint8_t content_none;
    css_grad_t grad;                       /* set2 CP2_GRAD */
    css_shadow_t shadow;                   /* set2 CP2_SHADOW */
    char ffam[64];                         /* font-family: kichik harfli, vergul bilan (qo'shtirnoqsiz) */
    css_shadow_t tshadow;                  /* text-shadow (birinchisi) */
    css_filter_t filter;
} css_decl_t;

/* @keyframes bosqichi: off — 0..1; has: 1 — transform, 2 — opacity, 4 — o'z vaqt funksiyasi */
typedef struct {
    float off;
    uint8_t has;
    float tf[8];
    float opacity;
    css_ease_t ease;
} css_kf_t;

typedef struct css_sheet css_sheet_t;

/* Element holati (psevdo-klasslar uchun) */
enum {
    CSS_ST_CHECKED = 1, CSS_ST_DISABLED = 2, CSS_ST_FOCUS = 4, CSS_ST_EMPTY = 8,
    CSS_ST_ROOT = 16, CSS_ST_LINK = 32, CSS_ST_FORM = 64, /* forma elementi (:enabled uchun) */
};
/* Selektorga kerak bo'ladigan qo'shimcha ma'lumotlar (css_need / css_sel_need) */
enum { CSS_NEED_ATTR = 1, CSS_NEED_POS = 2, CSS_NEED_PREV = 4, CSS_NEED_STATE = 8, CSS_NEED_PE = 16 /* ::before/::after */ };

/* Element (selektor tekshiruvi uchun): klass — bo'sh joy bilan ajratilgan ro'yxat. */
typedef struct css_elem {
    const char *tag, *id, *cls;
    const char *attrs;            /* "nom\x1fqiymat\x1e" ketma-ketligi (id/class/style'dan tashqari); NULL */
    int idx, cnt, tidx, tcnt;     /* qo'shnilar orasidagi o'rni (1 dan) va soni; shu tegdagilar orasida. 0 — noma'lum */
    unsigned st;                  /* CSS_ST_* */
    const void *ctx, *node;       /* prev() uchun */
    int ni;
    /* oldingi qo'shni element (+ va ~ uchun); 1 — topildi */
    int (*prev)(const struct css_elem *self, struct css_elem *out);
} css_elem_t;

css_sheet_t *css_new(void);
void css_free(css_sheet_t *s);
/* Uslublar jadvalini qo'shadi (manba tartibi bo'yicha keyingi). */
void css_parse(css_sheet_t *s, const char *text, int len);
int css_rule_count(const css_sheet_t *s);
/* style="" qiymati: e'lonlar ro'yxati. */
void css_parse_decls(const char *text, int len, css_decl_t *out);
/* chain[0..n-1] — ildizdan elementgacha (oxirgisi — elementning o'zi). inline — style="" (NULL bo'lishi mumkin). */
void css_compute(const css_sheet_t *s, const css_elem_t *chain, int n, const css_decl_t *inline_, css_decl_t *out);
/* Psevdo-element uslubi: pe — 1 (::before) yoki 2 (::after). */
void css_compute_pe(const css_sheet_t *s, const css_elem_t *chain, int n, int pe, css_decl_t *out);
/* Selektor ro'yxati (JavaScript uchun). NULL — qo'llanmaydigan selektor. */
typedef struct css_sel css_sel_t;
css_sel_t *css_sel_compile(const char *sel);
int css_sel_match(const css_sel_t *s, const css_elem_t *chain, int n);
void css_sel_free(css_sel_t *s);
/* CSS_NEED_* — selektor/jadval qaysi ma'lumotlardan foydalanadi */
int css_sel_need(const css_sel_t *s);
int css_need(const css_sheet_t *s);
/* d da berilgan xususiyatlarni o ga ko'chiradi (o'ng tomondagi ustun). */
void css_decl_merge(css_decl_t *o, const css_decl_t *d);
/* Nomlar xeshi (@keyframes / animation-name). */
uint32_t css_hash(const char *s, int n);
/* @keyframes name: bosqichlar off bo'yicha tartiblangan; soni (0 — yo'q). Keyingi e'lon ustun. */
int css_keyframes(const css_sheet_t *s, uint32_t name, const css_kf_t **out);
/* Vaqt funksiyasining qiymati (t — 0..1). */
float css_ease_eval(const css_ease_t *e, float t);
/* Standart "ease" */
extern const css_ease_t css_ease_default;
/* Keyingi css_parse uchun jadval manzili (@font-face url'lari shunga nisbatan). NULL — hujjat. */
void css_set_base(css_sheet_t *s, const char *base);
/* @font-face qoidalari */
int css_font_faces(const css_sheet_t *s, const css_face_t **out);
/* Rang matnini o'qish (#rgb, #rrggbb, rgb(), nomlar). 1 — muvaffaqiyat. */
int css_color(const char *v, int n, uint32_t *out);

#endif
