#include <stdint.h>
#include <string.h>
#include <kernel/console.h>
#include <kernel/kerfs.h>
#include <kernel/heap.h>
#include <kernel/pmm.h>
#include <kernel/vmm.h>
#include <kernel/irq.h>
#include <kernel/pic.h>
#include <kernel/io.h>
#include <kernel/kbd.h>
#include <kernel/drv.h>
#include <kernel/mouse.h>
#include <kernel/drv_mem.h>
#include <kernel/acpi.h>
#include <kernel/usb_pci.h>

#define MAX_MOUSE 4
#define MAX_BLOCK 4

typedef struct {
    int  used;
    char name[20];
    uint32_t base;
} drv_slot_t;

static drv_slot_t slots[DRV_MAX];
static kdrv_api_t api;

static int m_count;

static const drv_block_ops_t *b_ops[MAX_BLOCK];
static void *b_ctx[MAX_BLOCK];
static int b_count;

/* ---------- обёртки портов ---------- */

static uint8_t  a_inb(uint16_t p)  { return inb(p); }
static uint16_t a_inw(uint16_t p)  { return inw(p); }
static uint32_t a_inl(uint16_t p)  { return inl(p); }
static void a_outb(uint16_t p, uint8_t v)  { outb(p, v); }
static void a_outw(uint16_t p, uint16_t v) { outw(p, v); }
static void a_outl(uint16_t p, uint32_t v) { outl(p, v); }

static void *a_alloc(uint32_t n) { return kmalloc(n); }
static void  a_free(void *p)     { kfree(p); }

static int a_irq_install(uint8_t irq, void (*h)(void))
{
    return irq_install(irq, h);
}

/* ---------- регистрация устройств ---------- */


static int reg_block(const drv_block_ops_t *ops, void *ctx)
{
    if (!ops || !ops->read || b_count >= MAX_BLOCK)
        return -1;

    b_ops[b_count] = ops;
    b_ctx[b_count] = ctx;
    b_count++;

    kprintf("drv: block '%s' registered\n", ops->name ? ops->name : "?");
    return 0;
}

/* Блочный слой: если драйвер зарегистрирован — используем его,
   иначе падаем на встроенный ATA. Это позволяет выносить ATA постепенно. */

int drv_block_read(uint32_t lba, uint32_t n, void *buf)
{
    if (b_count > 0)
        return b_ops[0]->read(b_ctx[0], lba, n, buf);

    return -1;
}

int drv_block_write(uint32_t lba, uint32_t n, const void *buf)
{
    if (b_count > 0)
        return b_ops[0]->write(b_ctx[0], lba, n, buf);

    return -1;
}

/* ---------- инициализация API ---------- */

void drv_init(void)
{
    memset(slots, 0, sizeof(slots));
    memset(&api, 0, sizeof(api));

    m_count = 0;
    b_count = 0;

    api.abi           = KDRV_ABI;
    api.log           = kprintf;
    api.alloc         = a_alloc;
    api.free          = a_free;

    api.inb           = a_inb;
    api.inw           = a_inw;
    api.inl           = a_inl;

    api.outb          = a_outb;
    api.outw          = a_outw;
    api.outl          = a_outl;

    api.irq_install   = a_irq_install;
    api.irq_remove    = irq_remove;
    api.irq_mask      = pic_mask;

    api.register_block = reg_block;

    api.kbd_feed   = kbd_feed;
    api.mouse_feed = mouse_feed;

    api.mmio_map  = drv_mmio_map;
    api.dma_alloc = drv_dma_alloc;
    api.dma_free  = drv_dma_free;
    api.dma_phys  = drv_dma_phys;
    api.udelay    = acpi_udelay;
    api.pci_read  = pci_cfg_read;
    api.pci_write = pci_cfg_write;

    kprintf("drv: manager ready, %u slots\n", (uint32_t)DRV_MAX);
}

/* ---------- загрузка ---------- */

