#include <stdint.h>
#include <string.h>
#include <kernel/console.h>
#include <kernel/ata.h>
#include <kernel/block.h>

static block_dev_t devs[BLOCK_MAX];
static int ndev;

void block_init(void)
{
    ndev = 0;
    memset(devs, 0, sizeof(devs));
}

int block_register(const block_dev_t *d)
{
    if (!d || !d->read || ndev >= BLOCK_MAX)
        return -1;

    if (d->block_size && d->block_size != 512) {
        kprintf("block: %s size %u unsupported\n", d->name, d->block_size);
        return -1;
    }

    block_dev_t *t = &devs[ndev];
    *t = *d;
    t->block_size = 512;
    t->name[BLOCK_NAME_LEN - 1] = 0;

    if (t->blocks)
        kprintf("block: [%d] %s %u blocks (%u MiB)%s\n",
                ndev, t->name, t->blocks, t->blocks / 2048,
                t->removable ? " removable" : "");
    else
        kprintf("block: [%d] %s size unknown%s\n",
                ndev, t->name, t->removable ? " removable" : "");

    return ndev++;
}

int block_count(void)
{
    return ndev;
}

const block_dev_t *block_get(int idx)
{
    if (idx < 0 || idx >= ndev)
        return 0;
    return &devs[idx];
}

static int range_ok(const block_dev_t *d, uint32_t lba, uint32_t n)
{
    if (!n)
        return 0;
    if (!d->blocks)
        return 1;                        /* ёмкость неизвестна */
    if (lba >= d->blocks)
        return 0;
    if (n > d->blocks - lba)
        return 0;
    return 1;
}

int block_read(int idx, uint32_t lba, uint32_t n, void *buf)
{
    if (idx < 0 || idx >= ndev || !buf)
        return -1;

    block_dev_t *d = &devs[idx];

    if (!range_ok(d, lba, n))
        return -1;

    return d->read(d->ctx, lba, n, buf);
}

int block_write(int idx, uint32_t lba, uint32_t n, const void *buf)
{
    if (idx < 0 || idx >= ndev || !buf)
        return -1;

    block_dev_t *d = &devs[idx];

    if (!d->write || !range_ok(d, lba, n))
        return -1;

    return d->write(d->ctx, lba, n, buf);
}

void block_list(void)
{
    if (!ndev) {
        kprintf("block: no devices\n");
        return;
    }

    for (int i = 0; i < ndev; i++) {
        const block_dev_t *d = &devs[i];
        kprintf("  [%d] %s blocks=%u write=%s%s\n",
                i, d->name, d->blocks,
                d->write ? "yes" : "no",
                d->removable ? " removable" : "");
    }
}

/* ---------------- ATA как устройство 0 ---------------- */

static int ata_rd(void *ctx, uint32_t lba, uint32_t n, void *buf)
{
    (void)ctx;
    uint8_t *p = (uint8_t *)buf;

    for (uint32_t i = 0; i < n; i++) {
        if (ata_read_sector(lba + i, p))
            return -1;
        p += 512;
    }
    return 0;
}

static int ata_wr(void *ctx, uint32_t lba, uint32_t n, const void *buf)
{
    (void)ctx;
    const uint8_t *p = (const uint8_t *)buf;

    for (uint32_t i = 0; i < n; i++) {
        if (ata_write_sector(lba + i, p))
            return -1;
        p += 512;
    }
    return 0;
}

void block_ata_init(void)
{
    block_dev_t d;
    memset(&d, 0, sizeof(d));

    memcpy(d.name, "ata", 4);
    d.block_size = 512;
    d.blocks     = 0;                    /* ёмкость пока не запрашиваем */
    d.read       = ata_rd;
    d.write      = ata_wr;
    d.ctx        = 0;
    d.removable  = 0;

    block_register(&d);
}