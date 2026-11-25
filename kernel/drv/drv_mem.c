#include <stdint.h>
#include <kernel/pmm.h>
#include <kernel/vmm.h>
#include <kernel/console.h>
#include <kernel/drv_mem.h>

#define MMIO_BASE 0xC8000000u
#define MMIO_END  0xC8400000u   /* 4 MiB */
#define DMA_BASE  0xC8400000u
#define DMA_END   0xC8800000u   /* 4 MiB */

#define DMA_MAX 128

static uint32_t mmio_next;
static uint32_t dma_next;

static struct {
    uint32_t virt, phys, pages;
} dma[DMA_MAX];

void drv_mem_init(void)
{
    mmio_next = MMIO_BASE;
    dma_next  = DMA_BASE;
    for (int i = 0; i < DMA_MAX; i++)
        dma[i].virt = 0;
}

void *drv_mmio_map(uint32_t phys, uint32_t bytes)
{
    if (!bytes)
        return 0;

    uint32_t off  = phys & 0xFFFu;
    uint32_t page = phys & ~0xFFFu;
    uint32_t span = (off + bytes + 0xFFFu) & ~0xFFFu;

    if (mmio_next + span > MMIO_END) {
        kprintf("drv_mem: mmio window full\n");
        return 0;
    }

    uint32_t virt = mmio_next;

    if (vmm_map(virt, page, span, VMM_RW | VMM_PCD)) {
        kprintf("drv_mem: mmio map failed\n");
        return 0;
    }

    mmio_next += span;
    return (void *)(virt + off);
}

void *drv_dma_alloc(uint32_t bytes, uint32_t *phys_out)
{
    if (!bytes)
        return 0;

    int slot = -1;
    for (int i = 0; i < DMA_MAX; i++)
        if (!dma[i].virt) { slot = i; break; }

    if (slot < 0)
        return 0;

    uint32_t pages = (bytes + 0xFFFu) >> 12;
    uint32_t span  = pages * 0x1000u;

    if (dma_next + span > DMA_END)
        return 0;

    uint32_t phys = pmm_alloc_pages(pages);
    if (!phys)
        return 0;

    uint32_t virt = dma_next;

    if (vmm_map(virt, phys, span, VMM_RW)) {
        pmm_free_pages(phys, pages);
        return 0;
    }

    dma_next += span;

    dma[slot].virt  = virt;
    dma[slot].phys  = phys;
    dma[slot].pages = pages;

    volatile uint32_t *p = (volatile uint32_t *)virt;
    for (uint32_t i = 0; i < span / 4u; i++)
        p[i] = 0;

    if (phys_out)
        *phys_out = phys;

    return (void *)virt;
}

void drv_dma_free(void *virt)
{
    uint32_t v = (uint32_t)virt;

    for (int i = 0; i < DMA_MAX; i++) {
        if (dma[i].virt != v)
            continue;
        vmm_unmap(v, dma[i].pages * 0x1000u);
        pmm_free_pages(dma[i].phys, dma[i].pages);
        dma[i].virt = 0;
        return;
    }
}

uint32_t drv_dma_phys(void *virt)
{
    uint32_t v = (uint32_t)virt;

    for (int i = 0; i < DMA_MAX; i++) {
        if (!dma[i].virt)
            continue;
        uint32_t end = dma[i].virt + dma[i].pages * 0x1000u;
        if (v >= dma[i].virt && v < end)
            return dma[i].phys + (v - dma[i].virt);
    }

    return 0;
}