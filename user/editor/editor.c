#include <stddef.h>
#include <stdint.h>
#include <kernel/kapi.h>
#include <kernel/colors.h>
#include <kernel/keys.h>

#define SCREEN_W    80
#define TEXT_TOP    1
#define TEXT_ROWS   22
#define HELP_ROW    23
#define BOTTOM_ROW  24
#define MAX_LINES   1024
#define MAX_COLS    128
#define LOAD_MAX    32768
#define UNDO_MAX    4
#define DLG_W       62
#define DLG_H       8

#define CTRL_A 0x01
#define CTRL_B 0x02
#define CTRL_C 0x03
#define CTRL_F 0x06
#define CTRL_G 0x07
#define CTRL_N 0x0E
#define CTRL_O 0x0F
#define CTRL_R 0x12
#define CTRL_S 0x13
#define CTRL_V 0x16
#define CTRL_X 0x18
#define CTRL_Z 0x1A
#define CTRL_Q 0x11

static kapi_t *api;
static char lines[MAX_LINES][MAX_COLS];
static uint32_t nlines;
static uint32_t cur_row, cur_col;
static uint32_t top_row, left_col;
static char filename[128];
static char msg[80];
static int modified;
static char loadbuf[LOAD_MAX];

/* выделение */
static int sel_on;
static uint32_t mk_row, mk_col;

/* буфер обмена */
static char clip[16384];
static uint32_t clip_len;

/* undo */
static char *undo_buf[UNDO_MAX];
static uint32_t undo_nl[UNDO_MAX];
static uint32_t undo_row[UNDO_MAX], undo_col[UNDO_MAX];
static int undo_n;

/* поиск */
static char needle[64];
static char repl[64];

static int mouse_cx = -1, mouse_cy = -1;
static uint32_t prev_btn;
static int dragging;

/* ---------- строки ---------- */
static uint32_t str_len(const char *s)
{ uint32_t n = 0; if (!s) return 0; while (s[n]) n++; return n; }

static void str_copy(char *d, const char *s, uint32_t max)
{
    uint32_t i = 0;
    if (!max) return;
    if (!s) { d[0] = 0; return; }
    while (i + 1 < max && s[i]) { d[i] = s[i]; i++; }
    d[i] = 0;
}

static void append_str(char *d, uint32_t max, const char *s)
{ uint32_t n = str_len(d); if (n + 1 < max) str_copy(d + n, s, max - n); }

static void append_u32(char *d, uint32_t max, uint32_t v)
{
    char t[12]; int n = 0;
    if (!v) t[n++] = '0';
    while (v) { t[n++] = (char)('0' + v % 10); v /= 10; }
    while (n) { char c[2]; c[0] = t[--n]; c[1] = 0; append_str(d, max, c); }
}

static void mem_move(void *d, const void *s, uint32_t n)
{
    unsigned char *a = d; const unsigned char *b = s;
    if (!n) return;
    if (a < b) { for (uint32_t i = 0; i < n; i++) a[i] = b[i]; }
    else { for (uint32_t i = n; i > 0; i--) a[i - 1] = b[i - 1]; }
}

static void set_msg(const char *s) { str_copy(msg, s, sizeof msg); }

/* ---------- буфер ---------- */
static uint32_t line_len(uint32_t r)
{ return r < nlines ? str_len(lines[r]) : 0; }

static void new_file(void)
{
    nlines = 1;
    lines[0][0] = 0;
    cur_row = cur_col = 0;
    top_row = left_col = 0;
    modified = 0;
    sel_on = 0;
}

static void delete_line(uint32_t r)
{
    if (!nlines) return;
    for (uint32_t i = r; i + 1 < nlines; i++)
        mem_move(lines[i], lines[i + 1], MAX_COLS);
    nlines--;
    if (!nlines) { nlines = 1; lines[0][0] = 0; }
}

