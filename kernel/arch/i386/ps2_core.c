#include <stdint.h>
#include <kernel/io.h>
#include <kernel/irq.h>
#include <kernel/kbd.h>
#include <kernel/mouse.h>
#include <kernel/acpi.h>
#include <kernel/console.h>
#include <kernel/ps2_core.h>

#define ST 0x64
#define DT 0x60

static uint8_t mpkt[3];
static int midx;
static int kbd_on, mouse_on;

static int w_wait(void)
{
    for (int i = 0; i < 100000; i++)
        if (!(inb(ST) & 2)) return 0;
    return -1;
}

static int r_wait(void)
{
    for (int i = 0; i < 100000; i++)
        if (inb(ST) & 1) return 0;
    return -1;
}

static void flush(void)
{
    while (inb(ST) & 1)
        (void)inb(DT);
}

static void k_irq(void)
{
    uint8_t s = inb(ST);
    if (!(s & 1)) return;
    if (s & 0x20) return;
    kbd_feed(inb(DT));
}

static void m_irq(void)
{
    uint8_t s = inb(ST);
    if (!(s & 1)) return;
    if (!(s & 0x20)) return;

    uint8_t b = inb(DT);

    if (!midx) {
        if (!(b & 0x08)) return;
        mpkt[0] = b;
        midx = 1;
        return;
    }

    mpkt[midx++] = b;
    if (midx < 3) return;
    midx = 0;

    if (mpkt[0] & 0xC0) return;

    /* ВАЖНО: знаки должны совпадать с вашим рабочим ps2mouse.drv */
    int32_t dx = (int32_t)(int8_t)mpkt[1];
    int32_t dy = -(int32_t)(int8_t)mpkt[2];

    mouse_feed(dx, dy, (uint32_t)(mpkt[0] & 7));
}

int ps2_core_start(int want_kbd, int want_mouse)
{
    kbd_on = mouse_on = 0;
    midx = 0;

    if (w_wait()) return 0;
    outb(ST, 0xAD);
    if (w_wait()) return 0;
    outb(ST, 0xA7);
    flush();

    if (w_wait()) return 0;
    outb(ST, 0x20);
    if (r_wait()) return 0;
    uint8_t cfg = inb(DT);

    cfg |= 0x40;
    cfg &= (uint8_t)~0x10;

    if (want_kbd)
        cfg |= 0x01;

    if (want_mouse) {
        cfg |= 0x02;
        cfg &= (uint8_t)~0x20;
    }

    if (w_wait()) return 0;
    outb(ST, 0x60);
    if (w_wait()) return 0;
    outb(DT, cfg);

    if (want_kbd) {
        if (w_wait()) return 0;
        outb(ST, 0xAE);
        flush();
        if (irq_install(1, k_irq) == 0)
            kbd_on = 1;
    }

    if (want_mouse) {
        if (w_wait()) return 0;
        outb(ST, 0xA8);
        if (w_wait()) return 0;
        outb(ST, 0xD4);
        if (w_wait()) return 0;
        outb(DT, 0xF4);
        if (r_wait() == 0) {
            uint8_t ack = inb(DT);
            if (ack == 0xFA && irq_install(12, m_irq) == 0)
                mouse_on = 1;
        }
    }

    return (kbd_on ? 1 : 0) | (mouse_on ? 2 : 0);
}

void ps2_core_stop(void)
{
    if (kbd_on)   { irq_remove(1);  kbd_on = 0; }
    if (mouse_on) { irq_remove(12); mouse_on = 0; }
}

void input_selftest(void)
{
    kprintf("input: press a key / move mouse (2s)...\n");

    uint32_t m0 = mouse_get_irq_count();
    int key = -1;
    int moved = 0;

    for (int i = 0; i < 200; i++) {
        int k = kbd_poll_char();
        if (k >= 0 && key < 0)
            key = k;
        if (mouse_get_irq_count() != m0)
            moved = 1;
        if (key >= 0 && moved)
            break;
        acpi_udelay(10000);
    }

    if (key >= 0)
        kprintf("input: keyboard OK (key=0x%03x)\n", key);
    else
        kprintf("input: keyboard NO DATA\n");

    if (moved)
        kprintf("input: mouse OK (%u packets)\n",
                mouse_get_irq_count() - m0);
    else
        kprintf("input: mouse NO DATA\n");
}