#pragma once
#include <stdint.h>

int  mouse_init(void);
void mouse_feed(int32_t dx, int32_t dy, uint32_t buttons);
void mouse_center(void);
void mouse_get_state(int32_t *x, int32_t *y, uint32_t *buttons);
int  mouse_poll(int32_t *x, int32_t *y, uint32_t *buttons);
void mouse_get_debug(int32_t *dx, int32_t *dy, uint32_t *packets);
void mouse_set_bounds(uint32_t w, uint32_t h);
uint32_t mouse_get_irq_count(void);