#include <stdint.h>
#include <string.h>
#include <kernel/idt.h>

struct idt_entry {
    uint16_t off_lo;
    uint16_t sel;
    uint8_t  zero;
    uint8_t  flags;
    uint16_t off_hi;
} __attribute__((packed));

static struct idt_entry idt[256] __attribute__((aligned(8)));

static struct {
    uint16_t limit;
    uint32_t base;
} __attribute__((packed)) idtr;

extern uint32_t isr_table[32];
extern void irq1(void);
extern void irq12(void);

static void gate(int n, uint32_t off, uint8_t flags)
{
    idt[n].off_lo = off & 0xFFFF;
    idt[n].sel    = 0x08;
    idt[n].zero   = 0;
    idt[n].flags  = flags;
    idt[n].off_hi = (off >> 16) & 0xFFFF;
}

extern uint32_t irq_table[16];

void idt_init(void)
{
    memset(idt, 0, sizeof(idt));

    for (int i = 0; i < 32; i++)
        gate(i, isr_table[i], 0x8E);

    for (int i = 0; i < 16; i++)
        gate(0x20 + i, irq_table[i], 0x8E);

    idtr.limit = sizeof(idt) - 1;
    idtr.base  = (uint32_t)idt;
    __asm__ volatile ("lidt %0" : : "m"(idtr));
}