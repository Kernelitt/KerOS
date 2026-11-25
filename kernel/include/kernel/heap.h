#pragma once
#include <stddef.h>
#include <stdint.h>

void  heap_init(void);
void *kmalloc(size_t n);
void  kfree(void *p);
void *krealloc(void *p, size_t n);
void  heap_stats(uint32_t *used, uint32_t *freeb, uint32_t *mapped);