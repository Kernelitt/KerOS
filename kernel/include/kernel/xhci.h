#pragma once
#include <stdint.h>
#include <kernel/usb_pci.h>

void xhci_probe_all(void);
void xhci_summary(void);
void xhci_hid_poll(void);
void xhci_hid_selftest(void);
int xhci_irq_enabled(void);
void usb_msc_selftest(void);