#pragma once
#include <stdint.h>

void     drv_mem_init(void);
void    *drv_mmio_map(uint32_t phys, uint32_t bytes);
void    *drv_dma_alloc(uint32_t bytes, uint32_t *phys_out);
void     drv_dma_free(void *virt);
uint32_t drv_dma_phys(void *virt);