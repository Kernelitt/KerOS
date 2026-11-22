#include <stdarg.h>
#include <stdint.h>
#include <kernel/console.h>
#include <kernel/io.h>

void serial_init(void);
void serial_putc(char c);
void vga_init(void);
void debugcon_putc(char c);

void console_init(void)
{
    serial_init();
    vga_init();
}

void console_putc(char c)
{
    serial_putc(c);
    scr_putc(c);
    debugcon_putc(c);
}

static void num(uint32_t v, unsigned base, int width, char pad, int upper)
{
    const char *d = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    char buf[32];
    int i = 0;

    do {
        buf[i++] = d[v % base];
        v /= base;
    } while (v);

    while (i < width && i < 32)
        buf[i++] = pad;

    while (i)
        console_putc(buf[--i]);
}

void kvprintf(const char *f, va_list ap)
{
    for (; *f; f++) {
        if (*f != '%') {
            console_putc(*f);
            continue;
        }

        f++;

        char pad = ' ';
        int width = 0;

        if (*f == '0') {
            pad = '0';
            f++;
        }

        while (*f >= '0' && *f <= '9')
            width = width * 10 + (*f++ - '0');

        switch (*f) {
        case 'c':
            console_putc((char)va_arg(ap, int));
            break;

        case 's': {
            const char *s = va_arg(ap, const char *);
            if (!s)
                s = "(null)";
            while (*s)
                console_putc(*s++);
            break;
        }

        case 'd': {
            int v = va_arg(ap, int);
            if (v < 0) {
                console_putc('-');
                num((uint32_t)(-(int64_t)v), 10, width, pad, 0);
            } else {
                num((uint32_t)v, 10, width, pad, 0);
            }
            break;
        }

        case 'u':
            num(va_arg(ap, uint32_t), 10, width, pad, 0);
            break;

        case 'x':
            num(va_arg(ap, uint32_t), 16, width, pad, 0);
            break;

        case 'X':
            num(va_arg(ap, uint32_t), 16, width, pad, 1);
            break;

        case 'p': {
            uintptr_t p = (uintptr_t)va_arg(ap, void *);
            console_putc('0');
            console_putc('x');
            num((uint32_t)p, 16, 8, '0', 0);
            break;
        }

        case '%':
            console_putc('%');
            break;

        case 0:
            f--;
            break;

        default:
            console_putc('%');
            console_putc(*f);
            break;
        }
    }
}

void kprintf(const char *f, ...)
{
    va_list ap;
    va_start(ap, f);
    kvprintf(f, ap);
    va_end(ap);
}

void panic(const char *f, ...)
{
    kprintf("\n*** PANIC: ");

    va_list ap;
    va_start(ap, f);
    kvprintf(f, ap);
    va_end(ap);

    kprintf(" ***\n");

    BOCHS_BREAK();

    for (;;)
        __asm__ volatile ("cli; hlt");
}