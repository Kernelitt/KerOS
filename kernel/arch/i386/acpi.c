#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <kernel/io.h>
#include <kernel/console.h>
#include <kernel/acpi.h>

#define ACPI_WIN        0xC0800000u
#define MAP_MAX_PAGES   1024

extern uint32_t acpi_pt[MAP_MAX_PAGES];

static uint32_t pm1a_cnt, pm1b_cnt, smi_cmd;
static uint8_t  acpi_enable_cmd;
static uint8_t  slp_typa, slp_typb;
static int      s5_ok;

static uint8_t  reset_space;
static uint64_t reset_addr;
static uint8_t  reset_value;

static uint32_t pm_tmr_blk;
static int      pm_tmr_wide;

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0]
         | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

static uint64_t rd64(const uint8_t *p)
{
    return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32);
}

static void flush_tlb(void)
{
    uint32_t cr3;
    __asm__ volatile ("mov %%cr3, %0" : "=r"(cr3));
    __asm__ volatile ("mov %0, %%cr3" : : "r"(cr3) : "memory");
}

static void *acpi_map(uint32_t phys, uint32_t len)
{
    if (!len)
        return NULL;

    uint32_t off   = phys & 0xFFF;
    uint32_t page  = phys & ~0xFFFu;
    uint32_t pages = (off + len + 0xFFF) >> 12;

    if (pages > MAP_MAX_PAGES)
        return NULL;

    for (uint32_t i = 0; i < pages; i++)
        acpi_pt[i] = (page + i * 0x1000) | 3;

    for (uint32_t i = pages; i < MAP_MAX_PAGES; i++)
        acpi_pt[i] = 0;

    flush_tlb();

    return (void *)(ACPI_WIN + off);
}

static int rsdp_ok(const uint8_t *p)
{
    if (memcmp(p, "RSD PTR ", 8) != 0)
        return 0;

    uint8_t sum = 0;
    for (int i = 0; i < 20; i++)
        sum += p[i];
    if (sum)
        return 0;

    if (p[15] >= 2) {
        sum = 0;
        for (int i = 0; i < 36; i++)
            sum += p[i];
        if (sum)
            return 0;
    }

    return 1;
}

static const uint8_t *find_rsdp(void)
{
    uint32_t ebda = (uint32_t)rd16((const uint8_t *)0xC000040E) << 4;

    if (ebda) {
        for (uint32_t a = ebda; a < ebda + 1024; a += 16) {
            const uint8_t *p = (const uint8_t *)(a + 0xC0000000u);
            if (rsdp_ok(p))
                return p;
        }
    }

    for (uint32_t a = 0xE0000; a < 0x100000; a += 16) {
        const uint8_t *p = (const uint8_t *)(a + 0xC0000000u);
        if (rsdp_ok(p))
            return p;
    }

    return NULL;
}

static int sdt_valid(const uint8_t *h, uint32_t len)
{
    if (len < 36 || len > 0x100000)
        return 0;

    uint8_t sum = 0;
    for (uint32_t i = 0; i < len; i++)
        sum += h[i];

    return sum == 0;
}

static const uint8_t *find_table(const uint8_t *rsdp, const char *sig)
{
    int xsdt = rsdp[15] >= 2;
    uint32_t root_phys;

    if (xsdt) {
        uint64_t x = rd64(rsdp + 24);
        if (x > 0xFFFFFFFFu) {
            kprintf("acpi: XSDT above 4G unsupported\n");
            return NULL;
        }
        root_phys = (uint32_t)x;
    } else {
        root_phys = rd32(rsdp + 16);
    }

    kprintf("acpi: %s=%08x\n", xsdt ? "XSDT" : "RSDT", root_phys);

    if (root_phys < 0x1000) {
        kprintf("acpi: bad root address\n");
        return NULL;
    }

    const uint8_t *root = acpi_map(root_phys, 36);
    if (!root)
        return NULL;

    uint32_t len = rd32(root + 4);
    if (len < 36 || len > 0x100000) {
        kprintf("acpi: bad root len %u\n", len);
        return NULL;
    }

    root = acpi_map(root_phys, len);
    if (!root)
        return NULL;

    uint32_t esz = xsdt ? 8 : 4;
    uint32_t count = (len - 36) / esz;
    if (count > 128)
        count = 128;

    uint32_t addrs[128];

    for (uint32_t i = 0; i < count; i++) {
        uint64_t a = xsdt
            ? rd64(root + 36 + i * 8)
            : rd32(root + 36 + i * 4);

        addrs[i] = (a > 0xFFFFFFFFu) ? 0 : (uint32_t)a;
    }

    for (uint32_t i = 0; i < count; i++) {
        if (!addrs[i])
            continue;

        const uint8_t *h = acpi_map(addrs[i], 36);
        if (!h)
            continue;

        kprintf("acpi:  [%u] %08x %c%c%c%c\n",
                i, addrs[i], h[0], h[1], h[2], h[3]);

        if (memcmp(h, sig, 4) == 0) {
            uint32_t l = rd32(h + 4);
            const uint8_t *t = acpi_map(addrs[i], l);

            if (!t)
                return NULL;

            if (!sdt_valid(t, l)) {
                kprintf("acpi: table %.4s checksum/len bad\n", sig);
                return NULL;
            }

            return t;
        }
    }

    return NULL;
}

