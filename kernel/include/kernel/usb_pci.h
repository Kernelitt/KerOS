#pragma once
#include <stdint.h>

typedef struct {
    uint8_t  bus, dev, fn;
    uint16_t vendor, device;
    uint8_t  progif;
    uint8_t  irq;
    uint32_t bar0, bar1;
    uint64_t mmio_phys;
    int      is_mmio;
} usb_hc_t;

#define USB_HC_MAX 8

int  usb_pci_scan(usb_hc_t *out, int max);
void usb_pci_report(void);
void usb_pci_enable(const usb_hc_t *h);
const char *usb_progif_name(uint8_t progif);
void     usb_pci_summary(void);
uint32_t pci_cfg_read(uint8_t b, uint8_t d, uint8_t f, uint8_t off);
void     pci_cfg_write(uint8_t b, uint8_t d, uint8_t f, uint8_t off, uint32_t v);