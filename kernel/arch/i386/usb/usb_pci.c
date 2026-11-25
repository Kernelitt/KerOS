#include <stdint.h>
#include <kernel/io.h>
#include <kernel/console.h>
#include <kernel/usb_pci.h>

#define PCI_ADDR  0xCF8
#define PCI_DATA  0xCFC
#define MAX_DEPTH 6

static usb_hc_t hc[USB_HC_MAX];
static int hc_count;
static int dev_total;
static int bridge_total;

static uint32_t pci_rd(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off)
{
    uint32_t a = 0x80000000u
               | ((uint32_t)bus << 16)
               | ((uint32_t)dev << 11)
               | ((uint32_t)fn  << 8)
               | (off & 0xFCu);
    outl(PCI_ADDR, a);
    return inl(PCI_DATA);
}

static void pci_wr(uint8_t bus, uint8_t dev, uint8_t fn,
                   uint8_t off, uint32_t val)
{
    uint32_t a = 0x80000000u
               | ((uint32_t)bus << 16)
               | ((uint32_t)dev << 11)
               | ((uint32_t)fn  << 8)
               | (off & 0xFCu);
    outl(PCI_ADDR, a);
    outl(PCI_DATA, val);
}

uint32_t pci_cfg_read(uint8_t b, uint8_t d, uint8_t f, uint8_t off)
{ return pci_rd(b, d, f, off); }

void pci_cfg_write(uint8_t b, uint8_t d, uint8_t f, uint8_t off, uint32_t v)
{ pci_wr(b, d, f, off, v); }

const char *usb_progif_name(uint8_t p)
{
    switch (p) {
    case 0x00: return "UHCI";
    case 0x10: return "OHCI";
    case 0x20: return "EHCI";
    case 0x30: return "xHCI";
    case 0x40: return "USB4-HI";
    case 0xFE: return "USB-device";
    default:   return "unknown";
    }
}

static void scan_bus(uint8_t bus, int depth);

static void visit(uint8_t bus, uint8_t dev, uint8_t fn, int depth)
{
    uint32_t id = pci_rd(bus, dev, fn, 0x00);
    if ((id & 0xFFFFu) == 0xFFFFu)
        return;

    uint32_t cl = pci_rd(bus, dev, fn, 0x08);
    uint8_t base = (uint8_t)(cl >> 24);
    uint8_t sub  = (uint8_t)(cl >> 16);
    uint8_t pi   = (uint8_t)(cl >> 8);

    dev_total++;

    /* печатаем только интересное: мосты, накопители, видео, serial bus */
    if (base == 0x06 || base == 0x0C || base == 0x01 || base == 0x03)
        kprintf("pci: %02x:%02x.%x %04x:%04x %02x%02x%02x\n",
                bus, dev, fn,
                (uint16_t)(id & 0xFFFFu), (uint16_t)(id >> 16),
                base, sub, pi);

    if (base == 0x0C && sub == 0x03 && hc_count < USB_HC_MAX) {
        usb_hc_t *h = &hc[hc_count++];

        h->bus    = bus;
        h->dev    = dev;
        h->fn     = fn;
        h->vendor = (uint16_t)(id & 0xFFFFu);
        h->device = (uint16_t)(id >> 16);
        h->progif = pi;
        h->bar0   = pci_rd(bus, dev, fn, 0x10);
        h->bar1   = pci_rd(bus, dev, fn, 0x14);
        h->irq    = (uint8_t)(pci_rd(bus, dev, fn, 0x3C) & 0xFFu);

        if (h->bar0 & 1u) {
            h->is_mmio   = 0;
            h->mmio_phys = h->bar0 & ~3u;
        } else {
            h->is_mmio = 1;
            uint32_t type = (h->bar0 >> 1) & 3u;
            if (type == 2u)
                h->mmio_phys = ((uint64_t)h->bar1 << 32) | (h->bar0 & ~0xFu);
            else
                h->mmio_phys = h->bar0 & ~0xFu;
        }
    }

    uint32_t hdr = pci_rd(bus, dev, fn, 0x0C);
    uint8_t ht = (uint8_t)((hdr >> 16) & 0x7Fu);

    if (ht == 1) {
        uint32_t buses = pci_rd(bus, dev, fn, 0x18);
        uint8_t sec = (uint8_t)(buses >> 8);

        if (sec && sec != bus) {
            bridge_total++;
            kprintf("pci:   %02x:%02x.%x bridge -> bus %02x\n",
                    bus, dev, fn, sec);
            scan_bus(sec, depth + 1);
        }
    }
}

static void scan_bus(uint8_t bus, int depth)
{
    if (depth > MAX_DEPTH)
        return;

    for (uint8_t dev = 0; dev < 32; dev++) {
        uint32_t id0 = pci_rd(bus, dev, 0, 0x00);
        if ((id0 & 0xFFFFu) == 0xFFFFu)
            continue;

        uint32_t hdr = pci_rd(bus, dev, 0, 0x0C);
        int funcs = ((hdr >> 16) & 0x80u) ? 8 : 1;

        for (int fn = 0; fn < funcs; fn++)
            visit(bus, dev, (uint8_t)fn, depth);
    }
}

static void do_scan(void)
{
    hc_count = 0;
    dev_total = 0;
    bridge_total = 0;
    scan_bus(0, 0);
}

int usb_pci_scan(usb_hc_t *out, int max)
{
    do_scan();

    int n = hc_count < max ? hc_count : max;
    for (int i = 0; i < n; i++)
        out[i] = hc[i];

    return n;
}

void usb_pci_enable(const usb_hc_t *h)
{
    uint32_t cmd = pci_rd(h->bus, h->dev, h->fn, 0x04);
    cmd |= (1u << 1) | (1u << 2);
    cmd &= ~(1u << 10);
    pci_wr(h->bus, h->dev, h->fn, 0x04, cmd);
}

/* короткая сводка — влезает на один экран */
void usb_pci_summary(void)
{
    kprintf("pci: %d devices, %d bridges\n", dev_total, bridge_total);

    if (!hc_count) {
        kprintf("usb: no host controllers\n");
        return;
    }

    for (int i = 0; i < hc_count; i++) {
        usb_hc_t *h = &hc[i];
        kprintf("usb: %02x:%02x.%x %04x:%04x %s mmio=%08x irq%u\n",
                h->bus, h->dev, h->fn, h->vendor, h->device,
                usb_progif_name(h->progif),
                (uint32_t)h->mmio_phys, h->irq);
    }
}

void usb_pci_report(void)
{
    do_scan();
    usb_pci_summary();

    for (int i = 0; i < hc_count; i++)
        usb_pci_enable(&hc[i]);
}