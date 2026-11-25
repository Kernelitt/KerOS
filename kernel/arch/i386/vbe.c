#include <stdint.h>
#include <kernel/io.h>
#include <kernel/console.h>
#include <kernel/pci.h>
#include <kernel/vmm.h>
#include <kernel/vbe.h>
#include <kernel/mouse.h>

#define DISPI_INDEX 0x1CE
#define DISPI_DATA  0x1CF

#define DISPI_ID        0
#define DISPI_XRES      1
#define DISPI_YRES      2
#define DISPI_BPP       3
#define DISPI_ENABLE    4
#define DISPI_VIRT_W    6
#define DISPI_VIRT_H    7
#define DISPI_X_OFF     8
#define DISPI_Y_OFF     9

#define FB_VIRT 0xC0C00000u

static uint32_t lfb_phys;
static uint32_t *fb;
static uint32_t fb_w, fb_h, fb_pitch;
static int graphics_on;

static void dw(uint16_t idx, uint16_t val)
{
    outw(DISPI_INDEX, idx);
    outw(DISPI_DATA, val);
}

static uint16_t dr(uint16_t idx)
{
    outw(DISPI_INDEX, idx);
    return inw(DISPI_DATA);
}

int vbe_init(void)
{
    uint16_t id = dr(DISPI_ID);

    if ((id & 0xFFF0u) != 0xB0C0u) {
        kprintf("vbe: no DISPI (id=%04x)\n", id);
        return -1;
    }

    uint8_t b, s, f;

    if (pci_find_vga(&b, &s, &f)) {
        kprintf("vbe: no VGA on PCI\n");
        return -1;
    }

    uint32_t bar = pci_bar(b, s, f, 0);

    if (bar & 1u) {
        kprintf("vbe: BAR0 is IO, not memory\n");
        return -1;
    }

    lfb_phys = bar & 0xFFFFFFF0u;

    kprintf("vbe: DISPI %04x, VGA %02x:%02x.%x, LFB=%08x\n",
            id, b, s, f, lfb_phys);

    return 0;
}

int vbe_set_mode(uint32_t w, uint32_t h, uint32_t bpp)
{
    if (!lfb_phys)
        return -1;

    if (bpp != 32) {
        kprintf("vbe: only 32bpp supported for now\n");
        return -1;
    }

    if (w > 2048 || h > 2048)
        return -1;

    uint32_t bytes = w * h * 4u;

    if (bytes > 8u * 1024u * 1024u)
        return -1;

    if (vmm_map(FB_VIRT, lfb_phys, bytes, VMM_RW)) {
        kprintf("vbe: LFB map failed\n");
        return -1;
    }

    dw(DISPI_ENABLE, 0x00);
    dw(DISPI_XRES,   (uint16_t)w);
    dw(DISPI_YRES,   (uint16_t)h);
    dw(DISPI_BPP,    (uint16_t)bpp);
    dw(DISPI_VIRT_W, (uint16_t)w);
    dw(DISPI_VIRT_H, (uint16_t)h);
    dw(DISPI_X_OFF,  0);
    dw(DISPI_Y_OFF,  0);
    dw(DISPI_ENABLE, 0x41);          /* enable | LFB */

    fb = (uint32_t *)FB_VIRT;
    fb_w = w;
    fb_h = h;
    fb_pitch = w;
    graphics_on = 1;
    mouse_set_bounds(w, h);
    return 0;
}

void vbe_text_mode(void)
{
    if (!graphics_on)
        return;

    dw(DISPI_ENABLE, 0x00);

    vga_force_text_mode(); 
    vga_restore_font();     

    fb = 0;
    fb_w = fb_h = fb_pitch = 0;
    graphics_on = 0;
    mouse_set_bounds(640, 400);

    scr_color(7, 0);
    scr_clear();
    scr_goto(0, 0);

    vga_diag();
}

uint32_t *vbe_fb(void)     { return fb; }
uint32_t  vbe_width(void)  { return fb_w; }
uint32_t  vbe_height(void) { return fb_h; }
uint32_t  vbe_pitch(void)  { return fb_pitch; }