#pragma once
#include <stdint.h>
void console_init(void);
void console_putc(char c);
void kprintf(const char *fmt, ...);
void panic(const char *fmt, ...) __attribute__((noreturn));