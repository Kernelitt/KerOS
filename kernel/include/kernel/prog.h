#pragma once
#include <stdint.h>

/* Общая область программ: 0xC0300000 .. 0xC0400000 */
#define PROG_AREA_START   0xC0300000u
#define PROG_AREA_END     0xC0400000u

/* Один слот программы — 128 KiB */
#define PROG_SLOT_SIZE    0x00020000u

/* Последний слот используем как временный для загрузки */
#define PROG_STAGING_BASE (PROG_AREA_END - PROG_SLOT_SIZE)

#define PROG_MAX_FILE     PROG_SLOT_SIZE

#define KEX_HDR_SIZE      64u

#define KEX_VERSION_FIXED 1u
#define KEX_VERSION_ELF   2u

typedef struct {
    char     magic[4];
    uint32_t version;
    uint32_t load_base;
    uint32_t entry_offset;
    uint32_t payload_size;
    uint32_t bss_size;
    uint32_t flags;
    char     name[16];
    uint32_t reserved[5];
} __attribute__((packed)) kex_header_t;

int prog_run(const char *path);
int prog_exec(const char *path, const char *arg);
int init_autostart(void);