/* ---------- undo ---------- */
static void push_undo(void)
{
    if (undo_n >= UNDO_MAX) {
        api->free(undo_buf[0]);
        for (int i = 1; i < undo_n; i++) {
            undo_buf[i - 1] = undo_buf[i];
            undo_nl[i - 1] = undo_nl[i];
            undo_row[i - 1] = undo_row[i];
            undo_col[i - 1] = undo_col[i];
        }
        undo_n--;
    }
    if (!undo_buf[undo_n]) {
        undo_buf[undo_n] = api->alloc(MAX_LINES * MAX_COLS);
        if (!undo_buf[undo_n]) return;
    }
    mem_move(undo_buf[undo_n], lines, MAX_LINES * MAX_COLS);
    undo_nl[undo_n] = nlines;
    undo_row[undo_n] = cur_row;
    undo_col[undo_n] = cur_col;
    undo_n++;
}

static void do_undo(void)
{
    if (!undo_n) { set_msg("Nothing to undo"); return; }
    undo_n--;
    mem_move(lines, undo_buf[undo_n], MAX_LINES * MAX_COLS);
    nlines = undo_nl[undo_n];
    cur_row = undo_row[undo_n];
    cur_col = undo_col[undo_n];
    sel_on = 0;
    modified = 1;
    set_msg("Undo");
}

/* ---------- выделение ---------- */
static void sel_range(uint32_t *r1, uint32_t *c1, uint32_t *r2, uint32_t *c2)
{
    uint32_t ar = mk_row, ac = mk_col, br = cur_row, bc = cur_col;
    if (ar > br || (ar == br && ac > bc)) {
        uint32_t t;
        t = ar; ar = br; br = t;
        t = ac; ac = bc; bc = t;
    }
    *r1 = ar; *c1 = ac; *r2 = br; *c2 = bc;
}

static int in_sel(uint32_t r, uint32_t c)
{
    if (!sel_on) return 0;
    uint32_t r1, c1, r2, c2;
    sel_range(&r1, &c1, &r2, &c2);
    if (r < r1 || r > r2) return 0;
    if (r == r1 && c < c1) return 0;
    if (r == r2 && c >= c2) return 0;
    return 1;
}

static void clear_sel(void) { sel_on = 0; }

static void select_all(void)
{
    mk_row = 0; mk_col = 0;
    cur_row = nlines - 1;
    cur_col = line_len(cur_row);
    sel_on = 1;
}

/* ---------- правка ---------- */
static void insert_char(char c)
{
    uint32_t len = line_len(cur_row);
    if (cur_col > len) cur_col = len;
    if (len >= MAX_COLS - 1) { set_msg("Line too long"); return; }
    char *s = lines[cur_row];
    for (uint32_t i = len; i > cur_col; i--) s[i] = s[i - 1];
    s[cur_col] = c;
    s[len + 1] = 0;
    cur_col++;
    modified = 1;
}

static void press_enter(void)
{
    if (nlines >= MAX_LINES) { set_msg("Too many lines"); return; }
    uint32_t len = line_len(cur_row);
    if (cur_col > len) cur_col = len;
    uint32_t tail = len - cur_col;
    for (uint32_t i = nlines; i > cur_row + 1; i--)
        mem_move(lines[i], lines[i - 1], MAX_COLS);
    nlines++;
    mem_move(lines[cur_row + 1], lines[cur_row] + cur_col, tail + 1);
    lines[cur_row][cur_col] = 0;
    cur_row++;
    cur_col = 0;
    modified = 1;
}

static void backspace(void)
{
    if (cur_col > 0) {
        uint32_t len = line_len(cur_row);
        char *s = lines[cur_row];
        for (uint32_t i = cur_col - 1; i + 1 < len; i++) s[i] = s[i + 1];
        if (len) s[len - 1] = 0;
        cur_col--;
        modified = 1;
    } else if (cur_row > 0) {
        uint32_t pl = line_len(cur_row - 1);
        uint32_t cl = line_len(cur_row);
        if (pl + cl >= MAX_COLS) { set_msg("Cannot join"); return; }
        mem_move(lines[cur_row - 1] + pl, lines[cur_row], cl + 1);
        delete_line(cur_row);
        cur_row--;
        cur_col = pl;
        modified = 1;
    }
}

