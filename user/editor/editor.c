#include <stddef.h>
#include <stdint.h>
#include <kernel/kapi.h>
#include <kernel/colors.h>
#include <kernel/keys.h>

#define SCREEN_W    80
#define TEXT_TOP    1
#define TEXT_ROWS   23
#define BOTTOM_ROW  24

#define MAX_LINES   1024
#define MAX_COLS    128
#define LOAD_MAX    32768

#define CTRL_Q      0x11
#define CTRL_S      0x13

#define BTN_W       6
#define BTN_SAVE_X  60
#define BTN_QUIT_X  70

static char top_text[SCREEN_W + 1];
static char bot_text[SCREEN_W + 1];

static int mouse_cx = -1;
static int mouse_cy = -1;
static uint32_t prev_btn;

static kapi_t *api;

static char lines[MAX_LINES][MAX_COLS];
static uint32_t nlines;

static uint32_t cur_row;
static uint32_t cur_col;
static uint32_t top_row;
static uint32_t left_col;

static char filename[64];
static char msg[80];
static int modified;

static char loadbuf[LOAD_MAX];

/* ---------- маленькие строковые функции ---------- */

static uint32_t str_len(const char *s)
{
    uint32_t n = 0;

    if (!s)
        return 0;

    while (s[n])
        n++;

    return n;
}

static void str_copy(char *dst, const char *src, uint32_t max)
{
    if (!dst || max == 0)
        return;

    if (!src) {
        dst[0] = 0;
        return;
    }

    uint32_t i = 0;

    while (i + 1 < max && src[i]) {
        dst[i] = src[i];
        i++;
    }

    dst[i] = 0;
}

static void mem_move(void *dst, const void *src, uint32_t n)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;

    if (!d || !s || n == 0)
        return;

    if (d < s) {
        for (uint32_t i = 0; i < n; i++)
            d[i] = s[i];
    } else if (d > s) {
        for (uint32_t i = n; i > 0; i--)
            d[i - 1] = s[i - 1];
    }
}

static void append_str(char *dst, uint32_t max, const char *src)
{
    if (!dst || max == 0)
        return;

    uint32_t len = str_len(dst);

    if (len + 1 >= max)
        return;

    str_copy(dst + len, src, max - len);
}

static void append_u32(char *dst, uint32_t max, uint32_t v)
{
    char tmp[12];
    int i = 0;

    if (v == 0)
        tmp[i++] = '0';

    while (v) {
        tmp[i++] = (char)('0' + (v % 10));
        v /= 10;
    }

    while (i > 0) {
        char ch[2];
        ch[0] = tmp[--i];
        ch[1] = 0;
        append_str(dst, max, ch);
    }
}

static void set_msg(const char *s)
{
    str_copy(msg, s, sizeof(msg));
}

/* ---------- вспомогательные функции буфера ---------- */

static uint32_t line_len(uint32_t row)
{
    if (row >= nlines)
        return 0;

    return str_len(lines[row]);
}

static void new_file(void)
{
    nlines = 1;
    lines[0][0] = 0;

    cur_row = 0;
    cur_col = 0;
    top_row = 0;
    left_col = 0;

    modified = 0;
}

static void delete_line(uint32_t row)
{
    if (nlines == 0)
        return;

    for (uint32_t i = row; i + 1 < nlines; i++)
        mem_move(lines[i], lines[i + 1], MAX_COLS);

    nlines--;

    if (nlines == 0) {
        nlines = 1;
        lines[0][0] = 0;
    }
}

static void ensure_visible(void)
{
    if (cur_row < top_row)
        top_row = cur_row;

    if (cur_row >= top_row + TEXT_ROWS)
        top_row = cur_row - TEXT_ROWS + 1;

    if (cur_col < left_col)
        left_col = cur_col;

    if (cur_col >= left_col + SCREEN_W)
        left_col = cur_col - SCREEN_W + 1;
}

/* ---------- операции редактирования ---------- */

static void insert_char(char c)
{
    if (nlines == 0)
        return;

    uint32_t len = line_len(cur_row);

    if (cur_col > len)
        cur_col = len;

    if (len >= MAX_COLS - 1) {
        set_msg("Line too long");
        return;
    }

    char *s = lines[cur_row];

    for (uint32_t i = len; i > cur_col; i--)
        s[i] = s[i - 1];

    s[cur_col] = c;
    s[len + 1] = 0;

    cur_col++;
    modified = 1;
    set_msg("");
}

