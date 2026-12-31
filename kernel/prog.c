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
#include <kernel/cpu.h>
#include <kernel/vbe.h>
#include <kernel/fb.h>
#include <kernel/sysinfo.h>
#include <kernel/heap.h>
#include <stddef.h>
#include <kernel/drv.h>
#include <kernel/xhci.h>
#include <kernel/acpi.h>
#include <kernel/pmm.h>
#include <kernel/vmm.h>

static kapi_t kapi;
static char init_buf[1024];

#define PROG_VA_BASE   0xC9000000u
#define PROG_VA_LIMIT  0xD0000000u
#define PROG_VA_DEPTH  8
#define PROG_STACK_PG  16          /* 64 KiB стек программы */
#define PROG_MAX_PAGES 256         /* 1 MiB на образ */

static uint8_t staging[1u << 20];      /* 1 MiB, вместо 128K staging-слота */

static struct { uint32_t va, span; uint32_t phys[PROG_MAX_PAGES]; }
    va_st[PROG_VA_DEPTH];
static int va_depth;
static uint32_t va_next = PROG_VA_BASE;

typedef struct {
    uint8_t  e_ident[16];
    uint16_t type, machine;
    uint32_t version, entry, phoff, shoff;
    uint32_t flags;
    uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
} elf32_ehdr_t;

typedef struct {
    uint32_t type, offset, vaddr, paddr, filesz, memsz, flags, align;
} elf32_phdr_t;

typedef struct {
    uint32_t name, type, flags, addr, offset, size;
    uint32_t link, info, addralign, entsize;
} elf32_shdr_t;

typedef struct { uint32_t offset, info; } elf32_rel_t;

_Static_assert(sizeof(kex_header_t) == KEX_HDR_SIZE, "kex header size mismatch");

static void kapi_init(void);
int prog_exec(const char *path, const char *arg);
static uint32_t va_alloc(uint32_t span);
static void     va_free_top(uint32_t va);
static void     call_on_stack(uint32_t sp, void (*fn)(kapi_t *), kapi_t *a);

static void *api_alloc(uint32_t n)            { return kmalloc(n); }
static void  api_free(void *p)                { kfree(p); }
static void *api_realloc(void *p, uint32_t n) { return krealloc(p, n); }
static void gfx_info(uint32_t *w, uint32_t *h, uint32_t *pitch)
{
    if (w) *w = vbe_width();
    if (h) *h = vbe_height();
    if (pitch) *pitch = vbe_pitch();
}

_Static_assert(offsetof(kapi_t, version) == 0, "kapi ABI: version must be at 0");
_Static_assert(offsetof(kapi_t, printf)  == 4, "kapi ABI: printf must be at 4");
_Static_assert(offsetof(kapi_t, getline) == 8, "kapi ABI: getline must be at 8");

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

    kapi.idle         = cpu_idle;
    kapi.mouse_center = mouse_center;
    kapi.mouse_debug  = mouse_get_debug;

    kapi.gfx_set_mode  = vbe_set_mode;
    kapi.gfx_text_mode = vbe_text_mode;
    kapi.gfx_info      = gfx_info;

    kapi.fb_clear = fb_clear;
    kapi.fb_pixel = fb_pixel;
    kapi.fb_rect  = fb_rect;
    kapi.fb_line  = fb_line;
    kapi.fb_bmp   = fb_bmp;

    kapi.sys_cpuinfo = sys_cpuinfo;
    kapi.sys_meminfo = sys_meminfo;
    kapi.sys_pci     = sys_pci;
    kapi.sys_time    = sys_time;

    kapi.alloc    = api_alloc;
    kapi.free     = api_free;
    kapi.realloc  = api_realloc;
    kapi.memstat  = heap_stats;
    kapi.fs_filesize = kerfs_filesize;

    kapi.drv_load = drv_load;
    kapi.drv_list = drv_list;

    kapi.fb_char      = fb_char;
    kapi.fb_text      = fb_text;
    kapi.fb_blit      = fb_blit;
    kapi.mouse_bounds = mouse_set_bounds;
    kapi.fs_list      = kerfs_list;
    kapi.fs_stat      = kerfs_stat;
    kapi.font8x16 = vga_get_font;
}

static int kex_magic_ok(const kex_header_t *h)
{
    return h->magic[0] == 'K' &&
           h->magic[1] == 'E' &&
           h->magic[2] == 'X' &&
           h->magic[3] == '1';
}

