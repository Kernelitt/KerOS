#include <stdint.h>
#include <kernel/io.h>
#include <kernel/console.h>
#include <kernel/pic.h>
#include <kernel/mouse.h>

#define MOUSE_STATUS 0x64
#define MOUSE_DATA   0x60
#define MOUSE_CMD    0x64

#define TIMEOUT 100000

#define DBG(c) do { outb(0x402, c); outb(0xE9, c); } while(0)

static volatile uint8_t packet[3];
static volatile uint32_t packet_index;

static volatile uint32_t buttons;
static volatile int changed;

static int32_t mouse_x;
static int32_t mouse_y;

static const uint32_t screen_w = 640;
static const uint32_t screen_h = 400;

static uint32_t read_flags_and_cli(void)
{
    uint32_t flags;
    __asm__ volatile ("pushfl; popl %0; cli" : "=r"(flags));
    return flags;
}

static void restore_flags(uint32_t flags)
{
    __asm__ volatile ("pushl %0; popfl" : : "r"(flags) : "memory");
}

static int wait_write(void)
{
    for (int i = 0; i < TIMEOUT; i++)
        if (!(inb(MOUSE_STATUS) & 2))
            return 0;

    return -1;
}

static int wait_read(void)
{
    for (int i = 0; i < TIMEOUT; i++)
        if (inb(MOUSE_STATUS) & 1)
            return 0;

    return -1;
}

static void mouse_flush(void)
{
    while (inb(MOUSE_STATUS) & 1)
        (void)inb(MOUSE_DATA);
}

static int mouse_write(uint8_t b)
{
    if (wait_write())
        return -1;

    outb(MOUSE_CMD, 0xD4);

    if (wait_write())
        return -1;

    outb(MOUSE_DATA, b);
    return 0;
}

static int mouse_read(uint8_t *b)
{
    if (wait_read())
        return -1;

    *b = inb(MOUSE_DATA);
    return 0;
}

int mouse_init(void)
{
    DBG('M');
    
    mouse_flush();

    DBG('1');
    
    /* Включаем второй порт PS/2 (мышь) */
    if (wait_write()) {
        kprintf("mouse: wait_write fail at step 1\n");
        return -1;
    }

    outb(MOUSE_CMD, 0xA8);

    DBG('2');

    /* Читаем конфигурационный байт */
    if (wait_write()) {
        kprintf("mouse: wait_write fail at step 2\n");
        return -1;
    }

    outb(MOUSE_CMD, 0x20);

    uint8_t cfg;

    if (mouse_read(&cfg)) {
        kprintf("mouse: mouse_read fail at step 3\n");
        return -1;
    }

    DBG('3');

    /* Разрешаем прерывание второго порта и снимаем запрещение часов */
    cfg |= (1u << 1);
    cfg &= ~(1u << 5);

    if (wait_write()) {
        kprintf("mouse: wait_write fail at step 4\n");
        return -1;
    }

    outb(MOUSE_CMD, 0x60);

    if (wait_write()) {
        kprintf("mouse: wait_write fail at step 5\n");
        return -1;
    }

    outb(MOUSE_DATA, cfg);

    DBG('4');

    /* Включаем поток данных мыши */
    if (mouse_write(0xF4)) {
        kprintf("mouse: mouse_write(0xF4) fail\n");
        return -1;
    }

    uint8_t ack;

    if (mouse_read(&ack)) {
        kprintf("mouse: no ACK from mouse (got timeout)\n");
        return -1;
    }

    if (ack != 0xFA) {
        kprintf("mouse: bad ACK 0x%02x (expected 0xFA)\n", ack);
        return -1;
    }

    DBG('5');

    packet_index = 0;
    buttons = 0;
    changed = 0;

    mouse_x = (int32_t)(screen_w / 2);
    mouse_y = (int32_t)(screen_h / 2);

    pic_mask(2, 1);
    pic_mask(12, 1);

    DBG('6');

    kprintf("mouse: PS/2 mouse ready\n");
    return 0;
}

void mouse_irq(void)
{
    if (!(inb(MOUSE_STATUS) & 1))
        return;

    uint8_t b = inb(MOUSE_DATA);

    if (packet_index == 0) {
        if (!(b & 0x08))
            return;

        packet[0] = b;
        packet_index = 1;
        return;
    }

    packet[packet_index++] = b;

    if (packet_index < 3)
        return;

    packet_index = 0;

    int32_t dx = (int8_t)packet[1];
    int32_t dy = (int8_t)packet[2];

    buttons = packet[0] & 0x07;

    mouse_x += dx;
    mouse_y -= dy;

    if (mouse_x < 0)
        mouse_x = 0;

    if (mouse_y < 0)
        mouse_y = 0;

    if (mouse_x >= (int32_t)screen_w)
        mouse_x = (int32_t)screen_w - 1;

    if (mouse_y >= (int32_t)screen_h)
        mouse_y = (int32_t)screen_h - 1;

    changed = 1;
}

void mouse_get_state(int32_t *x, int32_t *y, uint32_t *btns)
{
    uint32_t flags = read_flags_and_cli();

    if (x)
        *x = mouse_x;

    if (y)
        *y = mouse_y;

    if (btns)
        *btns = buttons;

    restore_flags(flags);
}

int mouse_poll(int32_t *x, int32_t *y, uint32_t *btns)
{
    uint32_t flags = read_flags_and_cli();

    if (!changed) {
        restore_flags(flags);
        return 0;
    }

    changed = 0;

    int32_t lx = mouse_x;
    int32_t ly = mouse_y;
    uint32_t lb = buttons;

    restore_flags(flags);

    if (x)
        *x = lx;

    if (y)
        *y = ly;

    if (btns)
        *btns = lb;

    return 1;
}