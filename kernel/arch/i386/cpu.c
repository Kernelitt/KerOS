#include <kernel/cpu.h>

void cpu_idle(void)
{
    __asm__ volatile ("sti; hlt");
}

int cpu_has_cpuid(void)
{
    uint32_t orig, mod, back;

    __asm__ volatile ("pushfl; popl %0" : "=r"(orig));

    mod = orig ^ 0x200000u;

    __asm__ volatile ("pushl %0; popfl; pushfl; popl %0"
                      : "+r"(mod) : : "cc");
    back = mod;

    __asm__ volatile ("pushl %0; popfl" : : "r"(orig) : "cc");

    return ((orig ^ back) & 0x200000u) != 0;
}

void cpu_cpuid(uint32_t leaf, uint32_t sub, uint32_t regs[4])
{
    __asm__ volatile ("cpuid"
                      : "=a"(regs[0]), "=b"(regs[1]),
                        "=c"(regs[2]), "=d"(regs[3])
                      : "a"(leaf), "c"(sub));
}