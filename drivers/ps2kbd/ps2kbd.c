#include <stdint.h>
#include <kernel/drv.h>

#define ST 0x64
#define DT 0x60

static const kdrv_api_t *A;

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

static void kbd_irq(void)
{
    uint8_t s = A->inb(ST);

    if (!(s & 1))
        return;

    /* bit5 = 1 — это байт мыши, его заберёт IRQ12 */
    if (s & 0x20)
        return;

    A->kbd_feed(A->inb(DT));
}

__attribute__((section(".text.entry")))
int drv_main(const kdrv_api_t *api)
{
    A = api;

    if (!A || A->abi != KDRV_ABI)
        return -1;

    if (wait_w()) return -2;
    A->outb(ST, 0xAD);              /* выключить порт клавиатуры */

    if (wait_w()) return -2;
    A->outb(ST, 0xA7);              /* выключить aux */

    flush();

    if (wait_w()) return -2;
    A->outb(ST, 0x20);              /* читать конфигурацию */

    if (wait_r()) return -2;
    uint8_t cfg = A->inb(DT);

    cfg |= 0x01;                    /* IRQ1 enable */
    cfg |= 0x40;                    /* трансляция set2 -> set1 */
    cfg &= (uint8_t)~0x10;          /* такты порта 1 включены */

    if (wait_w()) return -2;
    A->outb(ST, 0x60);
    if (wait_w()) return -2;
    A->outb(DT, cfg);

    if (wait_w()) return -2;
    A->outb(ST, 0xAE);              /* включить порт клавиатуры */

    flush();

    if (A->irq_install(1, kbd_irq))
        return -3;

    A->log("ps2kbd: ready\n");
    return 0;
}