#pragma once
#include <stdint.h>

void sysinfo_init(uint32_t bootinfo_phys);
void sys_meminfo(void);
void sys_cpuinfo(void);
void sys_pci(void);
void sys_time(void);