static void backspace(void)
{
    if (cur_col > 0) {
        uint32_t len = line_len(cur_row);
        char *s = lines[cur_row];

        for (uint32_t i = cur_col - 1; i + 1 < len; i++)
            s[i] = s[i + 1];

        if (len > 0)
            s[len - 1] = 0;

        cur_col--;
        modified = 1;
    } else if (cur_row > 0) {
        uint32_t prev_len = line_len(cur_row - 1);
        uint32_t cur_len = line_len(cur_row);

        if (prev_len + cur_len >= MAX_COLS) {
            set_msg("Cannot join lines");
            return;
        }

        mem_move(lines[cur_row - 1] + prev_len,
                 lines[cur_row],
                 cur_len + 1);

        delete_line(cur_row);

        cur_row--;
        cur_col = prev_len;
        modified = 1;
    }

    set_msg("");
}

static void delete_key(void)
{
    uint32_t len = line_len(cur_row);

    if (cur_col < len) {
        char *s = lines[cur_row];

        for (uint32_t i = cur_col; i + 1 < len; i++)
            s[i] = s[i + 1];

        if (len > 0)
            s[len - 1] = 0;

        modified = 1;
    } else if (cur_row + 1 < nlines) {
        uint32_t next_len = line_len(cur_row + 1);

        if (len + next_len >= MAX_COLS) {
            set_msg("Cannot join lines");
            return;
        }

        mem_move(lines[cur_row] + len,
                 lines[cur_row + 1],
                 next_len + 1);

        delete_line(cur_row + 1);
        modified = 1;
    }

    set_msg("");
}

static void press_enter(void)
{
    if (nlines >= MAX_LINES) {
        set_msg("Too many lines");
        return;
    }

    uint32_t len = line_len(cur_row);

    if (cur_col > len)
        cur_col = len;

    uint32_t tail_len = len - cur_col;

    for (uint32_t i = nlines; i > cur_row + 1; i--)
        mem_move(lines[i], lines[i - 1], MAX_COLS);

    nlines++;

    mem_move(lines[cur_row + 1],
             lines[cur_row] + cur_col,
             tail_len);

    lines[cur_row + 1][tail_len] = 0;
    lines[cur_row][cur_col] = 0;

    cur_row++;
    cur_col = 0;

    modified = 1;
    set_msg("");
}

/* ---------- навигация ---------- */

static void move_left(void)
{
    if (cur_col > 0) {
        cur_col--;
    } else if (cur_row > 0) {
        cur_row--;
        cur_col = line_len(cur_row);
    }

    set_msg("");
}

static void move_right(void)
{
    uint32_t len = line_len(cur_row);

    if (cur_col < len) {
        cur_col++;
    } else if (cur_row + 1 < nlines) {
        cur_row++;
        cur_col = 0;
    }

    set_msg("");
}

static void move_up(void)
{
    if (cur_row > 0) {
        cur_row--;

        uint32_t len = line_len(cur_row);
        if (cur_col > len)
            cur_col = len;
    }

    set_msg("");
}

static void move_down(void)
{
    if (cur_row + 1 < nlines) {
        cur_row++;

        uint32_t len = line_len(cur_row);
        if (cur_col > len)
            cur_col = len;
    }

    set_msg("");
}

static void move_home(void)
{
    cur_col = 0;
    set_msg("");
}

static void move_end(void)
{
    cur_col = line_len(cur_row);
    set_msg("");
}

static void page_up(void)
{
    if (cur_row >= TEXT_ROWS - 1)
        cur_row -= TEXT_ROWS - 1;
    else
        cur_row = 0;

    uint32_t len = line_len(cur_row);
    if (cur_col > len)
        cur_col = len;

    set_msg("");
}

static void page_down(void)
{
    if (cur_row + TEXT_ROWS - 1 < nlines)
        cur_row += TEXT_ROWS - 1;
    else
        cur_row = nlines - 1;

    uint32_t len = line_len(cur_row);
    if (cur_col > len)
        cur_col = len;

    set_msg("");
}

/* ---------- отрисовка ---------- */

static void fill_bar(uint32_t y, const char *text,
                     uint8_t fg, uint8_t bg)
{
    char buf[SCREEN_W + 1];

    for (uint32_t i = 0; i < SCREEN_W; i++)
        buf[i] = ' ';

    buf[SCREEN_W] = 0;

    uint32_t len = str_len(text);
    if (len > SCREEN_W)
        len = SCREEN_W;

    mem_move(buf, text, len);

    if (y == 0)
        mem_move(top_text, buf, SCREEN_W + 1);

    if (y == BOTTOM_ROW)
        mem_move(bot_text, buf, SCREEN_W + 1);

    api->scr_color(fg, bg);
    api->scr_goto(0, y);
    api->scr_puts(buf);
}

