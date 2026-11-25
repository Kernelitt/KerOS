#include <stdint.h>
#include <kernel/console.h>
#include <kernel/boot.h>
#include <kernel/cpu.h>
#include <kernel/rtc.h>
#include <kernel/pci.h>
#include <kernel/sysinfo.h>

static const boot_info_t *bi;

void sysinfo_init(uint32_t bootinfo_phys)
{
    bi = (const boot_info_t *)PHYS_TO_VIRT(bootinfo_phys);
}

void sys_meminfo(void)
{
    if (!bi) {
        kprintf("meminfo: no boot info\n");
        return;
    }

    const e820_entry_t *e =
        (const e820_entry_t *)PHYS_TO_VIRT(bi->e820_phys);

    uint64_t usable = 0;

    for (uint32_t i = 0; i < bi->e820_count; i++) {
        uint64_t base = ((uint64_t)e[i].base_hi << 32) | e[i].base_lo;
        uint64_t len  = ((uint64_t)e[i].len_hi  << 32) | e[i].len_lo;

        kprintf("  %08x%08x .. %08x%08x  type %u\n",
                (uint32_t)(base >> 32), (uint32_t)base,
                (uint32_t)((base + len) >> 32), (uint32_t)(base + len),
                e[i].type);

        if (e[i].type == 1)
            usable += len;
    }

    kprintf("usable: %u MiB (%u KiB)\n",
            (uint32_t)(usable >> 20), (uint32_t)(usable >> 10));
}

void sys_cpuinfo(void)
{
    if (!cpu_has_cpuid()) {
        kprintf("cpu: CPUID not supported\n");
        return;
    }

    uint32_t r[4];

    cpu_cpuid(0, 0, r);
    uint32_t max_leaf = r[0];

    char vendor[13];
    *(uint32_t *)(vendor + 0) = r[1];
    *(uint32_t *)(vendor + 4) = r[3];
    *(uint32_t *)(vendor + 8) = r[2];
    vendor[12] = 0;

    kprintf("vendor : %s\n", vendor);

    cpu_cpuid(1, 0, r);

    uint32_t stepping = r[0] & 0xF;
    uint32_t model    = (r[0] >> 4) & 0xF;
    uint32_t family   = (r[0] >> 8) & 0xF;

    if (family == 0xF)
        family += (r[0] >> 20) & 0xFF;
    if (family == 0x6 || family == 0xF)
        model += ((r[0] >> 16) & 0xF) << 4;

    kprintf("family : %u  model %u  stepping %u\n", family, model, stepping);
    kprintf("feat   : edx=%08x ecx=%08x\n", r[3], r[2]);
    kprintf("flags  :%s%s%s%s%s%s\n",
            (r[3] & (1u << 0))  ? " fpu"  : "",
            (r[3] & (1u << 4))  ? " tsc"  : "",
            (r[3] & (1u << 5))  ? " msr"  : "",
            (r[3] & (1u << 9))  ? " apic" : "",
            (r[3] & (1u << 25)) ? " sse"  : "",
            (r[3] & (1u << 26)) ? " sse2" : "");

    cpu_cpuid(0x80000000u, 0, r);

    if (r[0] >= 0x80000004u) {
        char brand[49];

        for (uint32_t i = 0; i < 3; i++) {
            cpu_cpuid(0x80000002u + i, 0, r);
            *(uint32_t *)(brand + i * 16 + 0)  = r[0];
            *(uint32_t *)(brand + i * 16 + 4)  = r[1];
            *(uint32_t *)(brand + i * 16 + 8)  = r[2];
            *(uint32_t *)(brand + i * 16 + 12) = r[3];
        }

        brand[48] = 0;
        kprintf("brand  : %s\n", brand);
    }

    kprintf("max leaf: %08x\n", max_leaf);
}

void sys_pci(void)
{
    pci_list();
}

void sys_time(void)
{
    rtc_time_t t;

    if (rtc_get(&t)) {
        kprintf("time: RTC read failed\n");
        return;
    }

    kprintf("%u-%02u-%02u %02u:%02u:%02u (weekday %u)\n",
            t.year, t.month, t.day, t.hour, t.minute, t.second, t.weekday);
}