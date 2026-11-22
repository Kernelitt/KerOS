#pragma once
int  kbd_init(void);
void kbd_irq(void);
void kbd_reset(void);
int kbd_getchar(void);
int kbd_getline(char *buf, uint32_t max);
int kbd_poll_char(void);