static void draw_top(void)
{
    char buf[96];
    buf[0] = 0;

    append_str(buf, sizeof(buf), "KerEdit - ");
    append_str(buf, sizeof(buf), filename);

    if (modified)
        append_str(buf, sizeof(buf), " *");

    api->scr_color(COL_BLACK, COL_LGREY);

    api->scr_goto(BTN_SAVE_X, 0);
    api->scr_puts("[Save]");

    api->scr_goto(BTN_QUIT_X, 0);
    api->scr_puts("[Quit]");

    mem_move(top_text + BTN_SAVE_X, "[Save]", BTN_W);
    mem_move(top_text + BTN_QUIT_X, "[Quit]", BTN_W);
}

static void draw_bottom(void)
{
    char buf[96];
    buf[0] = 0;

    if (msg[0]) {
        append_str(buf, sizeof(buf), msg);
    } else {
        append_str(buf, sizeof(buf), "Ln ");
        append_u32(buf, sizeof(buf), cur_row + 1);
        append_str(buf, sizeof(buf), "  Col ");
        append_u32(buf, sizeof(buf), cur_col + 1);
        append_str(buf, sizeof(buf), "   ^S save  ^Q quit");
    }

    fill_bar(BOTTOM_ROW, buf, COL_BLACK, COL_LGREY);
}

static char cell_char(uint32_t x, uint32_t y)
{
    if (x >= SCREEN_W)
        return ' ';

    if (y == 0)
        return top_text[x];

    if (y == BOTTOM_ROW)
        return bot_text[x];

    if (y < TEXT_TOP || y >= TEXT_TOP + TEXT_ROWS)
        return ' ';

    uint32_t row = top_row + (y - TEXT_TOP);

    if (row >= nlines)
        return ' ';

    uint32_t col = left_col + x;
    uint32_t len = line_len(row);

    return (col < len) ? lines[row][col] : ' ';
}

static void draw_mouse(void)
{
    if (mouse_cx < 0 || mouse_cy < 0)
        return;

    if (mouse_cx >= SCREEN_W || mouse_cy > BOTTOM_ROW)
        return;

    char c = cell_char((uint32_t)mouse_cx, (uint32_t)mouse_cy);

    if (!c)
        c = ' ';

    uint8_t fg, bg;

    if (mouse_cy == 0 || mouse_cy == BOTTOM_ROW) {
        fg = COL_WHITE;
        bg = COL_BLACK;
    } else {
        fg = COL_BLACK;
        bg = COL_LCYAN;
    }

    api->scr_color(fg, bg);
    api->scr_goto((uint32_t)mouse_cx, (uint32_t)mouse_cy);
    api->scr_putc(c);
}

static void draw_text(void)
{
    api->scr_color(COL_LGREY, COL_BLUE);

    for (uint32_t r = 0; r < TEXT_ROWS; r++) {
        uint32_t row = top_row + r;

        api->scr_goto(0, TEXT_TOP + r);

        if (row < nlines) {
            uint32_t len = line_len(row);

            for (uint32_t c = 0; c < SCREEN_W; c++) {
                uint32_t idx = left_col + c;

                if (idx < len)
                    api->scr_putc(lines[row][idx]);
                else
                    api->scr_putc(' ');
            }
        } else {
            for (uint32_t c = 0; c < SCREEN_W; c++)
                api->scr_putc(' ');
        }
    }
}

static void draw(void)
{
    ensure_visible();

    api->scr_cursor(0);

    draw_top();
    draw_text();
    draw_bottom();
    draw_mouse();

    api->scr_color(COL_LGREY, COL_BLUE);
    api->scr_goto(cur_col - left_col,
                  TEXT_TOP + (cur_row - top_row));
    api->scr_cursor(1);
}

/* ---------- файл ---------- */

static void load_file(void)
{
    uint32_t len = 0;

    if (api->fs_read(filename, loadbuf, LOAD_MAX - 1, &len) != 0) {
        set_msg("New file");
        return;
    }

    loadbuf[len] = 0;

    new_file();

    uint32_t pos = 0;
    uint32_t col = 0;

    while (pos < len && nlines < MAX_LINES) {
        char c = loadbuf[pos++];

        if (c == '\r')
            continue;

        if (c == '\n') {
            if (nlines < MAX_LINES) {
                nlines++;
                lines[nlines - 1][0] = 0;
                col = 0;
            }
            continue;
        }

        if (c == '\t')
            c = ' ';

        if ((unsigned char)c < 32)
            c = ' ';

        if (col >= MAX_COLS - 1) {
            if (nlines >= MAX_LINES)
                break;

            nlines++;
            lines[nlines - 1][0] = 0;
            col = 0;
        }

        lines[nlines - 1][col++] = c;
        lines[nlines - 1][col] = 0;
    }

    modified = 0;
    set_msg("Loaded");
}

