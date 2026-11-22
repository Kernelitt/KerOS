#include <stdint.h>
#include <kernel/regs.h>
#include <kernel/console.h>
#include <kernel/io.h>
#include <kernel/pic.h>
#include <kernel/kbd.h>
#include <kernel/mouse.h>

void isr_handler(regs_t *r)
{
    if (r->vector == 0x21) {
        kbd_irq();
        pic_eoi(1);
        return;
    }

    if (r->vector >= 0x20 && r->vector < 0x30) {
        pic_eoi((uint8_t)(r->vector - 0x20));
        return;
    }

    __asm__ volatile ("cli");

    kprintf("\n*** EXCEPTION %u  err=%08x ***\n",
            r->vector, r->error);
    kprintf("EIP=%08x CS=%08x EFLAGS=%08x\n",
            r->eip, r->cs, r->eflags);
    kprintf("ESP=%08x SS=%08x\n",
            r->useresp, r->ss);

    if (r->vector == 14) {
        uint32_t cr2;
        __asm__ volatile ("mov %%cr2, %0" : "=r"(cr2));
        kprintf("CR2=%08x\n", cr2);
    }
    if (r->vector == 0x2C) {
        mouse_irq();
        pic_eoi(12);
        return;
    }
    uint32_t *ebp = (uint32_t *)r->ebp;
    for (int i = 0; i < 16 && ebp; i++) {
        kprintf("  [%u] %08x\n", i, ebp[1]);
        ebp = (uint32_t *)ebp[0];
    }

    BOCHS_BREAK();

    for (;;)
        __asm__ volatile ("hlt");
}