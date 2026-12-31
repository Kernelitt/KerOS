/* KerHex - hex-редактор файлов */
#include <stdint.h>
#include <stddef.h>
#include <kernel/kapi.h>
#include <kernel/colors.h>
#include <kernel/keys.h>

#define SCREEN_W   80
#define ROWS       22          /* строк дампа: 1..22 */
#define ROW_TOP    1
#define STATUS_ROW 23
#define HELP_ROW   24
#define HEX_X      10
#define ASC_X      59
#define MAX_SIZE   (2u * 1024u * 1024u)

#define CTRL_Q 0x11
#define CTRL_S 0x13
#define CTRL_G 0x07

static kapi_t *api;
static char path[128];
static uint8_t *data;
static uint32_t size;
static uint32_t top;
static uint32_t cur;
static int nibble;             /* 0 = старший, 1 = младший */
static int pane;               /* 0 = hex, 1 = ascii */
static int modified;
static int quit_arm;
static char msg[80];

static int goto_mode;
static char goto_buf[12];
static int goto_len;

static int mouse_cx = -1, mouse_cy = -1;
static uint32_t prev_btn;

/* ---------- строки ---------- */
static uint32_t slen(const char *s)
{ uint32_t n = 0; if (!s) return 0; while (s[n]) n++; return n; }

static void scopy(char *d, const char *s, uint32_t max)
{
    uint32_t i = 0;
    if (!max) return;
    if (!s) { d[0] = 0; return; }
    while (i + 1 < max && s[i]) { d[i] = s[i]; i++; }
    d[i] = 0;
}

static void sappend(char *d, uint32_t max, const char *s)
{ uint32_t n = slen(d); if (n + 1 < max) scopy(d + n, s, max - n); }

static void append_u32(char *d, uint32_t max, uint32_t v)
{
    char t[12]; int n = 0;
    if (!v) t[n++] = '0';
    while (v) { t[n++] = (char)('0' + v % 10); v /= 10; }
    while (n > 0) { char c[2]; c[0] = t[--n]; c[1] = 0; sappend(d, max, c); }
}

static const char hx[] = "0123456789ABCDEF";

static void append_hex32(char *d, uint32_t max, uint32_t v)
{
    char t[9];
    for (int i = 0; i < 8; i++) t[i] = hx[(v >> (28 - i * 4)) & 0xF];
    t[8] = 0;
    sappend(d, max, t);
}

