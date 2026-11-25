#pragma once
#include <stdint.h>

#define FS_NAME_MAX  64
#define FS_TYPE_FILE 1u
#define FS_TYPE_DIR  2u

typedef struct {
    char     name[FS_NAME_MAX];
    uint32_t type;        /* FS_TYPE_FILE / FS_TYPE_DIR */
    uint32_t size;
    uint32_t inode;
    uint32_t reserved;
} fs_entry_t;             /* 80 байт */