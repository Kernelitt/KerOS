#pragma once
#include <stdint.h>

#define KAPI_VERSION 5

typedef struct kapi {
    uint32_t version;

    void (*printf)(const char *fmt, ...);
    int  (*getline)(char *buf, uint32_t max);

    int  (*fs_ls)(const char *path);
    int  (*fs_cat)(const char *path);
    int  (*fs_read)(const char *path, void *buf,
                    uint32_t max_len, uint32_t *out_len);

    void (*reboot)(void);
    void (*poweroff)(void);

    /* v2 */
    void (*scr_clear)(void);
    void (*scr_goto)(uint32_t x, uint32_t y);
    void (*scr_color)(uint8_t fg, uint8_t bg);
    void (*scr_putc)(char c);
    void (*scr_puts)(const char *s);
    void (*scr_size)(uint32_t *w, uint32_t *h);
    void (*scr_cursor)(int on);

    int  (*getc)(void);

    int  (*disk_selftest)(void);

    /* v3 */
    const char *arg;
    int  (*exec)(const char *prog, const char *arg);
    int  (*fs_write_file)(const char *path, const void *buf, uint32_t len);

    /* v4 */
    int  (*fs_create_file)(const char *path);
    int  (*fs_mkdir)(const char *path);
    int  (*fs_unlink)(const char *path);
    int  (*fs_rmdir)(const char *path);
    int  (*fs_rename)(const char *from, const char *to);
    int  (*fs_sync)(void);

    /* v5 */
    int  (*poll_key)(void);
    int  (*mouse_poll)(int32_t *x, int32_t *y, uint32_t *buttons);
    void (*mouse_state)(int32_t *x, int32_t *y, uint32_t *buttons);
} kapi_t;

#define PROGRAM_ENTRY __attribute__((section(".text.entry")))