#pragma once
#include <stdint.h>

int  mouse_init(void);
void mouse_irq(void);

void mouse_get_state(int32_t *x, int32_t *y, uint32_t *buttons);
int  mouse_poll(int32_t *x, int32_t *y, uint32_t *buttons);