static void delete_key(void)
{
    uint32_t len = line_len(cur_row);
    if (cur_col < len) {
        char *s = lines[cur_row];
        for (uint32_t i = cur_col; i + 1 < len; i++) s[i] = s[i + 1];
        s[len - 1] = 0;
        modified = 1;
    } else if (cur_row + 1 < nlines) {
        uint32_t nl = line_len(cur_row + 1);
        if (len + nl >= MAX_COLS) { set_msg("Cannot join"); return; }
        mem_move(lines[cur_row] + len, lines[cur_row + 1], nl + 1);
        delete_line(cur_row + 1);
        modified = 1;
    }
}

static void delete_range(uint32_t r1, uint32_t c1, uint32_t r2, uint32_t c2)
{
    if (r1 == r2) {
        char *s = lines[r1];
        uint32_t len = str_len(s);
        if (c2 > len) c2 = len;
        if (c1 >= c2) return;
        mem_move(s + c1, s + c2, len - c2 + 1);
    } else {
        char tail[MAX_COLS];
        uint32_t l2 = line_len(r2);
        if (c2 > l2) c2 = l2;
        str_copy(tail, lines[r2] + c2, MAX_COLS);
        uint32_t l1 = line_len(r1);
        if (c1 > l1) c1 = l1;
        lines[r1][c1] = 0;
        append_str(lines[r1], MAX_COLS, tail);
        for (uint32_t i = r2; i > r1; i--) delete_line(i);
    }
    cur_row = r1;
    cur_col = c1;
    modified = 1;
}

static void insert_text(const char *s)
{
    while (*s) {
        if (*s == '\n') press_enter();
        else if (*s != '\r') insert_char(*s);
        s++;
    }
}

static void copy_sel(int cut)
{
    if (!sel_on) { set_msg("No selection"); return; }
    uint32_t r1, c1, r2, c2;
    sel_range(&r1, &c1, &r2, &c2);
    clip_len = 0; clip[0] = 0;
    for (uint32_t r = r1; r <= r2; r++) {
        uint32_t st = (r == r1) ? c1 : 0;
        uint32_t en = (r == r2) ? c2 : line_len(r);
        if (st > en) st = en;
        for (uint32_t c = st; c < en && clip_len < sizeof(clip) - 2; c++)
            clip[clip_len++] = lines[r][c];
        if (r < r2 && clip_len < sizeof(clip) - 2)
            clip[clip_len++] = '\n';
    }
    clip[clip_len] = 0;
    if (cut) {
        push_undo();
        delete_range(r1, c1, r2, c2);
        sel_on = 0;
        set_msg("Cut");
    } else {
        set_msg("Copied");
    }
}

static void paste(void)
{
    if (!clip_len) { set_msg("Clipboard empty"); return; }
    push_undo();
    if (sel_on) {
        uint32_t r1, c1, r2, c2;
        sel_range(&r1, &c1, &r2, &c2);
        delete_range(r1, c1, r2, c2);
        sel_on = 0;
    }
    insert_text(clip);
    set_msg("Pasted");
}

/* ---------- навигация ---------- */
static void ensure_visible(void)
{
    if (cur_row < top_row) top_row = cur_row;
    if (cur_row >= top_row + TEXT_ROWS) top_row = cur_row - TEXT_ROWS + 1;
    if (cur_col < left_col) left_col = cur_col;
    if (cur_col >= left_col + SCREEN_W) left_col = cur_col - SCREEN_W + 1;
}

