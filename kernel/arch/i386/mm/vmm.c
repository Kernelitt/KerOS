#include <stdint.h>
#include <kernel/pmm.h>
#include <kernel/vmm.h>

#define KERNEL_VBASE 0xC0000000u
#define PD_VIRT      0xFFFFF000u
#define PT_VIRT(i)   (0xFFC00000u + (uint32_t)(i) * 0x1000u)

static void invlpg(uint32_t v)
{
    __asm__ volatile ("invlpg (%0)" : : "r"(v) : "memory");
}

void vmm_init(void)
{
    uint32_t pd_phys;
    __asm__ volatile ("mov %%cr3, %0" : "=r"(pd_phys));

    uint32_t *pd = (uint32_t *)(pd_phys + KERNEL_VBASE);
    pd[1023] = pd_phys | 0x03u;

    invlpg(PD_VIRT);
}

int vmm_map(uint32_t virt, uint32_t phys, uint32_t bytes, uint32_t flags)
{
    uint32_t *pd = (uint32_t *)PD_VIRT;

    uint32_t v = virt & ~0xFFFu;
    uint32_t p = phys & ~0xFFFu;
    uint32_t pages = (bytes + 0xFFFu) >> 12;

    for (uint32_t i = 0; i < pages; i++) {
        uint32_t pde = v >> 22;
        uint32_t pte = (v >> 12) & 0x3FFu;

        if (!(pd[pde] & 1u)) {
            uint32_t pt_phys = pmm_alloc_page();

            if (!pt_phys)
                return -1;

            pd[pde] = pt_phys | 0x03u | (flags & VMM_RW);
            invlpg(PT_VIRT(pde));

            uint32_t *pt = (uint32_t *)PT_VIRT(pde);

            for (int k = 0; k < 1024; k++)
                pt[k] = 0;
        }

        uint32_t *pt = (uint32_t *)PT_VIRT(pde);
        pt[pte] = p | 0x01u | flags;

        invlpg(v);

        v += 0x1000u;
        p += 0x1000u;
    }

    return 0;
}

void vmm_unmap(uint32_t virt, uint32_t bytes)
{
    uint32_t *pd = (uint32_t *)PD_VIRT;

    uint32_t v = virt & ~0xFFFu;
    uint32_t pages = (bytes + 0xFFFu) >> 12;

    for (uint32_t i = 0; i < pages; i++) {
        uint32_t pde = v >> 22;
        uint32_t pte = (v >> 12) & 0x3FFu;

        if (pd[pde] & 1u) {
            uint32_t *pt = (uint32_t *)PT_VIRT(pde);

            if (pt[pte] & 1u) {
                pmm_free_page(pt[pte] & 0xFFFFF000u);
                pt[pte] = 0;
                invlpg(v);
            }
        }

        v += 0x1000u;
    }
}