static int save_file(void)
{
    if (!api->fs_write_file) {
        set_msg("Save unsupported");
        return -1;
    }

    uint32_t off = 0;

    for (uint32_t r = 0; r < nlines; r++) {
        uint32_t len = line_len(r);

        if (off + len + 1 > LOAD_MAX) {
            set_msg("File too large to save");
            return -1;
        }

        mem_move(loadbuf + off, lines[r], len);
        off += len;
        loadbuf[off++] = '\n';
    }

    if (api->fs_write_file(filename, loadbuf, off) == 0) {
        modified = 0;
        set_msg("Saved");
        return 0;
    }

    set_msg("Save failed: read-only FS");
    return -1;
}

/* ---------- вход ---------- */
PROGRAM_ENTRY void prog_main(kapi_t *a)
{
    api = a;

    if (!api)
        return;

    if (api->version < 3 ||
        !api->scr_clear ||
        !api->scr_goto ||
        !api->scr_color ||
        !api->scr_putc ||
        !api->scr_puts ||
        !api->getc ||
        !api->fs_read) {
        return;
    }

    if (api->arg && api->arg[0])
        str_copy(filename, api->arg, sizeof(filename));
    else
        str_copy(filename, "/untitled.txt", sizeof(filename));

    new_file();
    load_file();

    if (api->mouse_state) {
        int32_t mx, my;
        uint32_t mb;

        api->mouse_state(&mx, &my, &mb);

        mouse_cx = (int)(mx / 8);
        mouse_cy = (int)(my / 16);

        if (mouse_cx < 0) mouse_cx = 0;
        if (mouse_cx >= SCREEN_W) mouse_cx = SCREEN_W - 1;
        if (mouse_cy < 0) mouse_cy = 0;
        if (mouse_cy > BOTTOM_ROW) mouse_cy = BOTTOM_ROW;

        prev_btn = mb;
    }

    draw();

    for (;;) {
        int changed = 0;

        int k = api->poll_key ? api->poll_key() : api->getc();

        if (k >= 0) {
            changed = 1;

            if (k == CTRL_Q)
                break;

            if (k == CTRL_S) {
                save_file();
            } else if (k == KEY_LEFT) {
                move_left();
            } else if (k == KEY_RIGHT) {
                move_right();
            } else if (k == KEY_UP) {
                move_up();
            } else if (k == KEY_DOWN) {
                move_down();
            } else if (k == KEY_HOME) {
                move_home();
            } else if (k == KEY_END) {
                move_end();
            } else if (k == KEY_PGUP) {
                page_up();
            } else if (k == KEY_PGDN) {
                page_down();
            } else if (k == '\b') {
                backspace();
            } else if (k == KEY_DELETE) {
                delete_key();
            } else if (k == '\n' || k == '\r') {
                press_enter();
            } else if (k >= 32 && k <= 126) {
                insert_char((char)k);
            } else {
                set_msg("");
            }
        }

        if (api->mouse_poll) {
            int32_t mx, my;
            uint32_t mb;

            if (api->mouse_poll(&mx, &my, &mb)) {
                changed = 1;

                int ncx = (int)(mx / 8);
                int ncy = (int)(my / 16);

                if (ncx < 0) ncx = 0;
                if (ncx >= SCREEN_W) ncx = SCREEN_W - 1;
                if (ncy < 0) ncy = 0;
                if (ncy > BOTTOM_ROW) ncy = BOTTOM_ROW;

                mouse_cx = ncx;
                mouse_cy = ncy;

                int click = (mb & 1) && !(prev_btn & 1);
                prev_btn = mb;

                if (click) {
                    if (ncy == 0 &&
                        ncx >= BTN_SAVE_X && ncx < BTN_SAVE_X + BTN_W) {
                        save_file();
                    } else if (ncy == 0 &&
                               ncx >= BTN_QUIT_X && ncx < BTN_QUIT_X + BTN_W) {
                        break;
                    } else if (ncy >= TEXT_TOP && ncy < TEXT_TOP + TEXT_ROWS) {
                        uint32_t row = top_row + (uint32_t)(ncy - TEXT_TOP);

                        if (row < nlines) {
                            cur_row = row;

                            uint32_t col = left_col + (uint32_t)ncx;
                            uint32_t len = line_len(row);

                            cur_col = (col > len) ? len : col;
                            set_msg("");
                        }
                    }
                }
            }
        }

        if (changed)
            draw();
        else
            __asm__ volatile ("sti; hlt");
    }

    api->scr_color(COL_LGREY, COL_BLACK);
    api->scr_clear();
    api->scr_goto(0, 0);
}