static void move_left(void)
{
    if (cur_col) cur_col--;
    else if (cur_row) { cur_row--; cur_col = line_len(cur_row); }
}
static void move_right(void)
{
    if (cur_col < line_len(cur_row)) cur_col++;
    else if (cur_row + 1 < nlines) { cur_row++; cur_col = 0; }
}
static void move_up(void)
{
    if (cur_row) { cur_row--; if (cur_col > line_len(cur_row)) cur_col = line_len(cur_row); }
}
static void move_down(void)
{
    if (cur_row + 1 < nlines) { cur_row++; if (cur_col > line_len(cur_row)) cur_col = line_len(cur_row); }
}

/* ---------- поиск ---------- */
static int find_from(uint32_t sr, uint32_t sc, uint32_t *or_, uint32_t *oc)
{
    uint32_t nl = str_len(needle);
    if (!nl) return 0;
    for (uint32_t r = 0; r < nlines; r++) {
        uint32_t rr = (sr + r) % nlines;
        uint32_t len = line_len(rr);
        uint32_t start = (r == 0) ? sc : 0;
        for (uint32_t c = start; c + nl <= len; c++) {
            uint32_t i = 0;
            while (i < nl && lines[rr][c + i] == needle[i]) i++;
            if (i == nl) { *or_ = rr; *oc = c; return 1; }
        }
        if (r >= nlines) break;
    }
    return 0;
}

static void do_find_next(void)
{
    if (!needle[0]) { set_msg("Empty search"); return; }
    uint32_t r, c;
    if (find_from(cur_row, cur_col + 1, &r, &c)) {
        mk_row = r; mk_col = c;
        cur_row = r; cur_col = c + str_len(needle);
        sel_on = 1;
        set_msg("Found");
    } else {
        set_msg("Not found");
    }
}

static void do_replace_one(void)
{
    if (!needle[0]) { set_msg("Empty search"); return; }
    uint32_t r, c;
    if (!find_from(cur_row, cur_col, &r, &c)) { set_msg("Not found"); return; }
    push_undo();
    uint32_t nl = str_len(needle);
    delete_range(r, c, r, c + nl);
    cur_row = r; cur_col = c;
    insert_text(repl);
    sel_on = 0;
    set_msg("Replaced");
}

/* ---------- файл ---------- */
static void load_file(void)
{
    uint32_t len = 0;
    if (api->fs_read(filename, loadbuf, LOAD_MAX - 1, &len) != 0) {
        new_file();
        set_msg("New file");
        return;
    }
    loadbuf[len] = 0;
    new_file();
    uint32_t pos = 0, col = 0;
    while (pos < len && nlines < MAX_LINES) {
        char c = loadbuf[pos++];
        if (c == '\r') continue;
        if (c == '\n') {
            nlines++;
            lines[nlines - 1][0] = 0;
            col = 0;
            continue;
        }
        if (c == '\t' || (unsigned char)c < 32) c = ' ';
        if (col >= MAX_COLS - 1) {
            nlines++;
            lines[nlines - 1][0] = 0;
            col = 0;
            if (nlines >= MAX_LINES) break;
        }
        lines[nlines - 1][col++] = c;
        lines[nlines - 1][col] = 0;
    }
    modified = 0;
    set_msg("Loaded");
}

static int save_file(void)
{
    uint32_t off = 0;
    for (uint32_t r = 0; r < nlines; r++) {
        uint32_t len = line_len(r);
        if (off + len + 1 > LOAD_MAX) { set_msg("Too large to save"); return -1; }
        mem_move(loadbuf + off, lines[r], len);
        off += len;
        loadbuf[off++] = '\n';
    }
    if (api->fs_write_file(filename, loadbuf, off) == 0) {
        modified = 0;
        set_msg("Saved");
        return 0;
    }
    set_msg("Save failed");
    return -1;
}

/* ---------- отрисовка ---------- */
static void fill_bar(uint32_t y, const char *t, uint8_t fg, uint8_t bg)
{
    char buf[SCREEN_W + 1];
    for (uint32_t i = 0; i < SCREEN_W; i++) buf[i] = ' ';
    buf[SCREEN_W] = 0;
    uint32_t n = str_len(t);
    if (n > SCREEN_W) n = SCREEN_W;
    mem_move(buf, t, n);
    api->scr_color(fg, bg);
    api->scr_goto(0, y);
    api->scr_puts(buf);
}

