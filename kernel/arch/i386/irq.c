#include <stdint.h>
#include <kernel/irq.h>
#include <kernel/pic.h>
#include <kernel/io.h>

static irq_handler_t handlers[16];

void irq_init(void)
{
    for (int i = 0; i < 16; i++)
        handlers[i] = 0;
}

int irq_install(uint8_t irq, irq_handler_t h)
{
    if (irq >= 16)
        return -1;

    if (handlers[irq])
        return -1;

    handlers[irq] = h;
    pic_mask(irq, 1);

    if (irq >= 8)
        pic_mask(2, 1);

    return 0;
}

void irq_remove(uint8_t irq)
{
    if (irq >= 16)
        return;

    pic_mask(irq, 0);
    handlers[irq] = 0;
}

void irq_dispatch(uint8_t irq)
{
    if (irq >= 16)
        return;

    if (handlers[irq])
        handlers[irq]();

    pic_eoi(irq);
}

void irq_mask(uint8_t irq, int enable)
{
    if (irq >= 16)
        return;
    pic_mask(irq, enable);
}