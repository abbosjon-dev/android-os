/* Nur OS — ichki ilovalar jarayoni ("apphost").
 *
 *   apphost <id>
 *
 * Tizimga kiritilgan ilovani (system/ui/apps/) alohida jarayonda ishga tushiradi.
 * Ilova yiqilsa — faqat shu jarayon to'xtaydi, tizim ishlashda davom etadi.
 */
#include <stdio.h>

#include "apps.h"
#include "runtime.h"

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "foydalanish: apphost <ilova-id>\n");
        return 2;
    }
    const app_t *app = app_find(argv[1]);
    if (!app) {
        fprintf(stderr, "apphost: noma'lum ilova: %s\n", argv[1]);
        return 2;
    }
    return nur_app_run(app);
}
