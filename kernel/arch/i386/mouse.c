#include <stdint.h>
#include <kernel/mouse.h>
#include <kernel/xhci.h>

static int32_t screen_w = 640;
static int32_t screen_h = 400;

static volatile int32_t  mouse_x;
static volatile int32_t  mouse_y;
static volatile uint32_t buttons;
static volatile int      changed;
static volatile uint32_t feed_count;
static volatile int32_t  last_dx;
static volatile int32_t  last_dy;

static uint32_t irq_save(void)
{
    uint32_t f;
    __asm__ volatile ("pushfl; popl %0; cli" : "=r"(f));
    return f;
}

static void irq_restore(uint32_t f)
{
    __asm__ volatile ("pushl %0; popfl" : : "r"(f) : "memory");
}

int mouse_init(void)
{
    mouse_x = screen_w / 2;
    mouse_y = screen_h / 2;
    buttons = 0;
    changed = 0;
    feed_count = 0;
    last_dx = 0;
    last_dy = 0;
    return 0;
}

/* Вызывается драйвером. dy: положительное = вниз (экранная конвенция). */
void mouse_feed(int32_t dx, int32_t dy, uint32_t btn)
{
    uint32_t f = irq_save();

    last_dx = dx;
    last_dy = dy;
    feed_count++;

    buttons = btn & 7u;

    int32_t nx = mouse_x - dx;
    int32_t ny = mouse_y - dy;

    if (nx < 0) nx = 0;
    if (ny < 0) ny = 0;
    if (nx >= screen_w) nx = screen_w - 1;
    if (ny >= screen_h) ny = screen_h - 1;

    mouse_x = nx;
    mouse_y = ny;
    changed = 1;

    irq_restore(f);
}

void mouse_center(void)
{
    uint32_t f = irq_save();
    mouse_x = screen_w / 2;
    mouse_y = screen_h / 2;
    changed = 1;
    irq_restore(f);
}

void mouse_get_state(int32_t *x, int32_t *y, uint32_t *btns)
{
    uint32_t f = irq_save();
    if (x) *x = mouse_x;
    if (y) *y = mouse_y;
    if (btns) *btns = buttons;
    irq_restore(f);
}

int mouse_poll(int32_t *x, int32_t *y, uint32_t *btns)
{
    xhci_hid_poll();
    uint32_t f = irq_save();

    if (!changed) {
        irq_restore(f);
        return 0;
    }

    changed = 0;
    int32_t lx = mouse_x;
    int32_t ly = mouse_y;
    uint32_t lb = buttons;

    irq_restore(f);

    if (x) *x = lx;
    if (y) *y = ly;
    if (btns) *btns = lb;
    return 1;
}

void mouse_get_debug(int32_t *dx, int32_t *dy, uint32_t *packets)
{
    uint32_t f = irq_save();
    if (dx) *dx = last_dx;
    if (dy) *dy = last_dy;
    if (packets) *packets = feed_count;
    irq_restore(f);
}

void mouse_set_bounds(uint32_t w, uint32_t h)
{
    if (!w || !h)
        return;

    uint32_t f;
    __asm__ volatile ("pushfl; popl %0; cli" : "=r"(f));

    screen_w = (int32_t)w;
    screen_h = (int32_t)h;

    if (mouse_x >= screen_w) mouse_x = screen_w - 1;
    if (mouse_y >= screen_h) mouse_y = screen_h - 1;
    changed = 1;

    __asm__ volatile ("pushl %0; popfl" : : "r"(f) : "memory");
}

uint32_t mouse_get_irq_count(void)
{
    return feed_count;
}