#include <stdint.h>
#include <kernel/console.h>
#include <kernel/io.h>

#define VGA_MEM ((volatile uint16_t *)0xC00B8000u)
#define VW 80u
#define VH 25u

static uint32_t cx, cy;
static uint8_t attr = 0x07;
static int wrap_pending;

static void hw_cursor(void)
{
    uint16_t pos = (uint16_t)(cy * VW + cx);

    outb(0x3D4, 0x0F);
    outb(0x3D5, (uint8_t)(pos & 0xFF));
    outb(0x3D4, 0x0E);
    outb(0x3D5, (uint8_t)((pos >> 8) & 0xFF));
}

static void scroll(void)
{
    for (uint32_t y = 1; y < VH; y++)
        for (uint32_t x = 0; x < VW; x++)
            VGA_MEM[(y - 1) * VW + x] = VGA_MEM[y * VW + x];

    for (uint32_t x = 0; x < VW; x++)
        VGA_MEM[(VH - 1) * VW + x] = ((uint16_t)attr << 8) | ' ';
}

static void newline(void)
{
    cx = 0;
    wrap_pending = 0;
    cy++;

    if (cy >= VH) {
        scroll();
        cy = VH - 1;
    }
}

void scr_clear(void)
{
    for (uint32_t i = 0; i < VW * VH; i++)
        VGA_MEM[i] = ((uint16_t)attr << 8) | ' ';

    cx = 0;
    cy = 0;
    wrap_pending = 0;
    hw_cursor();
}

void scr_goto(uint32_t x, uint32_t y)
{
    if (x >= VW) x = VW - 1;
    if (y >= VH) y = VH - 1;

    cx = x;
    cy = y;
    wrap_pending = 0;
    hw_cursor();
}

void scr_color(uint8_t fg, uint8_t bg)
{
    attr = (uint8_t)(((bg & 0x0F) << 4) | (fg & 0x0F));
}

void scr_size(uint32_t *w, uint32_t *h)
{
    if (w) *w = VW;
    if (h) *h = VH;
}

void scr_cursor(int on)
{
    outb(0x3D4, 0x0A);
    uint8_t v = inb(0x3D5);

    outb(0x3D4, 0x0A);
    outb(0x3D5, on ? (uint8_t)(v & 0x1F) : (uint8_t)(v | 0x20));
}

static void putc_raw(char c)
{
    if (wrap_pending)
        newline();

    switch (c) {
    case '\n':
        newline();
        break;

    case '\r':
        cx = 0;
        wrap_pending = 0;
        break;

    case '\t': {
        uint32_t nx = (cx + 8) & ~7u;

        if (nx >= VW)
            newline();
        else
            cx = nx;

        break;
    }

    case '\b':
        if (wrap_pending) {
            wrap_pending = 0;
        } else if (cx > 0) {
            cx--;
        }
        break;

    default:
        VGA_MEM[cy * VW + cx] = ((uint16_t)attr << 8) | (uint8_t)c;

        if (cx + 1 < VW)
            cx++;
        else
            wrap_pending = 1;

        break;
    }
}

void scr_putc(char c)
{
    putc_raw(c);
    hw_cursor();
}

void scr_puts(const char *s)
{
    while (*s)
        putc_raw(*s++);

    hw_cursor();
}

void vga_init(void)
{
    attr = 0x07;
    scr_clear();
}