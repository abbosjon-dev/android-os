/* Nur OS — o'rnatilgan ilovalar ro'yxati. */
#ifndef NUR_APPS_H
#define NUR_APPS_H

#include "ui.h"

extern const app_t *const nur_apps[];
extern const int nur_app_count;
const app_t *app_find(const char *id);

#endif