static void draw_top(void)
{
    char buf[96];
    buf[0] = 0;
    append_str(buf, sizeof buf, "KerEdit - ");
    append_str(buf, sizeof buf, filename);
    if (modified) append_str(buf, sizeof buf, " *");
    fill_bar(0, buf, COL_BLACK, COL_LGREY);
    api->scr_color(COL_BLACK, COL_LGREY);
    api->scr_goto(60, 0); api->scr_puts("[Save]");
    api->scr_goto(70, 0); api->scr_puts("[Quit]");
}

static void draw_help(void)
{
    fill_bar(HELP_ROW,
      "^N new ^O open ^S save F5 save-as ^F find F6 next ^R repl ^G goto",
      COL_BLACK, COL_LGREY);
}

static void draw_bottom(void)
{
    char buf[96];
    buf[0] = 0;
    if (msg[0]) append_str(buf, sizeof buf, msg);
    else {
        append_str(buf, sizeof buf, "Ln ");
        append_u32(buf, sizeof buf, cur_row + 1);
        append_str(buf, sizeof buf, " Col ");
        append_u32(buf, sizeof buf, cur_col + 1);
        if (sel_on) append_str(buf, sizeof buf, " [sel]");
        append_str(buf, sizeof buf, "  ^B mark ^A all ^Z undo ^Q quit");
    }
    fill_bar(BOTTOM_ROW, buf, COL_BLACK, COL_LGREY);
}

static void draw_text(void)
{
    for (uint32_t r = 0; r < TEXT_ROWS; r++) {
        uint32_t row = top_row + r;
        api->scr_goto(0, TEXT_TOP + r);
        uint32_t len = (row < nlines) ? line_len(row) : 0;
        for (uint32_t c = 0; c < SCREEN_W; c++) {
            uint32_t idx = left_col + c;
            char ch = (idx < len) ? lines[row][idx] : ' ';
            if (in_sel(row, idx)) api->scr_color(COL_WHITE, COL_BLACK);
            else api->scr_color(COL_LGREY, COL_BLUE);
            api->scr_putc(ch);
        }
    }
}

static void draw(void)
{
    ensure_visible();
    api->scr_cursor(0);
    draw_top();
    draw_text();
    draw_help();
    draw_bottom();
    api->scr_color(COL_LGREY, COL_BLUE);
    api->scr_goto(cur_col - left_col, TEXT_TOP + (cur_row - top_row));
    api->scr_cursor(1);
}

/* ---------- диалоги ---------- */
static int wait_key(void)
{
    for (;;) {
        int k = api->poll_key ? api->poll_key() : -1;
        if (k >= 0) return k;
        if (api->idle) api->idle();
    }
}

static void edit_local(char *b, int *len, int *pos, int max, int k)
{
    if (k == KEY_LEFT) { if (*pos) (*pos)--; return; }
    if (k == KEY_RIGHT) { if (*pos < *len) (*pos)++; return; }
    if (k == KEY_HOME) { *pos = 0; return; }
    if (k == KEY_END) { *pos = *len; return; }
    if (k == '\b') {
        if (*pos) {
            mem_move(b + *pos - 1, b + *pos, (uint32_t)(*len - *pos + 1));
            (*pos)--; (*len)--;
        }
        return;
    }
    if (k >= 32 && k < 127 && *len < max) {
        mem_move(b + *pos + 1, b + *pos, (uint32_t)(*len - *pos + 1));
        b[*pos] = (char)k;
        (*pos)++; (*len)++;
    }
}

