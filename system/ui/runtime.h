/* Nur OS — ilova jarayoni (SDK).
 *
 *   #include "runtime.h"
 *   static const app_t app = { .id = "uz.misol.salom", .title = "Salom", .draw = draw, .event = event };
 *   int main(void) { return nur_app_run(&app); }
 */
#ifndef NUR_RUNTIME_H
#define NUR_RUNTIME_H

#include "ui.h"

/* Ilovani ishga tushiradi va shell yopilguncha ishlaydi. */
int nur_app_run(const app_t *app);

/* Ovoz: app->audio() dan namunalar olib halqa buferga yozadi (runtime va shell ichki rejimi).
 * 1 — ovoz chiqyapti (buferda namunalar bor). */
int nur_audio_pump(const app_t *app);

#endif
