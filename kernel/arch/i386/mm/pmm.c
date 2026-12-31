#include <stdint.h>
#include <string.h>
#include <kernel/boot.h>
#include <kernel/console.h>
#include <kernel/prog.h>
#include <kernel/pmm.h>

#define KERNEL_VBASE 0xC0000000u
#define MAX_PAGES    0x100000u        /* 1048576 страниц = 4 ГиБ */
#define PMM_TOP      0x100000000ull   /* физический потолок: 4 ГиБ */

extern uint32_t __bss_end;

static uint8_t  bitmap[MAX_PAGES / 8u];   /* 1 бит на страницу */
static uint32_t max_page;
static uint32_t total_pages;
static uint32_t free_pages;
static uint32_t hint;

static int bit_used(uint32_t p)
{
    return (bitmap[p >> 3] >> (p & 7)) & 1u;
}

static void bit_set(uint32_t p)
{
    bitmap[p >> 3] |= (uint8_t)(1u << (p & 7));
}

static void bit_clr(uint32_t p)
{
    bitmap[p >> 3] &= (uint8_t)~(1u << (p & 7));
}

static void mark_free(uint32_t base, uint32_t len)
{
    uint32_t first = (base + 0xFFFu) >> 12;
    uint32_t last  = (base + len) >> 12;

    for (uint32_t p = first; p < last && p < max_page; p++) {
        if (bit_used(p)) {
            bit_clr(p);
            free_pages++;
        }
    }
}

static void mark_used(uint32_t base, uint32_t len)
{
    uint32_t first = base >> 12;
    uint32_t last  = (base + len + 0xFFFu) >> 12;

    for (uint32_t p = first; p < last && p < max_page; p++) {
        if (!bit_used(p)) {
            bit_set(p);
            if (free_pages)
                free_pages--;
        }
    }
}

void pmm_init(uint32_t bootinfo_phys)
{
    const boot_info_t *bi =
        (const boot_info_t *)PHYS_TO_VIRT(bootinfo_phys);
    const e820_entry_t *e =
        (const e820_entry_t *)PHYS_TO_VIRT(bi->e820_phys);

    memset(bitmap, 0xFF, sizeof(bitmap));
    max_page = 0;
    total_pages = 0;
    free_pages = 0;

    /* верхняя граница usable-памяти, не выше 4 ГиБ */
    for (uint32_t i = 0; i < bi->e820_count; i++) {
        if (e[i].type != 1)
            continue;

        uint64_t base = ((uint64_t)e[i].base_hi << 32) | e[i].base_lo;
        uint64_t len  = ((uint64_t)e[i].len_hi  << 32) | e[i].len_lo;
        uint64_t end  = base + len;

        if (base >= PMM_TOP)
            continue;
        if (end > PMM_TOP)
            end = PMM_TOP;

        uint32_t last = (uint32_t)(end >> 12);
        if (last > max_page)
            max_page = last;
    }

    if (max_page > MAX_PAGES)
        max_page = MAX_PAGES;

    if (!max_page) {
        kprintf("pmm: no usable memory\n");
        return;
    }

    /* освобождаем usable-диапазоны */
    for (uint32_t i = 0; i < bi->e820_count; i++) {
        if (e[i].type != 1)
            continue;

        uint64_t base = ((uint64_t)e[i].base_hi << 32) | e[i].base_lo;
        uint64_t len  = ((uint64_t)e[i].len_hi  << 32) | e[i].len_lo;

        if (base >= (uint64_t)max_page * 4096u)
            continue;
        if (base + len > (uint64_t)max_page * 4096u)
            len = (uint64_t)max_page * 4096u - base;

        mark_free((uint32_t)base, (uint32_t)len);
    }

    total_pages = free_pages;

    /* резервируем: низкий 1 МиБ, ядро, область программ */
    mark_used(0, 0x100000u);

    uint32_t kern_end = (uint32_t)&__bss_end - KERNEL_VBASE;
    mark_used(0x100000u, kern_end - 0x100000u);

    mark_used(PROG_AREA_START - KERNEL_VBASE,
              PROG_AREA_END - PROG_AREA_START);

    hint = 0x100000u >> 12;

    kprintf("pmm: %u MiB free / %u MiB usable\n",
            free_pages >> 8, total_pages >> 8);
}

uint32_t pmm_alloc_page(void)
{
    for (uint32_t pass = 0; pass < 2; pass++) {
        uint32_t from = pass ? 0 : hint;
        uint32_t to   = pass ? hint : max_page;

        for (uint32_t p = from; p < to; p++) {
            if (!bit_used(p)) {
                bit_set(p);
                free_pages--;
                hint = p + 1;
                return p << 12;
            }
        }
    }
    return 0;
}

void pmm_free_page(uint32_t phys)
{
    uint32_t p = phys >> 12;

    if (p >= max_page)
        return;

    if (bit_used(p)) {
        bit_clr(p);
        free_pages++;
        if (p < hint)
            hint = p;
    }
}

uint32_t pmm_alloc_pages(uint32_t n)
{
    if (!n)
        return 0;

    for (uint32_t pass = 0; pass < 2; pass++) {
        uint32_t from = pass ? 0 : hint;
        uint32_t to   = pass ? hint : max_page;

        if (from >= to)
            continue;

        uint32_t run = 0, start = 0;

        for (uint32_t p = from; p < to; p++) {
            if (!bit_used(p)) {
                if (!run)
                    start = p;
                run++;
                if (run == n) {
                    for (uint32_t k = start; k < start + n; k++) {
                        bit_set(k);
                        free_pages--;
                    }
                    hint = start + n;
                    return start << 12;
                }
            } else {
                run = 0;
            }
        }
    }
    return 0;
}

void pmm_free_pages(uint32_t phys, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++)
        pmm_free_page(phys + i * 4096u);
}

uint32_t pmm_free_count(void)  { return free_pages; }
uint32_t pmm_total_count(void) { return total_pages; }