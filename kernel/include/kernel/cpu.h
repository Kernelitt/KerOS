#pragma once
#include <stdint.h>

void cpu_idle(void);
int  cpu_has_cpuid(void);
void cpu_cpuid(uint32_t leaf, uint32_t sub, uint32_t regs[4]);