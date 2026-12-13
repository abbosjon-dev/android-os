/* Nur OS — brauzer uchun DOM daraxti (JavaScript shu orqali sahifani o'zgartiradi).
 *
 * Hujjat (hdoc_t) teglar ro'yxati (ops) ko'rinishida saqlanadi. Skriptli sahifa uchun undan
 * daraxt quriladi (dom_build); skript daraxtni o'zgartirgach dom_sync() uni qaytadan ops'ga
 * yozadi va keyingi html_layout yangi holatni chizadi. Skriptsiz sahifalarda DOM umuman yaratilmaydi.
 */
#ifndef NUR_DOM_H
#define NUR_DOM_H

#include "html.h"

enum { DN_ELEM = 1, DN_TEXT = 3, DN_DOC = 9 };

typedef struct dattr {
    char *name, *value;
    struct dattr *next;
} dattr_t;

typedef struct dnode {
    int type;                  /* DN_* */
    int tag;                   /* teg (ichki raqam) */
    int flags;                 /* yashirin, markazlangan */
    int a, c;                  /* havola/rasm/maydon/forma indeksi; rasm alt / ro'yxat boshi */
    char *text;                /* DN_TEXT: matn; rasm: alt */
    char *id, *cls, *onclick;
    char *style;               /* JavaScript bergan style="" (asl uslub ustidan) */
    int sty0;                  /* asl style="" (doc->inl indeksi, -1) */
    int sty;                   /* yozishda ishlatiladigan indeks (-1) */
    int sty_dirty;
    dattr_t *attrs;            /* boshqa atributlar (data-*, title ...) */
    struct dnode *parent, *first, *last, *next, *prev;
    void *js;                  /* bog'langan JavaScript obyekti (browser_js boshqaradi) */
    struct dnode *all_next;    /* hujjatdagi barcha tugunlar ro'yxati */
} dnode_t;

typedef struct dom {
    dnode_t *root;             /* DN_DOC */
    dnode_t *all;
    dnode_t **by_op;           /* ops indeksi → tugun (oxirgi dom_sync'dan keyin) */
    int nby_op;
    int nnodes;                /* yaratilgan tugunlar (uzilganlari ham — hujjat bilan birga ozod bo'ladi) */
    int dirty;                 /* daraxt o'zgardi — dom_sync kerak */
    int res_changed;           /* yangi rasm/maydon qo'shildi — brauzer massivlarini kengaytiradi */
} dom_t;

/* Daraxtni quradi (bir marta). */
dom_t *dom_build(hdoc_t *d);
void dom_free(hdoc_t *d);
/* O'zgarishlarni ops'ga yozadi. 1 — yozildi (qayta joylashtirish kerak). */
int dom_sync(hdoc_t *d);
dnode_t *dom_node_at(hdoc_t *d, int op);
/* Maydon (hfield) yoki forma indeksi bo'yicha element. */
dnode_t *dom_find_res(hdoc_t *d, int tag_kind, int idx);
enum { DOM_RES_FIELD, DOM_RES_FORM };

dnode_t *dom_create_element(hdoc_t *d, const char *tagname);
dnode_t *dom_create_text(hdoc_t *d, const char *text);
dnode_t *dom_clone(hdoc_t *d, dnode_t *n, int deep);
/* ref = NULL — oxiriga. Tugun oldin boshqa joyda bo'lsa ko'chiriladi. -1 — mumkin emas (sikl). */
int dom_insert(hdoc_t *d, dnode_t *parent, dnode_t *child, dnode_t *ref);
void dom_remove(hdoc_t *d, dnode_t *n);
void dom_remove_children(hdoc_t *d, dnode_t *n);

const char *dom_tag_name(const dnode_t *n);         /* "DIV", "#text", "#document" */
char *dom_text_content(const dnode_t *n);           /* malloc */
void dom_set_text_content(hdoc_t *d, dnode_t *n, const char *text);
char *dom_inner_html(hdoc_t *d, const dnode_t *n, int outer); /* malloc */
void dom_set_inner_html(hdoc_t *d, dnode_t *n, const char *html);

/* Atributlar: id, class, style, href, src, alt, hidden, onclick, value, boshqalar. NULL — yo'q (malloc qilingan nusxa). */
char *dom_get_attr(hdoc_t *d, const dnode_t *n, const char *name);
void dom_set_checked(hdoc_t *d, dnode_t *n, int on);
void dom_set_attr(hdoc_t *d, dnode_t *n, const char *name, const char *value);
void dom_remove_attr(hdoc_t *d, dnode_t *n, const char *name);
void dom_set_class(hdoc_t *d, dnode_t *n, const char *cls);
void dom_set_id(hdoc_t *d, dnode_t *n, const char *id);
void dom_set_hidden(hdoc_t *d, dnode_t *n, int hidden);

/* Inline uslub: CSS nomi bo'yicha (masalan "background-color"). */
char *dom_style_get(const dnode_t *n, const char *prop);
void dom_style_set(hdoc_t *d, dnode_t *n, const char *prop, const char *value);

/* Selektor bo'yicha qidirish: cb 0 qaytarsa to'xtaydi. -1 — selektor qo'llanmaydi. */
int dom_query(hdoc_t *d, dnode_t *root, const char *selector, int (*cb)(dnode_t *n, void *ud), void *ud);
int dom_matches(hdoc_t *d, dnode_t *n, const char *selector);
dnode_t *dom_by_id(hdoc_t *d, const char *id);
dnode_t *dom_body(hdoc_t *d);

#endif