static int hexval(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void set_msg(const char *s) { scopy(msg, s, sizeof msg); }

/* ---------- навигация ---------- */
static void ensure_vis(void)
{
    uint32_t row  = cur / 16u;
    uint32_t trow = top / 16u;
    if (row < trow) top = row * 16u;
    if (row >= trow + ROWS) top = (row - ROWS + 1u) * 16u;
}

static void clamp_cur(void)
{
    if (!size) { cur = 0; return; }
    if (cur >= size) cur = size - 1u;
}

static void move_off(int delta)
{
    if (!size) return;
    int32_t n = (int32_t)cur + delta;
    if (n < 0) n = 0;
    if (n >= (int32_t)size) n = (int32_t)size - 1;
    cur = (uint32_t)n;
    nibble = 0;
}

/* ---------- правка ---------- */
static void put_nibble(int v)
{
    if (cur >= size) return;
    uint8_t b = data[cur];
    if (nibble == 0) b = (uint8_t)((v << 4) | (b & 0x0Fu));
    else             b = (uint8_t)((b & 0xF0u) | v);
    data[cur] = b;
    modified = 1;
    if (nibble == 0) nibble = 1;
    else { nibble = 0; if (cur + 1 < size) cur++; }
    set_msg("");
}

static void put_ascii(int c)
{
    if (cur >= size) return;
    data[cur] = (uint8_t)c;
    modified = 1;
    if (cur + 1 < size) cur++;
    set_msg("");
}

/* ---------- отрисовка ---------- */
static void bar(uint32_t y, const char *text, uint8_t fg, uint8_t bg)
{
    char line[SCREEN_W + 1];
    for (int i = 0; i < SCREEN_W; i++) line[i] = ' ';
    line[SCREEN_W] = 0;
    uint32_t n = slen(text);
    if (n > SCREEN_W) n = SCREEN_W;
    for (uint32_t i = 0; i < n; i++) line[i] = text[i];
    api->scr_color(fg, bg);
    api->scr_goto(0, y);
    api->scr_puts(line);
}

static void draw_header(void)
{
    char t[160];
    t[0] = 0;
    sappend(t, sizeof t, "KerHex  ");
    sappend(t, sizeof t, path);
    sappend(t, sizeof t, "  ");
    append_u32(t, sizeof t, size);
    sappend(t, sizeof t, " bytes");
    if (modified) sappend(t, sizeof t, " *");
    bar(0, t, COL_BLACK, COL_LGREY);
}

static void draw_row(int r)
{
    uint32_t off = top + (uint32_t)r * 16u;
    char line[SCREEN_W + 1];
    for (int i = 0; i < SCREEN_W; i++) line[i] = ' ';
    line[SCREEN_W] = 0;

    if (off >= size) {
        api->scr_color(COL_LGREY, COL_BLUE);
        api->scr_goto(0, (uint32_t)(ROW_TOP + r));
        api->scr_puts(line);
        return;
    }

    for (int i = 0; i < 8; i++)
        line[i] = hx[(off >> (28 - i * 4)) & 0xF];

    for (int i = 0; i < 16; i++) {
        uint32_t p = off + (uint32_t)i;
        int hxpos = HEX_X + i * 3;
        int aspos = ASC_X + i;
        if (p < size) {
            uint8_t b = data[p];
            line[hxpos]     = hx[b >> 4];
            line[hxpos + 1] = hx[b & 0xF];
            line[aspos] = (b >= 32 && b < 127) ? (char)b : '.';
        } else {
            line[hxpos] = ' ';
            line[hxpos + 1] = ' ';
            line[aspos] = ' ';
        }
    }

    api->scr_color(COL_LGREY, COL_BLUE);
    api->scr_goto(0, (uint32_t)(ROW_TOP + r));
    api->scr_puts(line);

    /* подсветка курсора */
    if (cur >= off && cur < off + 16u && cur < size) {
        int i = (int)(cur - off);
        api->scr_color(COL_BLACK, COL_LCYAN);
        if (pane == 0) {
            char two[3];
            uint8_t b = data[cur];
            two[0] = hx[b >> 4];
            two[1] = hx[b & 0xF];
            two[2] = 0;
            api->scr_goto((uint32_t)(HEX_X + i * 3), (uint32_t)(ROW_TOP + r));
            api->scr_puts(two);
        } else {
            char one[2];
            uint8_t b = data[cur];
            one[0] = (b >= 32 && b < 127) ? (char)b : '.';
            one[1] = 0;
            api->scr_goto((uint32_t)(ASC_X + i), (uint32_t)(ROW_TOP + r));
            api->scr_puts(one);
        }
    }
}

static void draw_status(void)
{
    char t[160];
    t[0] = 0;
    if (goto_mode) {
        sappend(t, sizeof t, "Goto offset (hex): ");
        sappend(t, sizeof t, goto_buf);
        sappend(t, sizeof t, "_");
    } else if (msg[0]) {
        sappend(t, sizeof t, msg);
    } else {
        sappend(t, sizeof t, "Off ");
        append_hex32(t, sizeof t, cur);
        if (cur < size) {
            sappend(t, sizeof t, "  Val ");
            char v[3];
            v[0] = hx[data[cur] >> 4];
            v[1] = hx[data[cur] & 0xF];
            v[2] = 0;
            sappend(t, sizeof t, v);
            append_u32(t, sizeof t, 0);   /* выравнивание не нужно */
        }
        sappend(t, sizeof t, pane ? "  [ASCII]" : "  [HEX]");
    }
    bar(STATUS_ROW, t, COL_BLACK, COL_LGREY);
}

static void draw_help(void)
{
    bar(HELP_ROW,
        "^S save  ^G goto  Tab pane  ^Q quit   arrows/PgUp/PgDn move",
        COL_BLACK, COL_LGREY);
}

static int cursor_x(void)
{
    int i = (int)(cur % 16u);
    return pane ? (ASC_X + i) : (HEX_X + i * 3 + nibble);
}

static int cursor_y(void)
{
    return ROW_TOP + (int)(cur / 16u - top / 16u);
}

static void draw_mouse(void)
{
    if (mouse_cx < 0 || mouse_cy < ROW_TOP || mouse_cy >= ROW_TOP + ROWS)
        return;
    int r = mouse_cy - ROW_TOP;
    uint32_t off = top + (uint32_t)r * 16u;
    if (off >= size) return;

    int i = -1;
    if (mouse_cx >= HEX_X && mouse_cx < HEX_X + 48 &&
        (mouse_cx - HEX_X) % 3 != 2)
        i = (mouse_cx - HEX_X) / 3;
    else if (mouse_cx >= ASC_X && mouse_cx < ASC_X + 16)
        i = mouse_cx - ASC_X;
    if (i < 0 || off + (uint32_t)i >= size) return;
    if ((uint32_t)cursor_x() == (uint32_t)mouse_cx &&
        cursor_y() == mouse_cy) return;

    uint8_t b = data[off + (uint32_t)i];
    api->scr_color(COL_WHITE, COL_BLACK);
    if (mouse_cx >= ASC_X) {
        char one[2];
        one[0] = (b >= 32 && b < 127) ? (char)b : '.';
        one[1] = 0;
        api->scr_goto((uint32_t)(ASC_X + i), (uint32_t)mouse_cy);
        api->scr_puts(one);
    } else {
        int hp = HEX_X + i * 3;
        char two[3];
        two[0] = hx[b >> 4];
        two[1] = hx[b & 0xF];
        two[2] = 0;
        api->scr_goto((uint32_t)hp, (uint32_t)mouse_cy);
        api->scr_puts(two);
    }
}

static void draw(void)
{
    ensure_vis();
    api->scr_cursor(0);
    draw_header();
    for (int r = 0; r < ROWS; r++) draw_row(r);
    draw_status();
    draw_help();
    draw_mouse();
    api->scr_color(COL_LGREY, COL_BLUE);
    api->scr_goto((uint32_t)cursor_x(), (uint32_t)cursor_y());
    api->scr_cursor(1);
}

/* ---------- файл ---------- */
static int load_file(void)
{
    uint32_t sz = 0;
    if (!api->fs_filesize || api->fs_filesize(path, &sz)) {
        api->printf("hexed: cannot stat %s\n", path);
        return -1;
    }
    if (sz > MAX_SIZE) {
        api->printf("hexed: file too large (%u bytes, max %u)\n", sz, MAX_SIZE);
        return -1;
    }
    data = api->alloc(sz ? sz : 1u);
    if (!data) { api->printf("hexed: out of memory\n"); return -1; }
    size = sz;
    if (sz) {
        uint32_t got = 0;
        if (api->fs_read(path, data, sz, &got)) {
            api->printf("hexed: cannot read %s\n", path);
            api->free(data);
            data = 0;
            return -1;
        }
        size = got;
    }
    return 0;
}

static void save_file(void)
{
    if (!modified) { set_msg("No changes"); return; }
    if (!api->fs_write_file) { set_msg("Save unsupported"); return; }
    if (api->fs_write_file(path, data, size) == 0) {
        modified = 0;
        quit_arm = 0;
        set_msg("Saved");
    } else {
        set_msg("Save failed");
    }
}

/* ---------- клавиатура ---------- */
static int handle_key(int k)
{
    if (goto_mode) {
        if (k == KEY_ESC) { goto_mode = 0; set_msg(""); return 0; }
        if (k == '\b') { if (goto_len) goto_buf[--goto_len] = 0; return 0; }
        if (k == '\n' || k == '\r') {
            uint32_t v = 0;
            for (int i = 0; i < goto_len; i++) {
                int d = hexval(goto_buf[i]);
                if (d < 0) break;
                v = (v << 4) | (uint32_t)d;
            }
            cur = v;
            clamp_cur();
            nibble = 0;
            goto_mode = 0;
            set_msg("");
            return 0;
        }
        if (hexval(k) >= 0 && goto_len < 8) {
            goto_buf[goto_len++] = (char)k;
            goto_buf[goto_len] = 0;
        }
        return 0;
    }

    if (k != CTRL_Q) quit_arm = 0;

    if (k == CTRL_Q) {
        if (modified && !quit_arm) {
            quit_arm = 1;
            set_msg("Unsaved! Ctrl+Q again to discard");
            return 0;
        }
        return 1;
    }
    if (k == CTRL_S) { save_file(); return 0; }
    if (k == CTRL_G) {
        goto_mode = 1;
        goto_len = 0;
        goto_buf[0] = 0;
        return 0;
    }
    if (k == '\t') { pane ^= 1; nibble = 0; set_msg(""); return 0; }

    if (k == KEY_LEFT)  { move_off(-1);  return 0; }
    if (k == KEY_RIGHT) { move_off(1);   return 0; }
    if (k == KEY_UP)    { move_off(-16); return 0; }
    if (k == KEY_DOWN)  { move_off(16);  return 0; }
    if (k == KEY_PGUP)  { move_off(-(int)(ROWS * 16)); return 0; }
    if (k == KEY_PGDN)  { move_off((int)(ROWS * 16));  return 0; }
    if (k == KEY_HOME)  { cur = (cur / 16u) * 16u; nibble = 0; return 0; }
    if (k == KEY_END)   { cur = (cur / 16u) * 16u + 15u; clamp_cur(); nibble = 0; return 0; }

    if (pane == 0) {
        int v = hexval(k);
        if (v >= 0) put_nibble(v);
    } else {
        if (k >= 32 && k <= 126) put_ascii(k);
    }
    return 0;
}

/* ---------- мышь ---------- */
static void on_click(int cx, int cy)
{
    if (cy < ROW_TOP || cy >= ROW_TOP + ROWS) return;
    uint32_t off = top + (uint32_t)(cy - ROW_TOP) * 16u;
    if (off >= size) return;

    int i = -1, nib = 0, p = pane;
    if (cx >= HEX_X && cx < HEX_X + 48) {
        int d = cx - HEX_X;
        if (d % 3 == 2) return;
        i = d / 3;
        nib = (d % 3 == 1);
        p = 0;
    } else if (cx >= ASC_X && cx < ASC_X + 16) {
        i = cx - ASC_X;
        p = 1;
    }
    if (i < 0) return;
    if (off + (uint32_t)i >= size) return;

    cur = off + (uint32_t)i;
    nibble = nib;
    pane = p;
    set_msg("");
}

/* ---------- вход ---------- */
PROGRAM_ENTRY void prog_main(kapi_t *a)
{
    api = a;
    if (!api) return;

    if (api->version < 3 || !api->scr_goto || !api->scr_color ||
        !api->scr_puts || !api->fs_read || !api->alloc || !api->poll_key) {
        if (api->printf) api->printf("hexed: requires API v3+\n");
        return;
    }

    if (!api->arg || !api->arg[0]) {
        api->printf("usage: hexed <file>\n");
        return;
    }
    scopy(path, api->arg, sizeof path);

    if (load_file()) return;

    if (api->mouse_state) {
        int32_t mx, my; uint32_t mb;
        api->mouse_state(&mx, &my, &mb);
        mouse_cx = (int)(mx / 8);
        mouse_cy = (int)(my / 16);
        prev_btn = mb;
    }

    set_msg("");
    api->scr_clear();
    draw();

    for (;;) {
        int changed = 0;
        int k = api->poll_key();
        if (k >= 0) {
            if (handle_key(k)) break;
            changed = 1;
        }

        if (api->mouse_poll) {
            int32_t mx, my; uint32_t mb;
            if (api->mouse_poll(&mx, &my, &mb)) {
                int nx = (int)(mx / 8), ny = (int)(my / 16);
                if (nx < 0) nx = 0;
                if (nx >= SCREEN_W) nx = SCREEN_W - 1;
                if (ny < 0) ny = 0;
                if (ny > HELP_ROW) ny = HELP_ROW;
                mouse_cx = nx;
                mouse_cy = ny;
                if ((mb & 1u) && !(prev_btn & 1u)) {
                    on_click(nx, ny);
                }
                prev_btn = mb;
                changed = 1;
            }
        }

        if (changed) draw();
        if (api->idle) api->idle();
    }

    api->free(data);
    api->scr_color(COL_LGREY, COL_BLACK);
    api->scr_clear();
    api->scr_goto(0, 0);
}