static void draw_box(const char *title)
{
    int x = (SCREEN_W - DLG_W) / 2;
    int y = (TEXT_TOP + TEXT_ROWS / 2) - DLG_H / 2;
    api->scr_color(COL_WHITE, COL_BLUE);
    for (int j = 0; j < DLG_H; j++) {
        api->scr_goto((uint32_t)x, (uint32_t)(y + j));
        for (int i = 0; i < DLG_W; i++) api->scr_putc(' ');
    }
    api->scr_color(COL_BLACK, COL_LCYAN);
    api->scr_goto((uint32_t)x, (uint32_t)y);
    for (int i = 0; i < DLG_W; i++) api->scr_putc('-');
    api->scr_goto((uint32_t)x + 1, (uint32_t)y);
    api->scr_puts(title);
}

static int input_dialog(const char *title, const char *prompt,
                        char *buf, int maxlen)
{
    char local[128];
    int len = 0, pos = 0;
    str_copy(local, buf, sizeof local);
    len = (int)str_len(local);
    if (len > maxlen) { len = maxlen; local[len] = 0; }
    pos = len;

    for (;;) {
        draw();
        draw_box(title);
        int x = (SCREEN_W - DLG_W) / 2;
        int y = (TEXT_TOP + TEXT_ROWS / 2) - DLG_H / 2;
        api->scr_color(COL_WHITE, COL_BLUE);
        api->scr_goto((uint32_t)x + 2, (uint32_t)y + 2);
        api->scr_puts(prompt);
        api->scr_goto((uint32_t)x + 2, (uint32_t)y + 4);
        for (int i = 0; i < DLG_W - 4; i++)
            api->scr_putc(i < len ? local[i] : ' ');
        api->scr_goto((uint32_t)x + 2 + (uint32_t)pos, (uint32_t)y + 4);
        api->scr_cursor(1);

        int k = wait_key();
        api->scr_cursor(0);
        if (k == KEY_ESC) return 0;
        if (k == '\n' || k == '\r') { str_copy(buf, local, (uint32_t)maxlen + 1); return 1; }
        edit_local(local, &len, &pos, maxlen, k);
    }
}

static int yesno_dialog(const char *title, const char *text)
{
    for (;;) {
        draw();
        draw_box(title);
        int x = (SCREEN_W - DLG_W) / 2;
        int y = (TEXT_TOP + TEXT_ROWS / 2) - DLG_H / 2;
        api->scr_color(COL_WHITE, COL_BLUE);
        api->scr_goto((uint32_t)x + 2, (uint32_t)y + 3);
        api->scr_puts(text);
        api->scr_goto((uint32_t)x + 2, (uint32_t)y + 5);
        api->scr_puts("Enter/Y = yes   Esc/N = no");
        int k = wait_key();
        if (k == KEY_ESC || k == 'n' || k == 'N') return 0;
        if (k == '\n' || k == '\r' || k == 'y' || k == 'Y') return 1;
    }
}

/* ---------- действия ---------- */
static void act_new(void)
{
    if (modified && !yesno_dialog("New", "Discard changes?")) return;
    push_undo();
    new_file();
    filename[0] = 0;
    set_msg("New file");
}

static void act_open(void)
{
    char tmp[128];
    str_copy(tmp, filename, sizeof tmp);
    if (!input_dialog("Open", "File:", tmp, 120)) return;
    if (modified && !yesno_dialog("Open", "Discard changes?")) return;
    push_undo();
    str_copy(filename, tmp, sizeof filename);
    load_file();
}

static void act_saveas(void)
{
    char tmp[128];
    str_copy(tmp, filename, sizeof tmp);
    if (!input_dialog("Save As", "File:", tmp, 120)) return;
    str_copy(filename, tmp, sizeof filename);
    save_file();
}

static void act_find(void)
{
    char tmp[64];
    str_copy(tmp, needle, sizeof tmp);
    if (!input_dialog("Find", "Text:", tmp, 60)) return;
    str_copy(needle, tmp, sizeof needle);
    do_find_next();
}

