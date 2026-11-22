#include <stdint.h>
#include <kernel/io.h>
#include <kernel/console.h>
#include <kernel/kbd.h>
#include <kernel/power.h>
#include <kernel/keys.h>

#define KBD_STATUS 0x64
#define KBD_DATA   0x60
#define TIMEOUT    100000

#define RING_SIZE  256
#define RING_MASK  (RING_SIZE - 1)

static volatile uint16_t ring[RING_SIZE];
static volatile uint32_t ring_head;
static volatile uint32_t ring_tail;

static int ctrl, alt, shift, caps, e0;

static void push(uint16_t k)
{
    uint32_t next = (ring_head + 1) & RING_MASK;

    if (next == ring_tail)
        return;

    ring[ring_head] = k;
    ring_head = next;
}

int kbd_getchar(void)
{
    while (ring_tail == ring_head)
        __asm__ volatile ("sti; hlt");

    uint16_t k = ring[ring_tail];
    ring_tail = (ring_tail + 1) & RING_MASK;

    return (int)k;
}

static const char keymap[128] = {
    [0x01] = 27,
    [0x02] = '1', [0x03] = '2', [0x04] = '3', [0x05] = '4',
    [0x06] = '5', [0x07] = '6', [0x08] = '7', [0x09] = '8',
    [0x0A] = '9', [0x0B] = '0', [0x0C] = '-', [0x0D] = '=',
    [0x0E] = '\b', [0x0F] = '\t',
    [0x10] = 'q', [0x11] = 'w', [0x12] = 'e', [0x13] = 'r',
    [0x14] = 't', [0x15] = 'y', [0x16] = 'u', [0x17] = 'i',
    [0x18] = 'o', [0x19] = 'p', [0x1A] = '[', [0x1B] = ']',
    [0x1C] = '\n',
    [0x1E] = 'a', [0x1F] = 's', [0x20] = 'd', [0x21] = 'f',
    [0x22] = 'g', [0x23] = 'h', [0x24] = 'j', [0x25] = 'k',
    [0x26] = 'l', [0x27] = ';', [0x28] = '\'', [0x29] = '`',
    [0x2B] = '\\',
    [0x2C] = 'z', [0x2D] = 'x', [0x2E] = 'c', [0x2F] = 'v',
    [0x30] = 'b', [0x31] = 'n', [0x32] = 'm', [0x33] = ',',
    [0x34] = '.', [0x35] = '/', [0x39] = ' ',
};

static const char keymap_shift[128] = {
    [0x01] = 27,
    [0x02] = '!', [0x03] = '@', [0x04] = '#', [0x05] = '$',
    [0x06] = '%', [0x07] = '^', [0x08] = '&', [0x09] = '*',
    [0x0A] = '(', [0x0B] = ')', [0x0C] = '_', [0x0D] = '+',
    [0x0E] = '\b', [0x0F] = '\t',
    [0x10] = 'Q', [0x11] = 'W', [0x12] = 'E', [0x13] = 'R',
    [0x14] = 'T', [0x15] = 'Y', [0x16] = 'U', [0x17] = 'I',
    [0x18] = 'O', [0x19] = 'P', [0x1A] = '{', [0x1B] = '}',
    [0x1C] = '\n',
    [0x1E] = 'A', [0x1F] = 'S', [0x20] = 'D', [0x21] = 'F',
    [0x22] = 'G', [0x23] = 'H', [0x24] = 'J', [0x25] = 'K',
    [0x26] = 'L', [0x27] = ':', [0x28] = '"', [0x29] = '~',
    [0x2B] = '|',
    [0x2C] = 'Z', [0x2D] = 'X', [0x2E] = 'C', [0x2F] = 'V',
    [0x30] = 'B', [0x31] = 'N', [0x32] = 'M', [0x33] = '<',
    [0x34] = '>', [0x35] = '?', [0x39] = ' ',
};

static int wait_write(void)
{
    for (int i = 0; i < TIMEOUT; i++)
        if (!(inb(KBD_STATUS) & 2))
            return 0;
    return -1;
}

static int wait_read(void)
{
    for (int i = 0; i < TIMEOUT; i++)
        if (inb(KBD_STATUS) & 1)
            return 0;
    return -1;
}

static void flush(void)
{
    while (inb(KBD_STATUS) & 1)
        (void)inb(KBD_DATA);
}

static void redraw_tail(const char *buf, uint32_t len, uint32_t pos)
{
    for (uint32_t i = pos; i < len; i++)
        console_putc(buf[i]);

    /* Стираем один лишний символ, который мог остаться справа */
    console_putc(' ');

    /* Возвращаем курсор на место.
       Важно: '\b' у нас теперь только двигает курсор, не стирает. */
    for (uint32_t i = pos; i <= len; i++)
        console_putc('\b');
}

