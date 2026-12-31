#pragma once
#include <stdint.h>

#define BLOCK_MAX      8
#define BLOCK_NAME_LEN 24

typedef struct {
    char     name[BLOCK_NAME_LEN];
    uint32_t block_size;                 /* только 512 */
    uint32_t blocks;                     /* 0 = ёмкость неизвестна */
    int    (*read)(void *ctx, uint32_t lba, uint32_t n, void *buf);
    int    (*write)(void *ctx, uint32_t lba, uint32_t n, const void *buf);
    void    *ctx;
    int      removable;
} block_dev_t;

void block_init(void);
void block_ata_init(void);

int  block_register(const block_dev_t *dev);   /* индекс или -1 */
int  block_count(void);
const block_dev_t *block_get(int idx);

int  block_read(int idx, uint32_t lba, uint32_t n, void *buf);
int  block_write(int idx, uint32_t lba, uint32_t n, const void *buf);
void block_list(void);