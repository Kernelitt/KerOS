#include <stdint.h>
#include <kernel/console.h>
#include <kernel/io.h>
#include <kernel/acpi.h>
#include <kernel/kbd.h>
#include <kernel/power.h>

static void triple_fault(void)
{
    struct {
        uint16_t limit;
        uint32_t base;
    } __attribute__((packed)) null_idtr = { 0, 0 };

    __asm__ volatile ("lidt %0" : : "m"(null_idtr));
    __asm__ volatile ("int3");

    for (;;)
        __asm__ volatile ("hlt");
}

void power_halt(void)
{
    kprintf("system halted\n");
    for (;;)
        __asm__ volatile ("cli; hlt");
}

void power_reboot(void)
{
    __asm__ volatile ("cli");
    kprintf("rebooting...\n");

    acpi_reset();
    kbd_reset();
    triple_fault();
}

static void power_delay(void)
{
    for (int i = 0; i < 100000; i++)
        io_wait();
}

void power_poweroff(void)
{
    __asm__ volatile ("cli");
    kprintf("powering off...\n");

    if (acpi_poweroff() == 0)
        power_delay();

    kprintf("acpi: trying fallback ports\n");

    outw(0x604, 0x2000);
    power_delay();

    outw(0xB004, 0x2000);
    power_delay();

    kprintf("ACPI poweroff unsupported or failed\n");
    power_halt();
}