static int aml_pkglen(const uint8_t *p, uint32_t *len, uint32_t *skip)
{
    uint8_t lead = p[0];
    uint32_t n = lead >> 6;

    *skip = 1 + n;

    uint32_t l = lead & 0x0F;
    for (uint32_t i = 0; i < n; i++)
        l |= (uint32_t)p[1 + i] << (4 + 8 * i);

    *len = l;
    return 0;
}

static int parse_s5_pkg(const uint8_t *p, const uint8_t *end,
                        uint8_t *a, uint8_t *b)
{
    if (p >= end || *p != 0x12)
        return -1;

    p++;

    uint32_t pkglen, skip;
    if (aml_pkglen(p, &pkglen, &skip))
        return -1;

    p += skip;
    if (p >= end)
        return -1;

    uint8_t num = *p++;
    if (num < 2)
        return -1;

    uint8_t vals[2] = { 0, 0 };

    for (int k = 0; k < 2; k++) {
        if (p >= end)
            return -1;

        uint8_t op = *p++;

        if (op == 0x00) {
            vals[k] = 0;
        } else if (op == 0x01) {
            vals[k] = 1;
        } else if (op == 0x0A) {
            if (p >= end)
                return -1;
            vals[k] = *p++;
        } else if (op == 0x0B) {
            if (p + 2 > end)
                return -1;
            vals[k] = (uint8_t)rd16(p);
            p += 2;
        } else if (op == 0x0C) {
            if (p + 4 > end)
                return -1;
            vals[k] = (uint8_t)rd32(p);
            p += 4;
        } else {
            return -1;
        }
    }

    *a = vals[0];
    *b = vals[1];
    return 0;
}

static int parse_s5(const uint8_t *aml, uint32_t len)
{
    static const uint8_t pat_root[] = { 0x5C, 0x5F, 0x53, 0x35, 0x5F };
    static const uint8_t pat_name[]   = { 0x5F, 0x53, 0x35, 0x5F };

    const uint8_t *end = aml + len;

    for (uint32_t i = 0; i + 5 <= len; i++) {
        if (memcmp(aml + i, pat_root, 5) == 0) {
            if (parse_s5_pkg(aml + i + 5, end, &slp_typa, &slp_typb) == 0)
                return 0;
        }
    }

    for (uint32_t i = 0; i + 4 <= len; i++) {
        if (memcmp(aml + i, pat_name, 4) == 0) {
            if (parse_s5_pkg(aml + i + 4, end, &slp_typa, &slp_typb) == 0)
                return 0;
        }
    }

    return -1;
}

