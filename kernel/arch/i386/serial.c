#include <kernel/io.h>
#include <kernel/console.h>

#define COM1 0x3F8

void serial_init(void) {
    outb(COM1 + 1, 0x00);   /* IRQ off      */
    outb(COM1 + 3, 0x80);   /* DLAB on      */
    outb(COM1 + 0, 0x03);   /* 38400 baud   */
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x03);   /* 8N1          */
    outb(COM1 + 2, 0xC7);   /* FIFO         */
    outb(COM1 + 4, 0x0B);   /* DTR|RTS|OUT2 */
}

void serial_putc(char c) {
    while (!(inb(COM1 + 5) & 0x20)) { }
    outb(COM1, (uint8_t)c);
    if (c == '\n') serial_putc('\r');
}

/* Ранний канал: работает даже без инициализации UART */
void debugcon_putc(char c) { outb(0x402, (uint8_t)c); outb(0xE9, (uint8_t)c); }