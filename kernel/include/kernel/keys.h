#pragma once

/* Клавиши вне ASCII. kbd_getchar()/api->getc() возвращают int. */
#define KEY_UP      0x101
#define KEY_DOWN    0x102
#define KEY_RIGHT   0x103
#define KEY_LEFT    0x104
#define KEY_HOME    0x105
#define KEY_END     0x106
#define KEY_PGUP    0x107
#define KEY_PGDN    0x108
#define KEY_DELETE  0x109
#define KEY_INSERT  0x10A

#define KEY_F1      0x110
#define KEY_F2      0x111
#define KEY_F3      0x112
#define KEY_F4      0x113
#define KEY_F5      0x114
#define KEY_F6      0x115
#define KEY_F7      0x116
#define KEY_F8      0x117
#define KEY_F9      0x118
#define KEY_F10     0x119
#define KEY_F11     0x11A
#define KEY_F12     0x11B

#define KEY_ESC     0x1B

/* Ctrl+буква даёт код 0x01..0x1A */
#define CTRL_KEY(c) ((c) & 0x1F)