int acpi_init(void)
{
    const uint8_t *rsdp = find_rsdp();
    if (!rsdp) {
        kprintf("acpi: no RSDP\n");
        return -1;
    }

    kprintf("acpi: RSDP rev=%u\n", rsdp[15]);

    const uint8_t *fadt = find_table(rsdp, "FACP");
    if (!fadt) {
        kprintf("acpi: no FADT\n");
        return -1;
    }

    uint32_t flen = rd32(fadt + 4);

    pm1a_cnt        = rd32(fadt + 64);
    pm1b_cnt        = rd32(fadt + 68);
    smi_cmd         = rd32(fadt + 48);
    acpi_enable_cmd = fadt[52];
    pm_tmr_blk = rd32(fadt + 76);
    if (flen >= 116)
        pm_tmr_wide = (int)((rd32(fadt + 112) >> 8) & 1u);

    kprintf("acpi: PM_TMR=%04x %s\n",
            pm_tmr_blk, pm_tmr_wide ? "32bit" : "24bit");

    uint32_t dsdt_phys = rd32(fadt + 40);

    if (flen >= 148) {
        uint64_t x = rd64(fadt + 140);
        if (x && x <= 0xFFFFFFFFu)
            dsdt_phys = (uint32_t)x;
    }

    if (flen >= 129) {
        reset_space = fadt[116];
        reset_addr  = rd64(fadt + 120);
        reset_value = fadt[128];
    }

    kprintf("acpi: PM1a_CNT=%04x PM1b_CNT=%04x DSDT=%08x\n",
            pm1a_cnt, pm1b_cnt, dsdt_phys);

    const uint8_t *dsdt = acpi_map(dsdt_phys, 36);
    if (!dsdt) {
        kprintf("acpi: DSDT map fail\n");
        return -1;
    }

    uint32_t dlen = rd32(dsdt + 4);
    if (dlen < 36 || dlen > 0x100000) {
        kprintf("acpi: bad DSDT len %u\n", dlen);
        return -1;
    }

    dsdt = acpi_map(dsdt_phys, dlen);
    if (!dsdt) {
        kprintf("acpi: DSDT map fail\n");
        return -1;
    }

    if (!sdt_valid(dsdt, dlen)) {
        kprintf("acpi: DSDT checksum bad\n");
        return -1;
    }

    if (parse_s5(dsdt + 36, dlen - 36) == 0) {
        s5_ok = 1;
        kprintf("acpi: S5 typa=%u typb=%u\n", slp_typa, slp_typb);
    } else {
        kprintf("acpi: no _S5\n");
    }

    if (smi_cmd && acpi_enable_cmd && pm1a_cnt &&
        !(inw((uint16_t)pm1a_cnt) & 1)) {
        outb((uint16_t)smi_cmd, acpi_enable_cmd);

        for (int i = 0; i < 1000; i++) {
            if (inw((uint16_t)pm1a_cnt) & 1)
                break;
            io_wait();
        }
    }

    return 0;
}

int acpi_poweroff(void)
{
    if (!s5_ok || !pm1a_cnt)
        return -1;

    outw((uint16_t)pm1a_cnt,
         (uint16_t)(((uint16_t)slp_typa << 10) | (1u << 13)));

    if (pm1b_cnt) {
        outw((uint16_t)pm1b_cnt,
             (uint16_t)(((uint16_t)slp_typb << 10) | (1u << 13)));
    }

    return 0;
}

uint32_t acpi_pmtmr(void)
{
    if (!pm_tmr_blk)
        return 0;

    uint32_t v = inl((uint16_t)pm_tmr_blk);
    return pm_tmr_wide ? v : (v & 0x00FFFFFFu);
}

void acpi_udelay(uint32_t us)
{
    if (!pm_tmr_blk) {
        while (us--) {
            for (int i = 0; i < 100; i++)
                io_wait();
        }
        return;
    }

    uint32_t mask = pm_tmr_wide ? 0xFFFFFFFFu : 0x00FFFFFFu;

    while (us) {
        uint32_t chunk = us > 1000u ? 1000u : us;
        us -= chunk;

        uint32_t need = (chunk * 3579545u) / 1000000u;
        if (!need)
            need = 1;

        uint32_t start = inl((uint16_t)pm_tmr_blk) & mask;

        for (;;) {
            uint32_t now = inl((uint16_t)pm_tmr_blk) & mask;
            if (((now - start) & mask) >= need)
                break;
        }
    }
}

int acpi_reset(void)
{
    if (!reset_addr)
        return -1;

    if (reset_space == 1) {
        outb((uint16_t)reset_addr, reset_value);
        return 0;
    }

    if (reset_space == 0) {
        volatile uint8_t *p = acpi_map((uint32_t)reset_addr, 4);
        if (!p)
            return -1;
        *p = reset_value;
        return 0;
    }

    return -1;
}