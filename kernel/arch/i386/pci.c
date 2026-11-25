#include <stdint.h>
#include <kernel/io.h>
#include <kernel/pci.h>
#include <kernel/console.h>

uint32_t pci_read32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off)
{
    uint32_t addr = 0x80000000u
                  | ((uint32_t)bus  << 16)
                  | ((uint32_t)slot << 11)
                  | ((uint32_t)func << 8)
                  | (off & 0xFCu);

    outl(0xCF8, addr);
    return inl(0xCFC);
}

uint16_t pci_vendor(uint8_t bus, uint8_t slot, uint8_t func)
{
    return (uint16_t)(pci_read32(bus, slot, func, 0x00) & 0xFFFFu);
}

uint16_t pci_device(uint8_t bus, uint8_t slot, uint8_t func)
{
    return (uint16_t)(pci_read32(bus, slot, func, 0x00) >> 16);
}

uint32_t pci_class(uint8_t bus, uint8_t slot, uint8_t func)
{
    return pci_read32(bus, slot, func, 0x08) >> 8;
}

uint32_t pci_bar(uint8_t bus, uint8_t slot, uint8_t func, uint8_t idx)
{
    if (idx > 5)
        return 0;

    return pci_read32(bus, slot, func, (uint8_t)(0x10 + idx * 4));
}

int pci_find_vga(uint8_t *bus, uint8_t *slot, uint8_t *func)
{
    for (uint8_t s = 0; s < 32; s++) {
        if (pci_vendor(0, s, 0) == 0xFFFF)
            continue;

        if ((pci_class(0, s, 0) >> 8) == 0x0300u) {
            *bus = 0;
            *slot = s;
            *func = 0;
            return 0;
        }
    }

    return -1;
}

void pci_list(void)
{
    for (uint8_t s = 0; s < 32; s++) {
        for (uint8_t f = 0; f < 8; f++) {
            uint16_t v = pci_vendor(0, s, f);

            if (v == 0xFFFF) {
                if (f == 0)
                    break;
                continue;
            }

            kprintf("pci %02x:%02x.%x  %04x:%04x  class %06x\n", 0, s, f, v, pci_device(0, s, f), pci_class(0, s, f));
        }
    }
}