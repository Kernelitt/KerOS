#pragma once
#include <stdint.h>

uint32_t pci_read32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off);
uint16_t pci_vendor(uint8_t bus, uint8_t slot, uint8_t func);
uint16_t pci_device(uint8_t bus, uint8_t slot, uint8_t func);
uint32_t pci_class(uint8_t bus, uint8_t slot, uint8_t func);
uint32_t pci_bar(uint8_t bus, uint8_t slot, uint8_t func, uint8_t idx);

void pci_list(void);

int pci_find_vga(uint8_t *bus, uint8_t *slot, uint8_t *func);