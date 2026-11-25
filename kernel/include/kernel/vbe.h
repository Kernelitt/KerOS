#pragma once
#include <stdint.h>

int  vbe_init(void);
int  vbe_set_mode(uint32_t w, uint32_t h, uint32_t bpp);
void vbe_text_mode(void);

uint32_t *vbe_fb(void);
uint32_t  vbe_width(void);
uint32_t  vbe_height(void);
uint32_t  vbe_pitch(void);   /* в пикселях */
