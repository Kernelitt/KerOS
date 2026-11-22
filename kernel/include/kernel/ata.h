#pragma once
#include <stdint.h>

#define ATA_SECTOR_SIZE 512

int ata_init(void);
int ata_read_sector(uint32_t lba, void *buf);
int ata_read_sectors(uint32_t lba, uint32_t count, void *buf);
int ata_write_sector(uint32_t lba, const void *buf);
int ata_selftest(void);