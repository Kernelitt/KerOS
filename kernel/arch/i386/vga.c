#include <stdint.h>
#include <kernel/console.h>
#include <kernel/io.h>

#define VGA_MEM ((volatile uint16_t *)0xC00B8000u)
#define VW 80u
#define VH 25u

#define FONT_BYTES  (256u * 32u)
#define PLANE2_VIRT 0xC00A0000u

/* ---------- текстовая консоль ---------- */

static uint32_t cx, cy;
static uint8_t attr = 0x07;
static int wrap_pending;

/* ---------- сохраняемое состояние ---------- */

static uint8_t vga_sr[5];
static uint8_t vga_cr[0x19];
static uint8_t vga_gr[9];
static uint8_t vga_ar[0x15];
static uint8_t vga_misc;
static int vga_saved;

static uint8_t vga_font[FONT_BYTES];
static int font_saved;

typedef struct {
    uint8_t sr0, sr2, sr4;
    uint8_t gr4, gr5, gr6;
} plane_state_t;

/* ---------- помощники ДО первого использования ---------- */

static uint8_t rd_sr(uint8_t i) { outb(0x3C4, i); return inb(0x3C5); }
static void    wr_sr(uint8_t i, uint8_t v) { outb(0x3C4, i); outb(0x3C5, v); }
static uint8_t rd_gr(uint8_t i) { outb(0x3CE, i); return inb(0x3CF); }
static void    wr_gr(uint8_t i, uint8_t v) { outb(0x3CE, i); outb(0x3CF, v); }

/* ---------- курсор и прокрутка ---------- */

static void hw_cursor(void)
{
    uint16_t pos = (uint16_t)(cy * VW + cx);

    outb(0x3D4, 0x0F);
    outb(0x3D5, (uint8_t)(pos & 0xFF));
    outb(0x3D4, 0x0E);
    outb(0x3D5, (uint8_t)((pos >> 8) & 0xFF));
}

static void scroll(void)
{
    for (uint32_t y = 1; y < VH; y++)
        for (uint32_t x = 0; x < VW; x++)
            VGA_MEM[(y - 1) * VW + x] = VGA_MEM[y * VW + x];

    for (uint32_t x = 0; x < VW; x++)
        VGA_MEM[(VH - 1) * VW + x] = ((uint16_t)attr << 8) | ' ';
}

static void newline(void)
{
    cx = 0;
    wrap_pending = 0;
    cy++;

    if (cy >= VH) {
        scroll();
        cy = VH - 1;
    }
}

/* ---------- экранный API ---------- */

void scr_clear(void)
{
    for (uint32_t i = 0; i < VW * VH; i++)
        VGA_MEM[i] = ((uint16_t)attr << 8) | ' ';

    cx = 0;
    cy = 0;
    wrap_pending = 0;
    hw_cursor();
}

void scr_goto(uint32_t x, uint32_t y)
{
    if (x >= VW) x = VW - 1;
    if (y >= VH) y = VH - 1;

    cx = x;
    cy = y;
    wrap_pending = 0;
    hw_cursor();
}

void scr_color(uint8_t fg, uint8_t bg)
{
    attr = (uint8_t)(((bg & 0x0F) << 4) | (fg & 0x0F));
}

void scr_size(uint32_t *w, uint32_t *h)
{
    if (w) *w = VW;
    if (h) *h = VH;
}

void scr_cursor(int on)
{
    outb(0x3D4, 0x0A);
    uint8_t v = inb(0x3D5);

    outb(0x3D4, 0x0A);
    outb(0x3D5, on ? (uint8_t)(v & 0x1F) : (uint8_t)(v | 0x20));
}

static void putc_raw(char c)
{
    if (wrap_pending)
        newline();

    switch (c) {
    case '\n':
        newline();
        break;

    case '\r':
        cx = 0;
        wrap_pending = 0;
        break;

    case '\t': {
        uint32_t nx = (cx + 8) & ~7u;

        if (nx >= VW)
            newline();
        else
            cx = nx;

        break;
    }

    case '\b':
        if (wrap_pending)
            wrap_pending = 0;
        else if (cx > 0)
            cx--;
        break;

    default:
        VGA_MEM[cy * VW + cx] = ((uint16_t)attr << 8) | (uint8_t)c;

        if (cx + 1 < VW)
            cx++;
        else
            wrap_pending = 1;

        break;
    }
}

void scr_putc(char c)
{
    putc_raw(c);
    hw_cursor();
}

void scr_puts(const char *s)
{
    while (*s)
        putc_raw(*s++);

    hw_cursor();
}

/* ---------- сохранение / восстановление регистров ---------- */

void vga_save_state(void)
{
    vga_misc = inb(0x3C2);

    for (uint8_t i = 0; i < 5; i++)
        vga_sr[i] = rd_sr(i);

    for (uint8_t i = 0; i < 0x19; i++) {
        outb(0x3D4, i);
        vga_cr[i] = inb(0x3D5);
    }

    for (uint8_t i = 0; i < 9; i++)
        vga_gr[i] = rd_gr(i);

    for (uint8_t i = 0; i < 0x15; i++) {
        (void)inb(0x3DA);
        outb(0x3C0, i);
        vga_ar[i] = inb(0x3C1);
    }

    (void)inb(0x3DA);
    outb(0x3C0, 0x20);

    vga_saved = 1;
}

