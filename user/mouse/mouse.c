#include <stdint.h>
#include <kernel/kapi.h>
#include <kernel/colors.h>
#include <kernel/keys.h>

#define CELL_W 8
#define CELL_H 16

static kapi_t *api;

static void put_u32(uint32_t v)
{
    char tmp[12];
    int i = 0;

    if (v == 0)
        tmp[i++] = '0';

    while (v) {
        tmp[i++] = (char)('0' + (v % 10));
        v /= 10;
    }

    while (i > 0)
        api->scr_putc(tmp[--i]);
}

static void put_i32(int32_t v)
{
    if (v < 0) {
        api->scr_putc('-');
        v = -v;
    }

    put_u32((uint32_t)v);
}

static void fill_line(uint32_t y, uint8_t fg, uint8_t bg)
{
    api->scr_color(fg, bg);
    api->scr_goto(0, y);

    for (int i = 0; i < 80; i++)
        api->scr_putc(' ');
}

static void draw_status(int32_t x, int32_t y, uint32_t btns)
{
    fill_line(24, COL_BLACK, COL_LGREY);

    api->scr_goto(0, 24);
    api->scr_puts("x=");
    put_i32(x);
    api->scr_puts(" y=");
    put_i32(y);
    api->scr_puts(" btn=");
    put_u32(btns);
    api->scr_puts("   Esc quit");
}

static void draw_cursor(int cx, int cy, uint32_t btns)
{
    char c = '*';

    if (btns & 1)
        c = 'L';
    else if (btns & 2)
        c = 'R';
    else if (btns & 4)
        c = 'M';

    api->scr_color(COL_YELLOW, COL_BLUE);
    api->scr_goto((uint32_t)cx, (uint32_t)cy);
    api->scr_putc(c);
}

static int clamp_cell_x(int32_t x)
{
    int v = (int)(x / CELL_W);

    if (v < 0)
        v = 0;

    if (v > 79)
        v = 79;

    return v;
}

static int clamp_cell_y(int32_t y)
{
    int v = (int)(y / CELL_H);

    if (v < 1)
        v = 1;

    if (v > 23)
        v = 23;

    return v;
}

PROGRAM_ENTRY void prog_main(kapi_t *a)
{
    api = a;

    if (!api)
        return;

    if (api->version < 5 ||
        !api->mouse_poll ||
        !api->mouse_state ||
        !api->poll_key ||
        !api->scr_clear ||
        !api->scr_goto ||
        !api->scr_putc ||
        !api->scr_puts ||
        !api->scr_color) {
        if (api->printf)
            api->printf("mouse: kernel API v5 required\n");
        return;
    }

    api->scr_color(COL_LGREY, COL_BLUE);
    api->scr_clear();

    fill_line(0, COL_BLACK, COL_LGREY);
    api->scr_goto(0, 0);
    api->scr_puts("Mouse test. Esc to quit.");

    int32_t x, y;
    uint32_t btns;

    api->mouse_state(&x, &y, &btns);

    int cx = clamp_cell_x(x);
    int cy = clamp_cell_y(y);

    draw_status(x, y, btns);
    draw_cursor(cx, cy, btns);

    int old_cx = cx;
    int old_cy = cy;

    for (;;) {
        int k = api->poll_key();

        if (k == KEY_ESC || k == CTRL_KEY('q'))
            break;

        if (api->mouse_poll(&x, &y, &btns)) {
            int ncx = clamp_cell_x(x);
            int ncy = clamp_cell_y(y);

            if (ncx != old_cx || ncy != old_cy) {
                api->scr_color(COL_LGREY, COL_BLUE);
                api->scr_goto((uint32_t)old_cx, (uint32_t)old_cy);
                api->scr_putc(' ');

                draw_cursor(ncx, ncy, btns);

                old_cx = ncx;
                old_cy = ncy;
            } else {
                draw_cursor(ncx, ncy, btns);
            }

            draw_status(x, y, btns);
        }
    }

    api->scr_color(COL_LGREY, COL_BLACK);
    api->scr_clear();
    api->scr_goto(0, 0);
    api->scr_puts("mouse exited\n");
}