static int prog_exec_elf(const uint8_t *elf, uint32_t len, const char *arg)
{
    const elf32_ehdr_t *eh = (const void *)elf;

    if (len < sizeof(*eh) ||
        eh->e_ident[0] != 0x7F || eh->e_ident[1] != 'E' ||
        eh->e_ident[2] != 'L'  || eh->e_ident[3] != 'F' ||
        eh->e_ident[4] != 1    || eh->type != 3)
        return -1;

    const elf32_phdr_t *ph = (const void *)(elf + eh->phoff);
    uint32_t lo = 0xFFFFFFFFu, hi = 0;

    for (uint16_t i = 0; i < eh->phnum; i++) {
        if (ph[i].type != 1)
            continue;
        uint32_t a = ph[i].vaddr & ~0xFFFu;
        uint32_t b = (ph[i].vaddr + ph[i].memsz + 0xFFFu) & ~0xFFFu;
        if (a < lo) lo = a;
        if (b > hi) hi = b;
    }
    if (lo > hi)
        return -1;

    uint32_t va = va_alloc(hi - lo);
    if (!va)
        return -1;
    uint32_t base = va - lo;

    for (uint16_t i = 0; i < eh->phnum; i++) {
        if (ph[i].type != 1)
            continue;
        uint8_t *dst = (uint8_t *)(base + ph[i].vaddr);
        memcpy(dst, elf + ph[i].offset, ph[i].filesz);
        memset(dst + ph[i].filesz, 0, ph[i].memsz - ph[i].filesz);
    }

    const elf32_shdr_t *sh = (const void *)(elf + eh->shoff);
    for (uint16_t i = 0; i < eh->shnum; i++) {
        if (sh[i].type != 9)                 /* SHT_REL */
            continue;
        const elf32_rel_t *r = (const void *)(elf + sh[i].offset);
        uint32_t n = sh[i].size / 8u;
        for (uint32_t j = 0; j < n; j++) {
            uint32_t t = r[j].info & 0xFFu;
            if (t == 0)
                continue;
            if (t != 8) {                    /* R_386_RELATIVE */
                kprintf("prog: reloc %u unsupported\n", t);
                va_free_top(va);
                return -1;
            }
            *(uint32_t *)(base + r[j].offset) += base;
        }
    }

    uint32_t sva = va_alloc(PROG_STACK_PG * 4096u);
    if (!sva) {
        va_free_top(va);
        return -1;
    }
    uint32_t stop = sva + PROG_STACK_PG * 4096u - 16;

    kapi.arg = arg;
    call_on_stack(stop, (void (*)(kapi_t *))(base + eh->entry), &kapi);
    kapi.arg = 0;

    va_free_top(sva);
    va_free_top(va);
    return 0;
}

int prog_exec(const char *path, const char *arg)
{
    uint32_t len = 0;

    memset(staging, 0, KEX_HDR_SIZE);
    if (kerfs_read_file(path, staging, sizeof(staging), &len) != 0) {
        kprintf("prog: cannot load %s\n", path);
        return -1;
    }
    const kex_header_t *h = (const kex_header_t *)staging;

    if (!kex_magic_ok(h)) {
        kprintf("prog: %s is not a KEX binary\n", path);
        return -1;
    }
    
    if (h->version == KEX_VERSION_ELF) {
        return prog_exec_elf(staging + KEX_HDR_SIZE, h->payload_size, arg);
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

    static const char *autostart_paths[] = {
        "/system/autostart"
    };

    for (uint32_t i = 0;
         i < sizeof(autostart_paths) / sizeof(autostart_paths[0]);
         i++) {
        uint32_t len = 0;

        if (kerfs_read_file(autostart_paths[i], init_buf,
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
                       (end[-1] == ' ' ||
                        end[-1] == '\t' ||
                        end[-1] == '\r'))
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
    }

    static const char *shell_paths[] = {
        "/system/shell.kex"
    };

    for (uint32_t i = 0;
         i < sizeof(shell_paths) / sizeof(shell_paths[0]);
         i++) {
        if (prog_run(shell_paths[i]) == 0)
            return 0;
    }

    kprintf("init: no shell found\n");
    return -1;
}

static uint32_t va_alloc(uint32_t span)
{
    uint32_t npg;
    if (va_depth >= PROG_VA_DEPTH)
        return 0;
    span = (span + 0xFFFu) & ~0xFFFu;
    npg = span >> 12;
    if (!npg || npg > PROG_MAX_PAGES)
        return 0;
    if (va_next + span > PROG_VA_LIMIT)
        return 0;

    uint32_t va = va_next;
    for (uint32_t i = 0; i < npg; i++) {
        uint32_t p = pmm_alloc_page();
        if (!p || vmm_map(va + i * 4096u, p, 4096, VMM_RW)) {
            for (uint32_t j = 0; j < i; j++) {
                vmm_unmap(va + j * 4096u, 4096);
                pmm_free_page(va_st[va_depth].phys[j]);
            }
            return 0;
        }
        va_st[va_depth].phys[i] = p;
    }
    va_st[va_depth].va = va;
    va_st[va_depth].span = span;
    va_depth++;
    va_next += span;
    return va;
}

static void va_free_top(uint32_t va)
{
    if (!va_depth || va_st[va_depth - 1].va != va)
        return;
    uint32_t npg = va_st[va_depth - 1].span >> 12;
    for (uint32_t i = 0; i < npg; i++) {
        vmm_unmap(va + i * 4096u, 4096);
        pmm_free_page(va_st[va_depth - 1].phys[i]);
    }
    va_depth--;
    va_next = va;
}

static void call_on_stack(uint32_t sp, void (*fn)(kapi_t *), kapi_t *a)
{
    __asm__ volatile (
        "movl %%esp, %%ecx\n\t"
        "movl %0, %%esp\n\t"
        "pushl %%ecx\n\t"
        "pushl %2\n\t"
        "call *%1\n\t"
        "addl $4, %%esp\n\t"
        "popl %%ecx\n\t"
        "movl %%ecx, %%esp\n\t"
        :
        : "r"(sp), "r"(fn), "r"(a)
        : "ecx", "eax", "edx", "memory", "cc");
}

