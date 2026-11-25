#pragma once
#include <stdint.h>

void fb_char(int32_t x, int32_t y, char c, uint32_t fg, uint32_t bg);
void fb_text(int32_t x, int32_t y, const char *s, uint32_t fg, uint32_t bg);
void fb_blit(int32_t dx, int32_t dy, uint32_t w, uint32_t h, const uint32_t *src);
void fb_blit_ex(int32_t dx, int32_t dy, uint32_t w, uint32_t h, const uint32_t *src);
void fb_clear(uint32_t color);
void fb_pixel(int32_t x, int32_t y, uint32_t color);
void fb_rect(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color);
void fb_line(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint32_t color);
int  fb_bmp(int32_t dx, int32_t dy, const void *data, uint32_t len);