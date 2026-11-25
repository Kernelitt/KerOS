#pragma once
#include <stdint.h>

void     pmm_init(uint32_t bootinfo_phys);
uint32_t pmm_alloc_page(void);
void     pmm_free_page(uint32_t phys);
uint32_t pmm_alloc_pages(uint32_t n);
void     pmm_free_pages(uint32_t phys, uint32_t n);
uint32_t pmm_free_count(void);
uint32_t pmm_total_count(void);