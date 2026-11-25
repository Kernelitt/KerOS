#pragma once
#include <stdint.h>

#define VMM_RW  0x02u
#define VMM_PCD 0x10u

void vmm_init(void);
int  vmm_map(uint32_t virt, uint32_t phys, uint32_t bytes, uint32_t flags);
void vmm_unmap(uint32_t virt, uint32_t bytes);