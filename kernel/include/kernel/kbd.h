#pragma once
#include <stdint.h>

int  kbd_init(void);
void kbd_feed(uint8_t sc);
int  kbd_getchar(void);
int  kbd_poll_char(void);
int  kbd_getline(char *buf, uint32_t max);
void kbd_reset(void);