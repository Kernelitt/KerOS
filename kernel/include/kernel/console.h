#pragma once
#include <stdint.h>
#include <kernel/colors.h>

/* Логирование: VGA + serial + debugcon */
void console_init(void);
void console_putc(char c);
void kprintf(const char *fmt, ...);
void panic(const char *fmt, ...) __attribute__((noreturn));

/* Экран: только VGA. Нужно для полноэкранных программ,
   чтобы отрисовка не улетала в медленный serial. */
void scr_clear(void);
void scr_goto(uint32_t x, uint32_t y);
void scr_color(uint8_t fg, uint8_t bg);
void scr_putc(char c);
void scr_puts(const char *s);
void scr_size(uint32_t *w, uint32_t *h);
void scr_cursor(int on);