static void act_replace(void)
{
    char t1[64], t2[64];
    str_copy(t1, needle, sizeof t1);
    str_copy(t2, repl, sizeof t2);
    if (!input_dialog("Replace", "Find:", t1, 60)) return;
    if (!input_dialog("Replace", "With:", t2, 60)) return;
    str_copy(needle, t1, sizeof needle);
    str_copy(repl, t2, sizeof repl);
    do_replace_one();
    if (yesno_dialog("Replace", "Replace all remaining?")) {
        int n = 0;
        for (;;) {
            uint32_t r, c;
            if (!find_from(cur_row, cur_col, &r, &c)) break;
            push_undo();
            uint32_t nl = str_len(needle);
            delete_range(r, c, r, c + nl);
            cur_row = r; cur_col = c;
            insert_text(repl);
            n++;
            if (n > 4096) break;
        }
        char m[32];
        m[0] = 0;
        append_str(m, sizeof m, "Replaced ");
        append_u32(m, sizeof m, (uint32_t)n);
        set_msg(m);
    }
}

static void act_goto(void)
{
    char tmp[12] = "";
    if (!input_dialog("Goto", "Line:", tmp, 8)) return;
    uint32_t v = 0;
    for (int i = 0; tmp[i]; i++) {
        if (tmp[i] < '0' || tmp[i] > '9') break;
        v = v * 10 + (uint32_t)(tmp[i] - '0');
    }
    if (v < 1) v = 1;
    if (v > nlines) v = nlines;
    cur_row = v - 1;
    cur_col = 0;
    clear_sel();
    set_msg("");
}

/* ---------- ввод ---------- */
static int handle_key(int k)
{
    if (k == CTRL_Q) return 1;
    if (k == CTRL_N) { act_new(); return 0; }
    if (k == CTRL_O) { act_open(); return 0; }
    if (k == CTRL_S) { save_file(); return 0; }
    if (k == KEY_F5) { act_saveas(); return 0; }
    if (k == CTRL_F) { act_find(); return 0; }
    if (k == KEY_F6) { do_find_next(); return 0; }
    if (k == CTRL_R) { act_replace(); return 0; }
    if (k == CTRL_G) { act_goto(); return 0; }
    if (k == CTRL_Z) { do_undo(); return 0; }
    if (k == CTRL_A) { select_all(); return 0; }
    if (k == CTRL_B) {
        if (sel_on) clear_sel();
        else { mk_row = cur_row; mk_col = cur_col; sel_on = 1; set_msg("Mark set"); }
        return 0;
    }
    if (k == CTRL_C) { copy_sel(0); return 0; }
    if (k == CTRL_X) { copy_sel(1); return 0; }
    if (k == CTRL_V) { paste(); return 0; }

    int moving = 0;
    if (k == KEY_LEFT)  { move_left();  moving = 1; }
    else if (k == KEY_RIGHT) { move_right(); moving = 1; }
    else if (k == KEY_UP)    { move_up();    moving = 1; }
    else if (k == KEY_DOWN)  { move_down();  moving = 1; }
    else if (k == KEY_HOME)  { cur_col = 0; moving = 1; }
    else if (k == KEY_END)   { cur_col = line_len(cur_row); moving = 1; }
    else if (k == KEY_PGUP)  { cur_row = cur_row > TEXT_ROWS ? cur_row - TEXT_ROWS : 0; moving = 1; }
    else if (k == KEY_PGDN)  { cur_row = (cur_row + TEXT_ROWS < nlines) ? cur_row + TEXT_ROWS : nlines - 1; moving = 1; }
    if (moving) { if (!sel_on) clear_sel(); set_msg(""); return 0; }

    if (sel_on) {
        uint32_t r1, c1, r2, c2;
        sel_range(&r1, &c1, &r2, &c2);
        if (k == KEY_DELETE || k == '\b') { push_undo(); delete_range(r1, c1, r2, c2); sel_on = 0; set_msg(""); return 0; }
        if (k >= 32 && k < 127) { push_undo(); delete_range(r1, c1, r2, c2); sel_on = 0; insert_char((char)k); set_msg(""); return 0; }
    }

    if (k == '\b') { push_undo(); backspace(); set_msg(""); return 0; }
    if (k == KEY_DELETE) { push_undo(); delete_key(); set_msg(""); return 0; }
    if (k == '\n' || k == '\r') { push_undo(); press_enter(); set_msg(""); return 0; }
    if (k >= 32 && k < 127) { push_undo(); insert_char((char)k); set_msg(""); return 0; }
    set_msg("");
    return 0;
}

