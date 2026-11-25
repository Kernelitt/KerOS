#pragma once
#include <stdint.h>
#include <kernel/fsent.h>

#define KAPI_VERSION 12
#define FS_NAME_MAX 64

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

    /* v6 */
    void (*idle)(void);
    void (*mouse_center)(void);
    void (*mouse_debug)(int32_t *dx, int32_t *dy, uint32_t *packets);

    /* v6.1 */
    int  (*gfx_set_mode)(uint32_t w, uint32_t h, uint32_t bpp);
    void (*gfx_text_mode)(void);
    void (*gfx_info)(uint32_t *w, uint32_t *h, uint32_t *pitch);

    void (*fb_clear)(uint32_t color);
    void (*fb_pixel)(int32_t x, int32_t y, uint32_t color);
    void (*fb_rect)(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color);
    void (*fb_line)(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint32_t color);
    int  (*fb_bmp)(int32_t x, int32_t y, const void *data, uint32_t len);

    /* v7 */
    void (*sys_cpuinfo)(void);
    void (*sys_meminfo)(void);
    void (*sys_pci)(void);
    void (*sys_time)(void);

    /* v8 */
    void *(*alloc)(uint32_t bytes);
    void  (*free)(void *p);
    void *(*realloc)(void *p, uint32_t bytes);
    void  (*memstat)(uint32_t *used, uint32_t *freeb, uint32_t *mapped);

    /* v9 */
    int (*fs_filesize)(const char *path, uint32_t *size);

    /* v10 */
    int  (*drv_load)(const char *path);
    void (*drv_list)(void);

    /* v11 */
    void (*fb_char)(int32_t x, int32_t y, char c, uint32_t fg, uint32_t bg);
    void (*fb_text)(int32_t x, int32_t y, const char *s, uint32_t fg, uint32_t bg);
    void (*fb_blit)(int32_t x, int32_t y, uint32_t w, uint32_t h,
                    const uint32_t *src);
    void (*mouse_bounds)(uint32_t w, uint32_t h);
    int  (*fs_list)(const char *path, fs_entry_t *out, uint32_t max);
    int  (*fs_stat)(const char *path, uint32_t *type, uint32_t *size);
    const uint8_t *(*font8x16)(void);

    /* v11 */
    void (*fb_blit_ex)(int32_t x, int32_t y, uint32_t w, uint32_t h, const uint32_t *src, uint32_t src_pitch);
    
} kapi_t;

#define PROGRAM_ENTRY __attribute__((section(".text.entry")))