#include <stdint.h>
#include <kernel/boot.h>

#define VGA ((volatile uint16_t *)0xC00B8000u)   /* 0xB8000 в higher half */
#define W 80
#define H 25
static int cx, cy;
static const uint8_t ATTR = 0x07;

static void scroll(void) {
    for (int y = 1; y < H; y++)
        for (int x = 0; x < W; x++) VGA[(y-1)*W+x] = VGA[y*W+x];
    for (int x = 0; x < W; x++) VGA[(H-1)*W+x] = (ATTR << 8) | ' ';
}

void vga_init(void) {
    for (int i = 0; i < W*H; i++) VGA[i] = (ATTR << 8) | ' ';
    cx = cy = 0;
}

void vga_putc(char c) {
    if (c == '\n')      { cx = 0; cy++; }
    else if (c == '\r') { cx = 0; }
    else if (c == '\t') { cx = (cx + 8) & ~7; }
    else {
        VGA[cy*W + cx] = (ATTR << 8) | (uint8_t)c;
        if (++cx >= W) { cx = 0; cy++; }
    }
    if (cy >= H) { scroll(); cy = H - 1; }
}