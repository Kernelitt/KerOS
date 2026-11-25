#include <stdint.h>
#include <kernel/drv.h>

#define ST 0x64
#define DT 0x60

static const kdrv_api_t *A;

static uint8_t pkt[3];
static int idx;

static int wait_w(void)
{
    for (int i = 0; i < 100000; i++)
        if (!(A->inb(ST) & 2))
            return 0;
    return -1;
}

static int wait_r(void)
{
    for (int i = 0; i < 100000; i++)
        if (A->inb(ST) & 1)
            return 0;
    return -1;
}

static void flush(void)
{
    while (A->inb(ST) & 1)
        (void)A->inb(DT);
}

static int aux_cmd(uint8_t b)
{
    if (wait_w()) return -1;
    A->outb(ST, 0xD4);
    if (wait_w()) return -1;
    A->outb(DT, b);
    return 0;
}

static void mouse_irq(void)
{
    uint8_t s = A->inb(ST);

    if (!(s & 1))
        return;

    /* bit5 = 0 — байт клавиатуры, его заберёт IRQ1 */
    if (!(s & 0x20))
        return;

    uint8_t b = A->inb(DT);

    if (idx == 0) {
        if (!(b & 0x08))
            return;
        pkt[0] = b;
        idx = 1;
        return;
    }

    pkt[idx++] = b;

    if (idx < 3)
        return;

    idx = 0;

    if (pkt[0] & 0xC0)              /* переполнение — пакет мусорный */
        return;

    int32_t dx = (int32_t)(int8_t)pkt[1];
    int32_t dy = -(int32_t)(int8_t)pkt[2];   /* PS/2: + вверх → экран: + вниз */

    A->mouse_feed(dx, dy, (uint32_t)(pkt[0] & 7));
}

__attribute__((section(".text.entry")))
int drv_main(const kdrv_api_t *api)
{
    A = api;

    if (!A || A->abi != KDRV_ABI)
        return -1;

    idx = 0;

    if (wait_w()) return -2;
    A->outb(ST, 0xA8);              /* включить aux-порт */

    if (wait_w()) return -2;
    A->outb(ST, 0x20);
    if (wait_r()) return -2;
    uint8_t cfg = A->inb(DT);

    cfg |= 0x02;                    /* IRQ12 enable */
    cfg &= (uint8_t)~0x20;          /* такты порта 2 включены */

    if (wait_w()) return -2;
    A->outb(ST, 0x60);
    if (wait_w()) return -2;
    A->outb(DT, cfg);

    flush();

    if (aux_cmd(0xF4))              /* enable data reporting */
        return -3;

    if (wait_r()) return -3;
    uint8_t ack = A->inb(DT);

    if (ack != 0xFA) {
        A->log("ps2mouse: bad ACK %02x\n", ack);
        return -4;
    }

    if (A->irq_install(12, mouse_irq))
        return -5;

    A->log("ps2mouse: ready\n");
    return 0;
}