int kbd_getline(char *buf, uint32_t max)
{
    if (!buf || max == 0)
        return -1;

    uint32_t len = 0, pos = 0;
    buf[0] = 0;

    for (;;) {
        int k = kbd_getchar();

        if (k == '\n' || k == '\r') {
            console_putc('\n');
            buf[len] = 0;
            return (int)len;
        }

        if (k == KEY_LEFT) {
            if (pos) {
                pos--;
                console_putc('\b');
            }
            continue;
        }

        if (k == KEY_RIGHT) {
            if (pos < len) {
                console_putc(buf[pos]);
                pos++;
            }
            continue;
        }

        if (k == KEY_HOME) {
            while (pos) {
                pos--;
                console_putc('\b');
            }
            continue;
        }

        if (k == KEY_END) {
            while (pos < len) {
                console_putc(buf[pos]);
                pos++;
            }
            continue;
        }

        if (k == '\b') {
            if (!pos)
                continue;

            for (uint32_t i = pos - 1; i + 1 < len; i++)
                buf[i] = buf[i + 1];

            len--;
            pos--;

            /* Сдвигаем курсор назад на место удалённого символа */
            console_putc('\b');

            redraw_tail(buf, len, pos);
            continue;
        }

        if (k == KEY_DELETE) {
            if (pos >= len)
                continue;

            for (uint32_t i = pos; i + 1 < len; i++)
                buf[i] = buf[i + 1];

            len--;

            redraw_tail(buf, len, pos);
            continue;
        }

        if (k >= 0x100)
            continue;

        if (k < 32 || k > 126)
            continue;

        if (len + 1 >= max)
            continue;

        for (uint32_t i = len; i > pos; i--)
            buf[i] = buf[i - 1];

        buf[pos] = (char)k;
        len++;

        console_putc((char)k);
        pos++;

        if (pos < len)
            redraw_tail(buf, len, pos);
    }
}

int kbd_init(void)
{
    if (wait_write()) return -1;
    outb(KBD_STATUS, 0xAD);
    if (wait_write()) return -1;
    outb(KBD_STATUS, 0xA7);

    flush();

    if (wait_write()) return -1;
    outb(KBD_STATUS, 0x20);
    if (wait_read()) return -1;

    uint8_t cfg = inb(KBD_DATA);

    cfg |= 0x01;
    cfg |= 0x40;
    cfg &= ~0x02;
    cfg &= ~0x10;
    cfg |= 0x20;

    if (wait_write()) return -1;
    outb(KBD_STATUS, 0x60);
    if (wait_write()) return -1;
    outb(KBD_DATA, cfg);

    if (wait_write()) return -1;
    outb(KBD_STATUS, 0xAE);

    flush();
    return 0;
}

void kbd_reset(void)
{
    if (wait_write() == 0)
        outb(KBD_STATUS, 0xFE);
}

void kbd_irq(void)
{
    if (!(inb(KBD_STATUS) & 1))
        return;

    uint8_t sc = inb(KBD_DATA);

    if (sc == 0xE0) {
        e0 = 1;
        return;
    }

    if (e0) {
        e0 = 0;

        int released = (sc & 0x80) != 0;
        uint8_t code = sc & 0x7F;

        if (code == 0x1D) { ctrl = !released; return; }
        if (code == 0x38) { alt  = !released; return; }

        if (released)
            return;

        if (code == 0x53 && ctrl && alt) {
            power_reboot();
            return;
        }

        switch (code) {
        case 0x48: push(KEY_UP);     break;
        case 0x50: push(KEY_DOWN);   break;
        case 0x4B: push(KEY_LEFT);   break;
        case 0x4D: push(KEY_RIGHT);  break;
        case 0x47: push(KEY_HOME);   break;
        case 0x4F: push(KEY_END);    break;
        case 0x49: push(KEY_PGUP);   break;
        case 0x51: push(KEY_PGDN);   break;
        case 0x53: push(KEY_DELETE); break;
        case 0x52: push(KEY_INSERT); break;
        default: break;
        }

        return;
    }

    if (sc & 0x80) {
        uint8_t r = sc & 0x7F;

        if (r == 0x1D) ctrl = 0;
        else if (r == 0x38) alt = 0;
        else if (r == 0x2A || r == 0x36) shift = 0;

        return;
    }

    if (sc == 0x1D) { ctrl = 1;  return; }
    if (sc == 0x38) { alt  = 1;  return; }
    if (sc == 0x2A || sc == 0x36) { shift = 1; return; }
    if (sc == 0x3A) { caps = !caps; return; }

    if (sc >= 0x3B && sc <= 0x44) {
        push((uint16_t)(KEY_F1 + (sc - 0x3B)));
        return;
    }

    if (sc == 0x57) { push(KEY_F11); return; }
    if (sc == 0x58) { push(KEY_F12); return; }

    if (ctrl && alt) {
        char c = keymap[sc];

        if (c == 'q') {
            power_poweroff();
            return;
        }

        if (c == 'h') {
            power_halt();
            return;
        }

        if (c == 'p') {
            push('/');
            return;
        }

        return;
    }

    char c = shift ? keymap_shift[sc] : keymap[sc];

    if (!c)
        return;

    if (caps) {
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        else if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    }

    if (ctrl) {
        if (c >= 'a' && c <= 'z') { push((uint16_t)(c & 0x1F)); return; }
        if (c >= 'A' && c <= 'Z') { push((uint16_t)((c - 'A' + 1) & 0x1F)); return; }
    }

    push((uint8_t)c);
}

int kbd_poll_char(void)
{
    if (ring_tail == ring_head)
        return -1;

    uint16_t k = ring[ring_tail];
    ring_tail = (ring_tail + 1) & RING_MASK;

    return (int)k;
}