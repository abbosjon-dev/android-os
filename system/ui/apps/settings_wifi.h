/* Nur OS — Sozlamalar ichidagi Wi-Fi sahifasi. */
#ifndef NUR_SETTINGS_WIFI_H
#define NUR_SETTINGS_WIFI_H

#include "../ui.h"

void wifi_page_open(void);
void wifi_page_draw(surface_t *s, rect_t c);
/* 1 — orqaga (Sozlamalar bosh sahifasiga). */
int wifi_page_event(const event_t *ev, rect_t c);
int wifi_page_tick(void);
int wifi_page_keyboard(void);
void wifi_summary(char *out, int len);

#endif