static int slot_index(uint32_t base)
{
    if (base < DRV_AREA_START)
        return -1;

    uint32_t off = base - DRV_AREA_START;

    if (off % DRV_SLOT_SIZE)
        return -1;

    uint32_t idx = off / DRV_SLOT_SIZE;

    if (idx >= DRV_MAX)
        return -1;

    return (int)idx;
}

static int map_slot(uint32_t base, uint32_t bytes)
{
    for (uint32_t off = 0; off < bytes; off += 4096u) {
        uint32_t phys = pmm_alloc_page();

        if (!phys)
            return -1;

        if (vmm_map(base + off, phys, 4096u, VMM_RW)) {
            pmm_free_page(phys);
            return -1;
        }
    }

    return 0;
}

int drv_load(const char *path)
{
    uint32_t len = 0;

    if (kerfs_filesize(path, &len)) {
        kprintf("drv: cannot stat %s\n", path);
        return -1;
    }

    if (len < KDRV_HDR_SIZE || len > DRV_SLOT_SIZE) {
        kprintf("drv: %s bad size %u\n", path, len);
        return -1;
    }

    /* читаем ВЕСЬ файл во временный буфер */
    void *tmp = kmalloc(len);

    if (!tmp) {
        kprintf("drv: no memory for %s\n", path);
        return -1;
    }

    uint32_t got = 0;

    if (kerfs_read_file(path, tmp, len, &got) || got != len) {
        kprintf("drv: cannot read %s\n", path);
        kfree(tmp);
        return -1;
    }

    const kdrv_header_t *h = (const kdrv_header_t *)tmp;

    if (h->magic[0] != 'K' || h->magic[1] != 'D' ||
        h->magic[2] != 'R' || h->magic[3] != 'V') {
        kprintf("drv: %s is not KDRV\n", path);
        kfree(tmp);
        return -1;
    }

    if (h->version != 1 || h->abi != KDRV_ABI) {
        kprintf("drv: %s abi mismatch (%u/%u)\n", path, h->version, h->abi);
        kfree(tmp);
        return -1;
    }

    /* копируем поля ДО освобождения tmp */
    uint32_t base  = h->load_base;
    uint32_t entry = h->entry_offset;

    char name[20];
    for (int i = 0; i < 19; i++)
        name[i] = h->name[i];
    name[19] = 0;

    int idx = slot_index(base);

    if (idx < 0) {
        kprintf("drv: %s bad base %08x\n", path, base);
        kfree(tmp);
        return -1;
    }

    if (slots[idx].used) {
        kprintf("drv: slot %d busy (%s)\n", idx, slots[idx].name);
        kfree(tmp);
        return -1;
    }

    if (entry < KDRV_HDR_SIZE || entry >= len) {
        kprintf("drv: %s bad entry %u\n", path, entry);
        kfree(tmp);
        return -1;
    }

    /* мапим ВЕСЬ слот: .bss драйвера лежит за пределами payload */
    if (map_slot(base, DRV_SLOT_SIZE)) {
        kprintf("drv: cannot map slot %d\n", idx);
        kfree(tmp);
        return -1;
    }

    memset((void *)base, 0, DRV_SLOT_SIZE);
    memcpy((void *)base, tmp, len);
    kfree(tmp);

    int (*entry_fn)(const kdrv_api_t *) =
        (int (*)(const kdrv_api_t *))(base + entry);

    int rc = entry_fn(&api);

    if (rc != 0) {
        kprintf("drv: %s init failed (%d)\n", name, rc);
        return -1;
    }

    slots[idx].used = 1;
    slots[idx].base = base;

    for (int i = 0; i < 19; i++)
        slots[idx].name[i] = name[i];
    slots[idx].name[19] = 0;

    kprintf("drv: %s loaded at %08x\n", slots[idx].name, base);
    return 0;
}

void drv_list(void)
{
    int n = 0;

    for (int i = 0; i < DRV_MAX; i++) {
        if (!slots[i].used)
            continue;

        kprintf("  [%d] %s  base=%08x\n", i, slots[i].name, slots[i].base);
        n++;
    }

    if (!n)
        kprintf("  no drivers loaded\n");

    kprintf("  mouse sources: %d, block sources: %d\n", m_count, b_count);
}