#include <kernel/kapi.h>
#include <kernel/colors.h>

PROGRAM_ENTRY void prog_main(kapi_t *api)
{
    api->scr_color(COL_LCYAN, COL_BLACK);
    api->printf("hello from user program\n");
    api->scr_color(COL_LGREY, COL_BLACK);

    api->printf("press any key...\n");
    api->getc();
}