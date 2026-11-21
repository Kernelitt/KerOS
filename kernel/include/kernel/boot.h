#pragma once
#include <stdint.h>
#define BOOTINFO_MAGIC 0x3233534Fu
#define KERNEL_VBASE   0xC0000000u
#define PHYS_TO_VIRT(p) ((void *)((uint32_t)(p) + KERNEL_VBASE))

typedef struct __attribute__((packed)) {
    uint32_t base_lo, base_hi, len_lo, len_hi, type, acpi;
} e820_entry_t;

typedef struct {
    uint32_t magic, version, boot_drive;
    uint32_t e820_count, e820_phys;
    uint32_t kernel_phys, kernel_bytes;
} boot_info_t;