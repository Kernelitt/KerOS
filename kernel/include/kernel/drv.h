#pragma once
#include <stdint.h>

#define KDRV_ABI        1u
#define KDRV_HDR_SIZE   64u

#define DRV_AREA_START  0xC5000000u
#define DRV_SLOT_SIZE   0x00020000u   /* 128 KiB */
#define DRV_MAX         8

#define KDRV_KIND_GENERIC 0
#define KDRV_KIND_INPUT   1
#define KDRV_KIND_BLOCK   2
#define KDRV_KIND_VIDEO   3

typedef struct {
    char     magic[4];        /* "KDRV" */
    uint32_t version;         /* 1 */
    uint32_t abi;             /* KDRV_ABI */
    uint32_t kind;
    uint32_t load_base;
    uint32_t entry_offset;
    uint32_t payload_size;
    uint32_t bss_size;
    uint32_t flags;
    char     name[20];
    uint32_t reserved[2];
} kdrv_header_t;

/* --- интерфейсы устройств --- */

typedef struct {
    const char *name;
    int (*poll)(void *ctx, int32_t *dx, int32_t *dy, uint32_t *buttons);
} drv_mouse_ops_t;

typedef struct {
    const char *name;
    int (*read)(void *ctx, uint32_t lba, uint32_t n, void *buf);
    int (*write)(void *ctx, uint32_t lba, uint32_t n, const void *buf);
    uint32_t (*blocks)(void *ctx);
} drv_block_ops_t;

/* --- API, который ядро даёт драйверу --- */

typedef struct kdrv_api {
    uint32_t abi;                                   /* 0  */
    void  (*log)(const char *fmt, ...);             /* 4  */
    void *(*alloc)(uint32_t bytes);                 /* 8  */
    void  (*free)(void *p);                         /* 12 */

    uint8_t  (*inb)(uint16_t port);                 /* 16 */
    uint16_t (*inw)(uint16_t port);                 /* 20 */
    uint32_t (*inl)(uint16_t port);                 /* 24 */
    void (*outb)(uint16_t port, uint8_t v);         /* 28 */
    void (*outw)(uint16_t port, uint16_t v);        /* 32 */
    void (*outl)(uint16_t port, uint32_t v);        /* 36 */

    int  (*irq_install)(uint8_t irq, void (*h)(void)); /* 40 */
    void (*irq_remove)(uint8_t irq);                /* 44 */
    void (*irq_mask)(uint8_t irq, int enable);      /* 48 */

    void (*kbd_feed)(uint8_t scancode);             /* 52 */
    void (*mouse_feed)(int32_t dx, int32_t dy, uint32_t buttons); /* 56 */

    int (*register_block)(const drv_block_ops_t *ops, void *ctx); /* 60 */
    void    *(*mmio_map)(uint32_t phys, uint32_t bytes);              /* 64 */
    void    *(*dma_alloc)(uint32_t bytes, uint32_t *phys_out);        /* 68 */
    void     (*dma_free)(void *virt);                                 /* 72 */
    uint32_t (*dma_phys)(void *virt);                                 /* 76 */
    void     (*udelay)(uint32_t us);                                  /* 80 */
    uint32_t (*pci_read)(uint8_t b, uint8_t d, uint8_t f, uint8_t off); /* 84 */
    void     (*pci_write)(uint8_t b, uint8_t d, uint8_t f,
                          uint8_t off, uint32_t val);                 /* 88 */
} kdrv_api_t;

/* --- менеджер драйверов --- */

void drv_init(void);
int  drv_load(const char *path);
void drv_list(void);
int  drv_block_read(uint32_t lba, uint32_t n, void *buf);
int  drv_block_write(uint32_t lba, uint32_t n, const void *buf);