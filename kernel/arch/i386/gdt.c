#include <stdint.h>
#include <kernel/gdt.h>

struct gdt_entry {
    uint16_t limit_lo;
    uint16_t base_lo;
    uint8_t  base_mid;
    uint8_t  access;
    uint8_t  gran;
    uint8_t  base_hi;
} __attribute__((packed));

static struct gdt_entry gdt[3] __attribute__((aligned(8)));

static struct {
    uint16_t limit;
    uint32_t base;
} __attribute__((packed)) gdtr;

extern void gdt_flush(uint32_t gdtr_addr);

static void flat_entry(int n, uint8_t access)
{
    gdt[n].limit_lo = 0xFFFF;
    gdt[n].base_lo  = 0;
    gdt[n].base_mid = 0;
    gdt[n].access   = access;
    gdt[n].gran     = 0xCF;   /* 4K gran, 32-bit, limit[19:16] = 0xF */
    gdt[n].base_hi  = 0;
}

void gdt_init(void)
{
    gdt[0].limit_lo = 0;
    gdt[0].base_lo  = 0;
    gdt[0].base_mid = 0;
    gdt[0].access   = 0;
    gdt[0].gran     = 0;
    gdt[0].base_hi  = 0;

    flat_entry(1, 0x9A);   /* 0x08 code */
    flat_entry(2, 0x92);   /* 0x10 data */

    gdtr.limit = sizeof(gdt) - 1;
    gdtr.base  = (uint32_t)gdt;

    gdt_flush((uint32_t)&gdtr);
}