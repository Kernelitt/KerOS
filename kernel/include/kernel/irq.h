#pragma once
#include <stdint.h>

typedef void (*irq_handler_t)(void);

void irq_init(void);
int  irq_install(uint8_t irq, irq_handler_t h);
void irq_remove(uint8_t irq);
void irq_mask(uint8_t irq, int enable);
void irq_dispatch(uint8_t irq);