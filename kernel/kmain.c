#include <stdint.h>
#include <kernel/boot.h>
#include <kernel/console.h>
#include <kernel/io.h>
#include <kernel/idt.h>
#include <kernel/pic.h>
#include <kernel/acpi.h>
#include <kernel/power.h>
#include <kernel/gdt.h>
#include <kernel/ata.h>
#include <kernel/kerfs.h>
#include <kernel/prog.h>
#include <kernel/vbe.h>
#include <kernel/sysinfo.h>
#include <kernel/pmm.h>
#include <kernel/vmm.h>
#include <kernel/heap.h>
#include <kernel/irq.h>
#include <kernel/drv.h>
#include <kernel/drv_mem.h>
#include <kernel/kbd.h>
#include <kernel/mouse.h>
#include <kernel/usb_pci.h>
#include <kernel/ps2_core.h>
#include <kernel/xhci.h>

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
    kprintf(" ##   ###                    .####.    :####:        .####.       #######   ##\n");    
    kprintf(" ##   ##                     ######   :######        ######       #######   ##\n");    
    kprintf(" ## :##:                    :##  ##:  ##:  :#       :##  ##:      ##        ##\n");    
    kprintf(" ##.##:    .####:   ##.#### ##:  :##  ##            ##:  :##      ##        ##\n");    
    kprintf(" #####    .######:  ####### ##    ##  ###:          ##    ##      ##### .   ##\n");    
    kprintf(" #####    ##:  :##  ###.    ##    ##  :#####:       ## ## ##      #######.  ##\n");    
    kprintf(" #####:   ########  ##      ##    ##   .#####:      ## ## ##      #:  .###  ##\n");    
    kprintf(" ##::##   ########  ##      ##    ##      :###      ##    ##            ##  ##\n");    
    kprintf(" ##  ##   ##        ##      ##:  :##        ##      ##:  :##            ##    \n");    
    kprintf(" ##  :##  ###.  :#  ##      :##  ##:  #:.  :##      :##  ##:  ##  #:  .###    \n");    
    kprintf(" ##   ##  .#######  ##       ######   #######:       ######   ##  #######.  ##\n");
    kprintf(" ##   :##  .#####:  ##       .####.   .#####:        .####.   ##  :#### .   ##\n");

    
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

    kprintf("usable    : %u MiB (approx)\n", (uint32_t)(usable >> 20));


    gdt_init();
    idt_init();
    pic_remap();
    irq_init();


    kbd_init();  
    mouse_init();

    
    acpi_init();

    sysinfo_init(bi_phys);

    pmm_init(bi_phys);
    vmm_init();
    heap_init();
    drv_mem_init();
    drv_init();
    vbe_init();

    usb_pci_report();
    xhci_probe_all();

    /* --- ввод ДО файловой системы --- */
    __asm__ volatile ("sti");

    int fb = ps2_core_start(1, 1);
    kprintf("ps2: built-in kbd=%d mouse=%d\n", fb & 1, (fb >> 1) & 1);

    input_selftest();

    ps2_core_stop();

    /* --- файловая система и загружаемые драйверы --- */
    int fs_ok = (kerfs_init(KERFS_START_LBA) == 0);

    int k_ok = 0, m_ok = 0;

    if (fs_ok) {
        k_ok = (drv_load("/system/drivers/ps2kbd.drv") == 0);
        m_ok = (drv_load("/system/drivers/ps2mouse.drv") == 0);
    } else {
        kprintf("init: filesystem unavailable\n");
    }

    if (!k_ok || !m_ok) {
        int r = ps2_core_start(!k_ok, !m_ok);
        kprintf("ps2: fallback armed kbd=%d mouse=%d\n", r & 1, (r >> 1) & 1);
    }
    init_autostart();
    usb_pci_summary();
    xhci_summary();

    for (;;) {
        char line[128];
        if (kbd_getline(line, sizeof line) < 0)
            break;
        if (line[0] == 0)
            continue;
        kprintf("cmd: %s\n", line);
        usb_pci_report();
    }
}