static void mouse_set_cursor(int cx, int cy)
{
    if (cy < TEXT_TOP || cy >= TEXT_TOP + TEXT_ROWS) return;
    uint32_t row = top_row + (uint32_t)(cy - TEXT_TOP);
    if (row >= nlines) row = nlines - 1;
    uint32_t col = left_col + (uint32_t)cx;
    uint32_t len = line_len(row);
    if (col > len) col = len;
    cur_row = row;
    cur_col = col;
}

static void on_click(int cx, int cy)
{
    if (cy == 0) {
        if (cx >= 60 && cx < 66) { save_file(); return; }
        if (cx >= 70 && cx < 76) { /* quit handled by caller flag */ return; }
    }
    if (cy >= TEXT_TOP && cy < TEXT_TOP + TEXT_ROWS) {
        mouse_set_cursor(cx, cy);
        mk_row = cur_row; mk_col = cur_col;
        sel_on = 1;
        dragging = 1;
    }
}

/* ---------- вход ---------- */
PROGRAM_ENTRY void prog_main(kapi_t *a)
{
    api = a;
    if (!api) return;
    if (api->version < 3 || !api->scr_clear || !api->scr_goto ||
        !api->scr_color || !api->scr_putc || !api->scr_puts ||
        !api->getc || !api->fs_read) return;

    if (api->arg && api->arg[0]) str_copy(filename, api->arg, sizeof filename);
    else str_copy(filename, "/untitled.txt", sizeof filename);

    new_file();
    load_file();

    if (api->mouse_state) {
        int32_t mx, my; uint32_t mb;
        api->mouse_state(&mx, &my, &mb);
        mouse_cx = (int)(mx / 8); mouse_cy = (int)(my / 16);
        prev_btn = mb;
    }

    draw();

    int quit = 0;
    while (!quit) {
        int changed = 0;
        int k = api->poll_key ? api->poll_key() : -1;
        if (k >= 0) { changed = 1; quit = handle_key(k); }

        if (api->mouse_poll) {
            int32_t mx, my; uint32_t mb;
            if (api->mouse_poll(&mx, &my, &mb)) {
                changed = 1;
                int nx = (int)(mx / 8), ny = (int)(my / 16);
                if (nx < 0) nx = 0; if (nx >= SCREEN_W) nx = SCREEN_W - 1;
                if (ny < 0) ny = 0; if (ny > BOTTOM_ROW) ny = BOTTOM_ROW;
                mouse_cx = nx; mouse_cy = ny;
                if ((mb & 1) && !(prev_btn & 1)) on_click(nx, ny);
                if ((mb & 1) && dragging) { mouse_set_cursor(nx, ny); }
                if (!(mb & 1) && dragging) dragging = 0;
                if (!(mb & 1) && (prev_btn & 1) && ny == 0 && nx >= 70 && nx < 76)
                    quit = 1;
                prev_btn = mb;
            }
        }

        if (quit && modified && !yesno_dialog("Quit", "Discard changes?"))
            quit = 0;

        if (changed) draw();
        else if (api->idle) api->idle();
    }

    for (int i = 0; i < UNDO_MAX; i++)
        if (undo_buf[i]) api->free(undo_buf[i]);

    api->scr_color(COL_LGREY, COL_BLACK);
    api->scr_clear();
    api->scr_goto(0, 0);
}