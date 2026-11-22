#include <stdint.h>
#include <kernel/boot.h>
#include <kernel/console.h>
#include <kernel/io.h>
#include <kernel/idt.h>
#include <kernel/pic.h>
#include <kernel/kbd.h>
#include <kernel/acpi.h>
#include <kernel/power.h>
#include <kernel/gdt.h>
#include <kernel/ata.h>
#include <kernel/kerfs.h>
#include <kernel/prog.h>
#include <kernel/mouse.h>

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
    kprintf("\n=== KerOS x32 v0.3 ===\n");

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
        uint64_t base = ((uint64_t)e[i].base_hi << 32) | e[i].base_lo;
        uint64_t len  = ((uint64_t)e[i].len_hi  << 32) | e[i].len_lo;
        uint64_t end  = base + len;

        kprintf("  [%u] %08x%08x .. %08x%08x  %s\n", i,
                (uint32_t)(base >> 32), (uint32_t)base,
                (uint32_t)(end  >> 32), (uint32_t)end,
                e820_type(e[i].type));
        if (e[i].type == 1) usable += ((uint64_t)e[i].len_hi << 32) | e[i].len_lo;
    }
    /* деление 64-битного пока избегаем: нет libgcc */
    kprintf("usable    : %u MiB (approx)\n", (uint32_t)(usable >> 20));


    gdt_init();
    idt_init();
    pic_remap();


    if (kbd_init() == 0)
        kprintf("kbd: PS/2 ready\n");
    else
        kprintf("kbd: no PS/2 controller\n");
    if (mouse_init() != 0)
        kprintf("mouse: no PS/2 mouse detected\n");


    acpi_init();

    kerfs_init(KERFS_START_LBA);

    
    __asm__ volatile ("sti");

    kprintf("\nstarting init...\n");
    init_autostart();

    kprintf("init finished, halting\n");

    for (;;)
        __asm__ volatile ("cli; hlt");
}