void vga_restore_state(void)
{
    if (!vga_saved)
        return;

    outb(0x3C2, vga_misc);

    wr_sr(0, 0x01);                     /* synchronous reset */

    for (uint8_t i = 1; i < 5; i++)
        wr_sr(i, vga_sr[i]);

    wr_sr(0, 0x03);                     /* снять reset */

    outb(0x3D4, 0x11);                  /* снять защиту CR0..CR7 */
    outb(0x3D5, (uint8_t)(vga_cr[0x11] & 0x7F));

    for (uint8_t i = 0; i < 0x19; i++) {
        outb(0x3D4, i);
        outb(0x3D5, vga_cr[i]);
    }

    for (uint8_t i = 0; i < 9; i++)
        wr_gr(i, vga_gr[i]);

    for (uint8_t i = 0; i < 0x15; i++) {
        (void)inb(0x3DA);
        outb(0x3C0, i);
        outb(0x3C0, vga_ar[i]);
    }

    (void)inb(0x3DA);
    outb(0x3C0, 0x20);                  /* PAS = 1 */
}

/* ---------- сохранение / восстановление шрифта (plane 2) ---------- */

static void plane2_begin(plane_state_t *s)
{
    s->sr0 = rd_sr(0);
    s->sr2 = rd_sr(2);
    s->sr4 = rd_sr(4);
    s->gr4 = rd_gr(4);
    s->gr5 = rd_gr(5);
    s->gr6 = rd_gr(6);

    wr_sr(0, 0x01);
    wr_sr(2, 0x04);      /* запись в plane 2 */
    wr_sr(4, 0x07);      /* planar, odd/even off */
    wr_gr(4, 0x02);      /* чтение из plane 2 */
    wr_gr(5, 0x00);
    wr_gr(6, 0x05);      /* graphics, окно A0000 64K */
    wr_sr(0, 0x03);
}

static void plane2_end(const plane_state_t *s)
{
    wr_sr(0, 0x01);
    wr_sr(2, s->sr2);
    wr_sr(4, s->sr4);
    wr_gr(4, s->gr4);
    wr_gr(5, s->gr5);
    wr_gr(6, s->gr6);
    wr_sr(0, s->sr0);
}

void vga_save_font(void)
{
    plane_state_t st;
    volatile uint8_t *src = (volatile uint8_t *)PLANE2_VIRT;

    plane2_begin(&st);

    for (uint32_t i = 0; i < FONT_BYTES; i++)
        vga_font[i] = src[i];

    plane2_end(&st);

    font_saved = 1;
}

void vga_restore_font(void)
{
    if (!font_saved)
        return;

    plane_state_t st;
    volatile uint8_t *dst = (volatile uint8_t *)PLANE2_VIRT;

    plane2_begin(&st);

    for (uint32_t i = 0; i < FONT_BYTES; i++)
        dst[i] = vga_font[i];

    plane2_end(&st);
}

int vga_state_saved(void) { return vga_saved; }
int vga_font_saved(void)  { return font_saved; }

static const uint8_t mode3_misc = 0x67;

static const uint8_t mode3_sr[5] = {
    0x03, 0x00, 0x03, 0x00, 0x02
};

static const uint8_t mode3_cr[25] = {
    0x5F, 0x4F, 0x50, 0x82, 0x55, 0x81, 0xBF, 0x1F,
    0x00, 0x4F, 0x0D, 0x0E, 0x00, 0x00, 0x00, 0x50,
    0x9C, 0x8E, 0x8F, 0x28, 0x1F, 0x96, 0xB9, 0xA3, 0xFF
};

static const uint8_t mode3_gr[9] = {
    0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x0E, 0x00, 0xFF
};

static const uint8_t mode3_ar[21] = {
    0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x14, 0x07,
    0x38, 0x39, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F,
    0x0C, 0x00, 0x0F, 0x08, 0x00
};

void vga_force_text_mode(void)
{
    /* держим секвенсор в сбросе, пока программируем остальное */
    outb(0x3C4, 0x00);
    outb(0x3C5, 0x01);

    outb(0x3C2, mode3_misc);

    /* снять защиту CR0..CR7 */
    outb(0x3D4, 0x11);
    outb(0x3D5, 0x0E);

    for (uint8_t i = 0; i < 25; i++) {
        outb(0x3D4, i);
        outb(0x3D5, mode3_cr[i]);
    }

    /* i=0 запишет SR0=0x03 и снимет сброс */
    for (uint8_t i = 0; i < 5; i++) {
        outb(0x3C4, i);
        outb(0x3C5, mode3_sr[i]);
    }

    for (uint8_t i = 0; i < 9; i++) {
        outb(0x3CE, i);
        outb(0x3CF, mode3_gr[i]);
    }

    for (uint8_t i = 0; i < 21; i++) {
        (void)inb(0x3DA);
        outb(0x3C0, i);
        outb(0x3C0, mode3_ar[i]);
    }

    (void)inb(0x3DA);
    outb(0x3C0, 0x20);      /* PAS = 1, экран включён */
}

void vga_diag(void)
{
    const uint8_t *g = &vga_font[0x41 * 32];   /* глиф 'A' */

    kprintf("font A:");
    for (int i = 0; i < 16; i++)
        kprintf(" %02x", g[i]);
    kprintf("\n");

    outb(0x3C4, 1);
    uint8_t sr1 = inb(0x3C5);

    outb(0x3CE, 6);
    uint8_t gr6 = inb(0x3CF);

    (void)inb(0x3DA);
    outb(0x3C0, 0x10);
    uint8_t ar10 = inb(0x3C1);
    (void)inb(0x3DA);
    outb(0x3C0, 0x20);

    kprintf("sr1=%02x gr6=%02x ar10=%02x cell0=%04x\n",
            sr1, gr6, ar10, (uint32_t)VGA_MEM[0]);
}

const uint8_t *vga_get_font(void)
{
    return font_saved ? vga_font : 0;
}
/* ---------- инициализация ---------- */

void vga_init(void)
{
    attr = 0x07;
    scr_clear();
    vga_save_state();
    vga_save_font();
}