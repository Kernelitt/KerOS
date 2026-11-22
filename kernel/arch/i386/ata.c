#include <stdint.h>
#include <kernel/io.h>
#include <kernel/ata.h>
#include <kernel/console.h>

#define ATA_DATA      0x1F0
#define ATA_ERROR     0x1F1
#define ATA_SECCOUNT  0x1F2
#define ATA_LBA0      0x1F3
#define ATA_LBA1      0x1F4
#define ATA_LBA2      0x1F5
#define ATA_DRIVE     0x1F6
#define ATA_STATUS    0x1F7
#define ATA_CMD       0x1F7
#define ATA_DEVCTL    0x3F6

#define ATA_CMD_READ  0x20

#define STATUS_ERR    0x01
#define STATUS_DRQ    0x08
#define STATUS_BSY    0x80
#define ATA_CMD_WRITE 0x30
#define ATA_CMD_FLUSH 0xE7

/* Свободный сектор перед началом KerFS (LBA 2048).
   Ядро занимает LBA 33..~1057, ФС начинается с 2048. */
#define ATA_SCRATCH_LBA 2047u

static void ata_delay(void)
{
    for (int i = 0; i < 5; i++)
        (void)inb(ATA_DEVCTL);
}

static int ata_wait_ready(void)
{
    for (int i = 0; i < 100000; i++) {
        if (!(inb(ATA_STATUS) & STATUS_BSY))
            return 0;
        ata_delay();
    }
    return -1;
}

static int ata_wait_drq(void)
{
    for (int i = 0; i < 100000; i++) {
        uint8_t s = inb(ATA_STATUS);

        if (s & STATUS_ERR)
            return -1;

        if (!(s & STATUS_BSY) && (s & STATUS_DRQ))
            return 0;

        ata_delay();
    }

    return -1;
}

int ata_read_sector(uint32_t lba, void *buf)
{
    if (ata_wait_ready())
        return -1;

    outb(ATA_DRIVE, 0xE0 | ((lba >> 24) & 0x0F));
    outb(ATA_SECCOUNT, 1);
    outb(ATA_LBA0, lba & 0xFF);
    outb(ATA_LBA1, (lba >> 8) & 0xFF);
    outb(ATA_LBA2, (lba >> 16) & 0xFF);

    outb(ATA_CMD, ATA_CMD_READ);

    if (ata_wait_drq())
        return -1;

    uint16_t *p = (uint16_t *)buf;
    for (int i = 0; i < 256; i++)
        p[i] = inw(ATA_DATA);

    return 0;
}

int ata_read_sectors(uint32_t lba, uint32_t count, void *buf)
{
    uint8_t *b = (uint8_t *)buf;

    for (uint32_t i = 0; i < count; i++) {
        if (ata_read_sector(lba + i, b + i * ATA_SECTOR_SIZE))
            return -1;
    }

    return 0;
}

int ata_init(void)
{
    outb(ATA_DRIVE, 0xE0);
    ata_delay();

    if (ata_wait_ready()) {
        kprintf("ata: no disk ready\n");
        return -1;
    }

    kprintf("ata: primary channel ready\n");
    return 0;
}

int ata_write_sector(uint32_t lba, const void *buf)
{
    if (ata_wait_ready())
        return -1;

    outb(ATA_DRIVE, 0xE0 | ((lba >> 24) & 0x0F));
    outb(ATA_SECCOUNT, 1);
    outb(ATA_LBA0, lba & 0xFF);
    outb(ATA_LBA1, (lba >> 8) & 0xFF);
    outb(ATA_LBA2, (lba >> 16) & 0xFF);

    outb(ATA_CMD, ATA_CMD_WRITE);

    if (ata_wait_drq())
        return -1;

    const uint16_t *p = (const uint16_t *)buf;
    for (int i = 0; i < 256; i++)
        outw(ATA_DATA, p[i]);

    ata_delay();

    if (ata_wait_ready())
        return -1;

    if (inb(ATA_STATUS) & STATUS_ERR)
        return -1;

    outb(ATA_CMD, ATA_CMD_FLUSH);

    if (ata_wait_ready())
        return -1;

    if (inb(ATA_STATUS) & STATUS_ERR)
        return -1;

    return 0;
}

int ata_selftest(void)
{
    static uint8_t orig[ATA_SECTOR_SIZE];
    static uint8_t pat[ATA_SECTOR_SIZE];
    static uint8_t back[ATA_SECTOR_SIZE];

    if (ata_read_sector(ATA_SCRATCH_LBA, orig)) {
        kprintf("ata: selftest read failed\n");
        return -1;
    }

    for (int i = 0; i < ATA_SECTOR_SIZE; i++)
        pat[i] = (uint8_t)(i * 7 + 13);

    if (ata_write_sector(ATA_SCRATCH_LBA, pat)) {
        kprintf("ata: selftest write failed\n");
        return -1;
    }

    if (ata_read_sector(ATA_SCRATCH_LBA, back)) {
        kprintf("ata: selftest readback failed\n");
        return -1;
    }

    int bad = -1;
    for (int i = 0; i < ATA_SECTOR_SIZE; i++) {
        if (back[i] != pat[i]) {
            bad = i;
            break;
        }
    }

    /* Возвращаем исходное содержимое в любом случае */
    if (ata_write_sector(ATA_SCRATCH_LBA, orig))
        kprintf("ata: selftest restore failed\n");

    if (bad >= 0) {
        kprintf("ata: selftest mismatch at byte %d\n", bad);
        return -1;
    }

    kprintf("ata: selftest OK (write+readback at LBA %u)\n", ATA_SCRATCH_LBA);
    return 0;
}