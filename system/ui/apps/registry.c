/* Nur OS — o'rnatilgan ilovalar ro'yxati (bosh ekrandagi tartibda). */
#include <string.h>

#include "../apps.h"

const app_t *const nur_apps[] = {
    &app_clock, &app_calculator, &app_notes, &app_weather,
    &app_network, &app_monitor, &app_settings, &app_about,
    &app_store, &app_browser, &app_files, &app_gallery, &app_calendar, &app_music, /* yangi ilovalar oxiriga qo'shiladi: tartib raqami = uid */
};
const int nur_app_count = (int)(sizeof(nur_apps) / sizeof(nur_apps[0]));

const app_t *app_find(const char *id) {
    for (int i = 0; i < nur_app_count; i++)
        if (!strcmp(nur_apps[i]->id, id)) return nur_apps[i];
    return NULL;
}
