#include <stdint.h>
#include <string.h>
#include <kernel/kapi.h>
#include <kernel/prog.h>
#include <kernel/console.h>
#include <kernel/kerfs.h>
#include <kernel/kbd.h>
#include <kernel/power.h>
#include <kernel/ata.h>
#include <kernel/mouse.h>

static kapi_t kapi;
static char init_buf[1024];

_Static_assert(sizeof(kex_header_t) == KEX_HDR_SIZE, "kex header size mismatch");

static void kapi_init(void);
int prog_exec(const char *path, const char *arg);

static void kapi_init(void)
{
    kapi.version = KAPI_VERSION;

    kapi.printf  = kprintf;
    kapi.getline = kbd_getline;

    kapi.fs_ls   = kerfs_ls;
    kapi.fs_cat  = kerfs_cat;
    kapi.fs_read = kerfs_read_file;

    kapi.reboot   = power_reboot;
    kapi.poweroff = power_poweroff;

    kapi.scr_clear  = scr_clear;
    kapi.scr_goto   = scr_goto;
    kapi.scr_color  = scr_color;
    kapi.scr_putc   = scr_putc;
    kapi.scr_puts   = scr_puts;
    kapi.scr_size   = scr_size;
    kapi.scr_cursor = scr_cursor;

    kapi.fs_create_file = kerfs_create_file;
    kapi.fs_mkdir       = kerfs_mkdir;
    kapi.fs_unlink      = kerfs_unlink;
    kapi.fs_rmdir       = kerfs_rmdir;
    kapi.fs_rename      = kerfs_rename;
    kapi.fs_sync        = kerfs_sync;

    kapi.getc = kbd_getchar;

    kapi.disk_selftest = ata_selftest;

    kapi.arg = 0;
    kapi.exec = prog_exec;
    kapi.fs_write_file = kerfs_write_file;

    kapi.poll_key    = kbd_poll_char;
    kapi.mouse_poll  = mouse_poll;
    kapi.mouse_state = mouse_get_state;
}

static int kex_magic_ok(const kex_header_t *h)
{
    return h->magic[0] == 'K' &&
           h->magic[1] == 'E' &&
           h->magic[2] == 'X' &&
           h->magic[3] == '1';
}

int prog_exec(const char *path, const char *arg)
{
    uint32_t len = 0;

    memset((void *)PROG_STAGING_BASE, 0, PROG_SLOT_SIZE);

    if (kerfs_read_file(path, (void *)PROG_STAGING_BASE,
                        PROG_MAX_FILE, &len) != 0) {
        kprintf("prog: cannot load %s\n", path);
        return -1;
    }

    if (len < sizeof(kex_header_t)) {
        kprintf("prog: %s too short\n", path);
        return -1;
    }

    const kex_header_t *h = (const kex_header_t *)PROG_STAGING_BASE;

    if (!kex_magic_ok(h)) {
        kprintf("prog: %s is not a KEX binary\n", path);
        return -1;
    }

    if (h->version != 1) {
        kprintf("prog: unsupported KEX version %u\n", h->version);
        return -1;
    }

    if (h->payload_size > PROG_SLOT_SIZE - KEX_HDR_SIZE) {
        kprintf("prog: %s payload too large\n", path);
        return -1;
    }

    uint32_t total = KEX_HDR_SIZE + h->payload_size;

    if (len < total) {
        kprintf("prog: %s truncated\n", path);
        return -1;
    }

    uint32_t base = h->load_base;

    if (base < PROG_AREA_START ||
        base >= PROG_STAGING_BASE ||
        ((base - PROG_AREA_START) % PROG_SLOT_SIZE) != 0) {
        kprintf("prog: bad load base 0x%08x\n", base);
        return -1;
    }

    if (h->entry_offset < KEX_HDR_SIZE || h->entry_offset >= total) {
        kprintf("prog: bad entry offset 0x%08x\n", h->entry_offset);
        return -1;
    }

    memset((void *)base, 0, PROG_SLOT_SIZE);
    memcpy((void *)base, (void *)PROG_STAGING_BASE, total);

    kapi.arg = arg;

    void (*entry)(kapi_t *) =
        (void (*)(kapi_t *))(base + h->entry_offset);

    entry(&kapi);

    kapi.arg = 0;

    return 0;
}

int prog_run(const char *path)
{
    return prog_exec(path, 0);
}

int init_autostart(void)
{
    kapi_init();

    uint32_t len = 0;

    if (kerfs_read_file("/etc/autostart", init_buf,
                        sizeof(init_buf) - 1, &len) == 0) {
        init_buf[len] = 0;

        char *p = init_buf;

        while (*p) {
            while (*p == '\n' || *p == '\r' ||
                   *p == ' '  || *p == '\t')
                p++;

            if (!*p)
                break;

            char *start = p;

            while (*p && *p != '\n')
                p++;

            char *end = p;

            while (end > start &&
                   (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r'))
                end--;

            char next = *end;
            *end = 0;

            if (end > start)
                prog_run(start);

            if (next == 0)
                break;

            p = end + 1;
        }

        return 0;
    }

    return prog_run("/bin/shell.bin");
}