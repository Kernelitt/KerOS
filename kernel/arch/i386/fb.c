#include <stdint.h>
#include <kernel/vbe.h>
#include <kernel/fb.h>
#include <kernel/console.h>

void fb_char(int32_t x, int32_t y, char c, uint32_t fg, uint32_t bg)
{
    const uint8_t *font = vga_get_font();

    if (!font)
        return;

    const uint8_t *g = font + (uint32_t)(uint8_t)c * 32u;

    for (int32_t row = 0; row < 16; row++) {
        uint8_t bits = g[row];

        for (int32_t col = 0; col < 8; col++)
            fb_pixel(x + col, y + row,
                     (bits & (0x80u >> col)) ? fg : bg);
    }
}

void fb_text(int32_t x, int32_t y, const char *s, uint32_t fg, uint32_t bg)
{
    if (!s)
        return;

    while (*s) {
        fb_char(x, y, *s++, fg, bg);
        x += 8;
    }
}

void fb_blit_ex(int32_t dx, int32_t dy, uint32_t w, uint32_t h,
                const uint32_t *src, uint32_t src_pitch)
{
    uint32_t *fb = vbe_fb();
    if (!fb || !src) return;

    int32_t sw = (int32_t)vbe_width();
    int32_t sh = (int32_t)vbe_height();
    uint32_t pitch = vbe_pitch();

    for (uint32_t y = 0; y < h; y++) {
        int32_t ty = dy + (int32_t)y;
        if (ty < 0 || ty >= sh) continue;

        uint32_t *row = fb + (uint32_t)ty * pitch;
        const uint32_t *srow = src + y * src_pitch;

        for (uint32_t x = 0; x < w; x++) {
            int32_t tx = dx + (int32_t)x;
            if (tx < 0 || tx >= sw) continue;
            row[tx] = srow[x];
        }
    }
}

void fb_blit(int32_t dx, int32_t dy, uint32_t w, uint32_t h, const uint32_t *src)
{
    fb_blit_ex(dx, dy, w, h, src, w);
}

void fb_clear(uint32_t color)
{
    uint32_t *fb = vbe_fb();

    if (!fb)
        return;

    uint32_t n = vbe_width() * vbe_height();

    for (uint32_t i = 0; i < n; i++)
        fb[i] = color;
}

void fb_pixel(int32_t x, int32_t y, uint32_t color)
{
    uint32_t *fb = vbe_fb();

    if (!fb)
        return;

    if (x < 0 || y < 0)
        return;

    if ((uint32_t)x >= vbe_width() || (uint32_t)y >= vbe_height())
        return;

    fb[(uint32_t)y * vbe_pitch() + (uint32_t)x] = color;
}

void fb_rect(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color)
{
    if (w <= 0 || h <= 0)
        return;

    int32_t x0 = x < 0 ? 0 : x;
    int32_t y0 = y < 0 ? 0 : y;
    int32_t x1 = x + w;
    int32_t y1 = y + h;

    if (x1 > (int32_t)vbe_width())  x1 = (int32_t)vbe_width();
    if (y1 > (int32_t)vbe_height()) y1 = (int32_t)vbe_height();

    uint32_t *fb = vbe_fb();

    if (!fb)
        return;

    for (int32_t yy = y0; yy < y1; yy++) {
        uint32_t *row = fb + (uint32_t)yy * vbe_pitch();

        for (int32_t xx = x0; xx < x1; xx++)
            row[xx] = color;
    }
}

void fb_line(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint32_t color)
{
    int32_t dx = x1 > x0 ? x1 - x0 : x0 - x1;
    int32_t dy = y1 > y0 ? y1 - y0 : y0 - y1;
    int32_t sx = x0 < x1 ? 1 : -1;
    int32_t sy = y0 < y1 ? 1 : -1;
    int32_t err = dx - dy;

    for (;;) {
        fb_pixel(x0, y0, color);

        if (x0 == x1 && y0 == y1)
            break;

        int32_t e2 = err * 2;

        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 <  dx) { err += dx; y0 += sy; }
    }
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0]
         | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

int fb_bmp(int32_t dx, int32_t dy, const void *data, uint32_t len)
{
    const uint8_t *b = (const uint8_t *)data;

    if (!b || len < 54)
        return -1;

    if (b[0] != 'B' || b[1] != 'M')
        return -1;

    uint32_t off  = rd32(b + 10);
    int32_t  w    = (int32_t)rd32(b + 18);
    int32_t  h    = (int32_t)rd32(b + 22);
    uint16_t bpp  = rd16(b + 28);
    uint32_t comp = rd32(b + 30);

    if (comp != 0 || w <= 0 || h == 0)
        return -1;

    if (bpp != 24 && bpp != 32)
        return -1;

    int flip = h > 0;

    if (h < 0)
        h = -h;

    uint32_t stride = ((uint32_t)w * (bpp / 8u) + 3u) & ~3u;

    if (off + stride * (uint32_t)h > len)
        return -1;

    for (int32_t y = 0; y < h; y++) {
        int32_t sy = flip ? (h - 1 - y) : y;
        const uint8_t *row = b + off + (uint32_t)sy * stride;

        for (int32_t x = 0; x < w; x++) {
            uint32_t px;

            if (bpp == 24) {
                px = ((uint32_t)row[x * 3 + 2] << 16)
                   | ((uint32_t)row[x * 3 + 1] << 8)
                   |  (uint32_t)row[x * 3 + 0];
            } else {
                px = ((uint32_t)row[x * 4 + 2] << 16)
                   | ((uint32_t)row[x * 4 + 1] << 8)
                   |  (uint32_t)row[x * 4 + 0];
            }

            fb_pixel(dx + x, dy + y, px);
        }
    }

    return 0;
}