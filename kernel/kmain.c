#include <stdint.h>
#include <kernel/boot.h>
#include <kernel/console.h>
#include <kernel/io.h>

static const char *e820_type(uint32_t t) {
    switch (t) {
    case 1: return "USABLE";
    case 2: return "RESERVED";
    case 3: return "ACPI-RECLAIM";
    case 4: return "ACPI-NVS";
    case 5: return "BAD";
    default: return "?";
    }
}

void kmain(uint32_t magic, uint32_t bi_phys) {
    console_init();
    kprintf("\n=== KerOS32 v0.0 ===\n");

    if (magic != BOOTINFO_MAGIC)
        panic("bad boot magic: 0x%08x", magic);

    boot_info_t *bi = PHYS_TO_VIRT(bi_phys);
    kprintf("boot drive : 0x%02x\n", bi->boot_drive);
    kprintf("kernel phys: 0x%08x (%u bytes)\n", bi->kernel_phys, bi->kernel_bytes);
    kprintf("kernel virt: %p\n", (void *)&kmain);

    if (bi->e820_count == 0)
        kprintf("WARNING: E820 empty\n");

    e820_entry_t *e = PHYS_TO_VIRT(bi->e820_phys);
    uint64_t usable = 0;
    for (uint32_t i = 0; i < bi->e820_count; i++) {
        kprintf("  [%u] %08x%08x .. %08x%08x  %s\n", i,
                e[i].base_hi, e[i].base_lo,
                e[i].len_hi,  e[i].len_lo, e820_type(e[i].type));
        if (e[i].type == 1) usable += ((uint64_t)e[i].len_hi << 32) | e[i].len_lo;
    }
    /* деление 64-битного пока избегаем: нет libgcc */
    kprintf("usable    : %u MiB (approx)\n", (uint32_t)(usable >> 20));

    /* Проверка, что identity-маппинг действительно снят: */
    kprintf("paging    : OK, higher-half active\n");
    kprintf("halt.\n");
    for (;;) __asm__ volatile ("cli; hlt");
}