/* KerPaint - графический редактор */
#include <stdint.h>
#include <stddef.h>
#include <kernel/kapi.h>
#include <kernel/keys.h>

/* ---------------- геометрия ---------------- */
#define W 800
#define H 600
#define CX 64
#define CY 26
#define VW 640
#define VH 480
#define CW_MAX 640
#define CH_MAX 480
#define MENU_H 22
#define RP_X 708
#define CUR_W 12
#define CUR_H 18
#define UNDO_MAX 3
#define REDO_MAX 1

/* ---------------- палитра интерфейса ---------------- */
#define C_DESK   0x00202830u
#define C_MENU   0x00304050u
#define C_PANEL  0x00283440u
#define C_EDGE   0x00506878u
#define C_TEXT   0x00DCE4ECu
#define C_DIM    0x0090A0B0u
#define C_BTN    0x003A5064u
#define C_HOT    0x005A8CB4u
#define C_ACT    0x00C08030u
#define C_FIELD  0x00101820u
#define C_WHITE  0x00FFFFFFu
#define C_BLACK  0x00000000u

/* ---------------- память / строки ---------------- */
void *memset(void *d, int c, size_t n)
{ unsigned char *p = d; while (n--) *p++ = (unsigned char)c; return d; }

void *memcpy(void *d, const void *s, size_t n)
{ unsigned char *a = d; const unsigned char *b = s; while (n--) *a++ = *b++; return d; }

static void mmove(void *d, const void *s, size_t n)
{
    unsigned char *a = d; const unsigned char *b = s;
    if (a < b) { while (n--) *a++ = *b++; }
    else { a += n; b += n; while (n--) *--a = *--b; }
}

static int slen(const char *s)
{ int n = 0; if (!s) return 0; while (s[n]) n++; return n; }

static void scpy(char *d, const char *s, int max)
{
    int i = 0;
    if (max <= 0) return;
    if (!s) { d[0] = 0; return; }
    while (s[i] && i + 1 < max) { d[i] = s[i]; i++; }
    d[i] = 0;
}

static void scat(char *d, int max, const char *s)
{ int n = slen(d); if (n < max - 1) scpy(d + n, s, max - n); }

static void num_str(char *o, int v)
{
    char t[12]; int n = 0, i = 0;
    if (v < 0) { *o++ = '-'; v = -v; }
    if (!v) { o[0] = '0'; o[1] = 0; return; }
    while (v) { t[n++] = (char)('0' + v % 10); v /= 10; }
    while (n) o[i++] = t[--n];
    o[i] = 0;
}

static int iabs(int v) { return v < 0 ? -v : v; }

static int clampi(int v, int lo, int hi)
{ return v < lo ? lo : (v > hi ? hi : v); }

static uint32_t rnd = 12345u;
static uint32_t nrand(void)
{ rnd = rnd * 1103515245u + 12345u; return (rnd >> 8) & 0xFFFFFFu; }

/* ---------------- цвет ---------------- */
static uint32_t lerg(uint32_t a, uint32_t b, int t)
{
    if (t < 0) t = 0;
    if (t > 256) t = 256;
    int aa = (a >> 24) & 255, ab = (b >> 24) & 255;
    int ra = (a >> 16) & 255, rb = (b >> 16) & 255;
    int ga = (a >> 8) & 255,  gb = (b >> 8) & 255;
    int ba = a & 255,         bb = b & 255;
    int A = aa + ((ab - aa) * t) / 256;
    int R = ra + ((rb - ra) * t) / 256;
    int G = ga + ((gb - ga) * t) / 256;
    int B = ba + ((bb - ba) * t) / 256;
    return ((uint32_t)A << 24) | ((uint32_t)R << 16) |
           ((uint32_t)G << 8) | (uint32_t)B;
}

static void rgb2hsv(int r, int g, int b, int *h, int *s, int *v)
{
    int mx = r, mn = r;
    if (g > mx) mx = g;
    if (b > mx) mx = b;
    if (g < mn) mn = g;
    if (b < mn) mn = b;
    int d = mx - mn;
    *v = mx * 100 / 255;
    *s = mx ? (d * 100 / mx) : 0;
    if (!d) { *h = 0; return; }
    int hh;
    if (mx == r)      hh = 60 * (g - b) / d;
    else if (mx == g) hh = 120 + 60 * (b - r) / d;
    else              hh = 240 + 60 * (r - g) / d;
    if (hh < 0) hh += 360;
    *h = hh;
}

static void hsv2rgb(int h, int s, int v, int *r, int *g, int *b)
{
    int V = v * 255 / 100;
    if (s <= 0) { *r = *g = *b = V; return; }
    int hh = (h % 360) / 60;
    int f = (h % 360) - hh * 60;
    int p = V * (100 - s) / 100;
    int q = V * (100 - s * f / 60) / 100;
    int t = V * (100 - s * (60 - f) / 60) / 100;
    switch (hh) {
    case 0: *r = V; *g = t; *b = p; break;
    case 1: *r = q; *g = V; *b = p; break;
    case 2: *r = p; *g = V; *b = t; break;
    case 3: *r = p; *g = q; *b = V; break;
    case 4: *r = t; *g = p; *b = V; break;
    default:*r = V; *g = p; *b = q; break;
    }
}

/* ---------------- состояние ---------------- */
static kapi_t *api;
static const uint8_t *font;
static uint32_t *back;
static uint32_t *canvas;
static int cw = 640, ch = 480;
static int canvas_alpha;

typedef struct { uint32_t *px; int w, h; } snap_t;
static snap_t undo_buf[UNDO_MAX];
static int undo_n;
static snap_t redo_buf[REDO_MAX];
static int redo_n;

static uint32_t *clipbuf;
static int clip_w, clip_h;

enum {
    T_BRUSH, T_PENCIL, T_AIR, T_ERASER, T_SMUDGE,
    T_LINE, T_CURVE, T_RECT, T_ELLI, T_GRAD,
    T_FILL, T_PICK, T_SEL, T_COUNT
};

static const char *tool_name[T_COUNT] = {
    "Brush", "Pencil", "Spray", "Eraser", "Smudge",
    "Line", "Curve", "Rect", "Ellipse", "Gradient",
    "Fill", "Picker", "Select"
};
static const char *tool_key[T_COUNT] = {
    "B", "P", "A", "E", "S", "L", "C", "R", "O", "G", "F", "I", "M"
};

enum { ENG_SOLID, ENG_SOFT, ENG_SPRAY, ENG_ERASE, ENG_SMUDGE, ENG_COUNT };
static const char *eng_name[ENG_COUNT] = {
    "Solid", "Soft", "Spray", "Erase", "Smudge"
};

static int tool = T_BRUSH;
static int engine = ENG_SOFT;
static int bsize = 12;
static int bopac = 100;
static int bsoft = 50;
static int fillmode;
static int grad_mode;          /* 0 = FG->BG, 1 = FG->alpha */
static uint32_t fg = 0xFF000000u;
static uint32_t bg = 0xFFFFFFFFu;
static int edit_bg;            /* какой цвет правим в диалоге */

static char fname[128] = "/pic.bmp";
static int modified;
static int quit_flag;

static int mx, my, mb, prev_mb;
static int drawing;
static int last_x, last_y;
static int sx0, sy0, sx1, sy1;
static int shape_active;
static int curve_stage;        /* 0 нет, 1 хорда, 2 изгиб */
static int cvx0, cvy0, cvx1, cvy1, cvcx, cvcy;
static uint32_t smudge_col;
static int preview_mode;

static int sel_on, sel_x, sel_y, sel_w, sel_h;
static int floating, float_x, float_y;
static uint32_t *floatbuf;
static int float_w, float_h;
static int drag_sel, drag_ox, drag_oy;

static int need_full = 1;
static int dx0, dy0, dx1, dy1;

/* диалоги */
#define DLG_NONE  0
#define DLG_INPUT 1
#define DLG_YESNO 2
#define DLG_MSG   3
#define DLG_HELP  4
#define DLG_NEW   5
#define DLG_COLOR 6
static int dlg;
static int pending;
#define PD_NONE   0
#define PD_OPEN   1
#define PD_SAVEAS 2
#define PD_QUIT   3
#define PD_CLEAR  4
static char dlg_title[64];
static char dlg_text[256];
static char dlg_buf[128];
static int dlg_len, dlg_pos;

/* New */
#define ND_W 420
#define ND_H 252
#define ND_X ((W - ND_W) / 2)
#define ND_Y ((H - ND_H) / 2)
static char new_wbuf[8] = "640";
static char new_hbuf[8] = "480";
static int new_wlen = 3, new_hlen = 3, new_focus;
static int new_alpha;

/* Color */
#define CD_W 470
#define CD_H 300
#define CD_X ((W - CD_W) / 2)
#define CD_Y ((H - CD_H) / 2)
#define SL_X (CD_X + 72)
#define SL_W 250
static int col_mode;           /* 0 RGBA, 1 HSVA */
static int col_r, col_g, col_b, col_a;
static int col_h, col_s, col_v;
static int col_drag = -1;
static uint32_t col_save;

#define DLG_W 520
#define DLG_H 170
#define DLG_X ((W - DLG_W) / 2)
#define DLG_Y ((H - DLG_H) / 2)
#define DLG_OKX (DLG_X + DLG_W - 190)
#define DLG_CAX (DLG_X + DLG_W - 96)
#define DLG_BW 84
#define DLG_BH 24

/* курсор */
static uint32_t cur_patch[CUR_W * CUR_H];
static int cur_px = -1, cur_py = -1, cur_on;
static const char cur_mask[CUR_H][CUR_W + 1] = {
    "X...........", "XX..........", "XWX.........", "XWWX........",
    "XWWWX.......", "XWWWWX......", "XWWWWWX.....", "XWWWWWWX....",
    "XWWWWWWWX...", "XWWWWWWWWX..", "XWWWWWWWWWX.", "XWWWWWXXXXX.",
    "XWWXWWX.....", "XWX.XWWX....", "XX...XWWX...", "X.....XWWX..",
    "......XWWX..", ".......XX..."
};

/* ---------------- примитивы экрана ---------------- */
static void px(int x, int y, uint32_t c)
{ if (x >= 0 && y >= 0 && x < W && y < H) back[y * W + x] = c; }

static void rect(int x, int y, int w, int h, uint32_t c)
{ for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) px(x + i, y + j, c); }

static void frame(int x, int y, int w, int h, uint32_t c)
{
    rect(x, y, w, 1, c); rect(x, y + h - 1, w, 1, c);
    rect(x, y, 1, h, c); rect(x + w - 1, y, 1, h, c);
}

static void glyph(int x, int y, char c, uint32_t f, uint32_t b)
{
    if (!font) return;
    const uint8_t *g = font + (uint32_t)(uint8_t)c * 32u;
    for (int j = 0; j < 16; j++) {
        uint8_t bits = g[j];
        for (int i = 0; i < 8; i++)
            px(x + i, y + j, (bits & (0x80u >> i)) ? f : b);
    }
}

static void text(int x, int y, const char *s, uint32_t f, uint32_t b)
{ if (!s) return; while (*s) { glyph(x, y, *s++, f, b); x += 8; } }

static void text_clip(int x, int y, const char *s, uint32_t f, uint32_t b, int mw)
{
    if (!s) return;
    int x0 = x;
    while (*s && (x - x0) + 8 <= mw) { glyph(x, y, *s++, f, b); x += 8; }
}

static void text_c(int x, int y, int w, const char *s, uint32_t f, uint32_t b)
{
    int tw = slen(s) * 8;
    int tx = x + (w - tw) / 2;
    if (tx < x + 1) tx = x + 1;
    text_clip(tx, y, s, f, b, w - 2);
}

static void text_ml(int x, int y, const char *s, uint32_t f, uint32_t b, int mw)
{
    char line[128]; int n = 0;
    while (*s) {
        if (*s == '\n') { line[n] = 0; text_clip(x, y, line, f, b, mw); y += 18; n = 0; }
        else if (n < 126) line[n++] = *s;
        s++;
    }
    line[n] = 0;
    if (n) text_clip(x, y, line, f, b, mw);
}

static int inside(int x, int y, int rx, int ry, int rw, int rh)
{ return x >= rx && x < rx + rw && y >= ry && y < ry + rh; }

static uint32_t checker(int x, int y)
{ return (((x >> 3) + (y >> 3)) & 1) ? 0x00B8B8B8u : 0x00FFFFFFu; }

static uint32_t over(uint32_t dst, uint32_t src)
{
    int a = (src >> 24) & 255;
    if (a >= 255) return src & 0x00FFFFFFu;
    if (a <= 0) return dst & 0x00FFFFFFu;
    int sr = (src >> 16) & 255, sg = (src >> 8) & 255, sb = src & 255;
    int dr = (dst >> 16) & 255, dg = (dst >> 8) & 255, db = dst & 255;
    int r = dr + ((sr - dr) * a) / 255;
    int g = dg + ((sg - dg) * a) / 255;
    int b = db + ((sb - db) * a) / 255;
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

/* ---------------- цель рисования ---------------- */
static uint32_t *tgt;
static int tgt_w, tgt_h, tgt_ox, tgt_oy;

static void set_target_canvas(void)
{ tgt = canvas; tgt_w = cw; tgt_h = ch; tgt_ox = 0; tgt_oy = 0; }

static void set_target_back(void)
{ tgt = back; tgt_w = W; tgt_h = H; tgt_ox = CX; tgt_oy = CY; }

static void tpix(int x, int y, uint32_t c, int a)
{
    int X = x + tgt_ox, Y = y + tgt_oy;
    if (X < 0 || Y < 0 || X >= tgt_w || Y >= tgt_h || a <= 0) return;
    if (a > 255) a = 255;
    uint32_t *p = &tgt[Y * tgt_w + X];
    int sr = (c >> 16) & 255, sg = (c >> 8) & 255, sb = c & 255;
    uint32_t d = *p;
    int dr = (d >> 16) & 255, dg = (d >> 8) & 255, db = d & 255;

    if (tgt == canvas) {
        int da = (d >> 24) & 255;
        int na = a + da * (255 - a) / 255;
        if (na <= 0) { *p = 0; return; }
        int r = (sr * a + dr * da * (255 - a) / 255) / na;
        int g = (sg * a + dg * da * (255 - a) / 255) / na;
        int b = (sb * a + db * da * (255 - a) / 255) / na;
        *p = ((uint32_t)na << 24) | ((uint32_t)r << 16) |
             ((uint32_t)g << 8) | (uint32_t)b;
    } else {
        int r = dr + ((sr - dr) * a) / 255;
        int g = dg + ((sg - dg) * a) / 255;
        int b = db + ((sb - db) * a) / 255;
        *p = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
    }
}

static void terase(int x, int y, int a)
{
    int X = x + tgt_ox, Y = y + tgt_oy;
    if (X < 0 || Y < 0 || X >= tgt_w || Y >= tgt_h || a <= 0) return;
    if (a > 255) a = 255;
    uint32_t *p = &tgt[Y * tgt_w + X];
    if (tgt == canvas) {
        int da = (*p >> 24) & 255;
        int na = da * (255 - a) / 255;
        *p = (*p & 0x00FFFFFFu) | ((uint32_t)na << 24);
    } else {
        *p = C_WHITE;
    }
}

static uint32_t tget(int x, int y)
{
    int X = x + tgt_ox, Y = y + tgt_oy;
    if (X < 0 || Y < 0 || X >= tgt_w || Y >= tgt_h) return 0xFFFFFFFFu;
    return tgt[Y * tgt_w + X];
}

/* ---------------- грязные области ---------------- */
static void mark(int x0, int y0, int x1, int y1)
{
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= cw) x1 = cw - 1;
    if (y1 >= ch) y1 = ch - 1;
    if (x0 > x1 || y0 > y1) return;
    if (dx0 > dx1 || dy0 > dy1) { dx0 = x0; dy0 = y0; dx1 = x1; dy1 = y1; return; }
    if (x0 < dx0) dx0 = x0;
    if (y0 < dy0) dy0 = y0;
    if (x1 > dx1) dx1 = x1;
    if (y1 > dy1) dy1 = y1;
}

static void mark_all(void) { dx0 = 0; dy0 = 0; dx1 = cw - 1; dy1 = ch - 1; }

/* ---------------- движок нанесения ---------------- */
static void apply_point(int x, int y, uint32_t c, int a)
{
    if (a <= 0) return;
    switch (engine) {
    case ENG_ERASE:
        terase(x, y, a);
        break;
    case ENG_SPRAY:
        if ((int)(nrand() & 255u) < a) tpix(x, y, c, 255);
        break;
    case ENG_SMUDGE: {
        uint32_t d = tget(x, y);
        uint32_t m = lerg(d, c, 96);
        tpix(x, y, m, a / 2 + 1);
        break;
    }
    default:
        tpix(x, y, c, a);
        break;
    }
}

static void stamp(int cx, int cy, int size)
{
    int r = size / 2;
    if (r < 1) r = 1;
    int r2 = r * r;
    int soft = (engine == ENG_SOFT) ? bsoft : 0;
    int hard = r * (100 - soft) / 100;
    int h2 = hard * hard;
    int span = r2 - h2;
    if (span < 1) span = 1;
    int alpha = bopac * 255 / 100;
    if (alpha < 1) alpha = 1;

    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            int d2 = dx * dx + dy * dy;
            if (d2 > r2) continue;
            int a = alpha;
            if (d2 > h2) a = alpha * (r2 - d2) / span;
            if (engine == ENG_SMUDGE)
                tpix(cx + dx, cy + dy, smudge_col, a / 2 + 1);
            else
                apply_point(cx + dx, cy + dy, fg, a);
        }
    }
    if (tgt == canvas) mark(cx - r, cy - r, cx + r, cy + r);
}

static void stroke_to(int x, int y)
{
    int ddx = x - last_x, ddy = y - last_y;
    int dist = iabs(ddx) > iabs(ddy) ? iabs(ddx) : iabs(ddy);
    int step = bsize / 4; if (step < 1) step = 1;
    int n = dist / step; if (n < 1) n = 1;
    if (n > 4096) n = 4096;
    for (int i = 1; i <= n; i++)
        stamp(last_x + ddx * i / n, last_y + ddy * i / n, bsize);
    if (engine == ENG_SMUDGE) {
        uint32_t under = tget(x, y);
        smudge_col = lerg(smudge_col, under, 90);
    }
    last_x = x; last_y = y;
}

/* ---------------- фигуры ---------------- */
static void shape_line(int x0, int y0, int x1, int y1)
{
    int ddx = x1 - x0, ddy = y1 - y0;
    int dist = iabs(ddx) > iabs(ddy) ? iabs(ddx) : iabs(ddy);
    int step = preview_mode ? (bsize / 2 + 2) : (bsize / 4 + 1);
    int n = dist / step; if (n < 1) n = 1;
    if (n > 8192) n = 8192;
    for (int i = 0; i <= n; i++)
        stamp(x0 + ddx * i / n, y0 + ddy * i / n, bsize);
}

static void shape_curve(int x0, int y0, int cx, int cy, int x1, int y1)
{
    int approx = iabs(x1 - x0) + iabs(y1 - y0) +
                 iabs(cx - x0) + iabs(cy - y0) +
                 iabs(x1 - cx) + iabs(y1 - cy);
    int step = preview_mode ? (bsize / 2 + 2) : (bsize / 4 + 1);
    int n = approx / step;
    if (n < 8) n = 8;
    if (n > 8192) n = 8192;
    for (int i = 0; i <= n; i++) {
        int t = i * 256 / n;
        int u = 256 - t;
        int bx = (u * u * x0 + 2 * u * t * cx + t * t * x1) / 65536;
        int by = (u * u * y0 + 2 * u * t * cy + t * t * y1) / 65536;
        stamp(bx, by, bsize);
    }
}

static void shape_rect(int x0, int y0, int x1, int y1, int fill)
{
    if (x0 > x1) { int t = x0; x0 = x1; x1 = t; }
    if (y0 > y1) { int t = y0; y0 = y1; y1 = t; }
    if (fill) {
        int alpha = bopac * 255 / 100;
        for (int y = y0; y <= y1; y++)
            for (int x = x0; x <= x1; x++)
                apply_point(x, y, fg, alpha);
        if (tgt == canvas) mark(x0, y0, x1, y1);
    } else {
        shape_line(x0, y0, x1, y0);
        shape_line(x1, y0, x1, y1);
        shape_line(x1, y1, x0, y1);
        shape_line(x0, y1, x0, y0);
    }
}

static void shape_ellipse(int x0, int y0, int x1, int y1, int fill)
{
    if (x0 > x1) { int t = x0; x0 = x1; x1 = t; }
    if (y0 > y1) { int t = y0; y0 = y1; y1 = t; }
    int cx = (x0 + x1) / 2, cy = (y0 + y1) / 2;
    int rx = (x1 - x0) / 2, ry = (y1 - y0) / 2;
    if (rx < 1) rx = 1;
    if (ry < 1) ry = 1;
    int alpha = bopac * 255 / 100;

    for (int y = -ry; y <= ry; y++) {
        int64_t rem = (int64_t)rx * rx * ry * ry - (int64_t)y * y * rx * rx;
        if (rem < 0) continue;
        int xs = 0;
        while ((int64_t)(xs + 1) * (xs + 1) * ry * ry <= rem) xs++;
        if (fill) {
            for (int x = -xs; x <= xs; x++) apply_point(cx + x, cy + y, fg, alpha);
        } else {
            stamp(cx - xs, cy + y, bsize);
            stamp(cx + xs, cy + y, bsize);
        }
    }
    if (!fill) {
        for (int x = -rx; x <= rx; x++) {
            int64_t rem = (int64_t)rx * rx * ry * ry - (int64_t)x * x * ry * ry;
            if (rem < 0) continue;
            int ys = 0;
            while ((int64_t)(ys + 1) * (ys + 1) * rx * rx <= rem) ys++;
            stamp(cx + x, cy - ys, bsize);
            stamp(cx + x, cy + ys, bsize);
        }
    }
    if (tgt == canvas) mark(x0 - bsize, y0 - bsize, x1 + bsize, y1 + bsize);
}

static void grad_region(int *rx0, int *ry0, int *rx1, int *ry1)
{
    if (sel_on) {
        *rx0 = sel_x; *ry0 = sel_y;
        *rx1 = sel_x + sel_w - 1; *ry1 = sel_y + sel_h - 1;
    } else {
        *rx0 = 0; *ry0 = 0; *rx1 = cw - 1; *ry1 = ch - 1;
    }
}

static void shape_gradient(int x0, int y0, int x1, int y1)
{
    int rx0, ry0, rx1, ry1;
    grad_region(&rx0, &ry0, &rx1, &ry1);
    int ddx = x1 - x0, ddy = y1 - y0;
    int len2 = ddx * ddx + ddy * ddy;
    if (len2 < 1) len2 = 1;
    int alpha = bopac * 255 / 100;

    for (int y = ry0; y <= ry1; y++) {
        for (int x = rx0; x <= rx1; x++) {
            int t = ((x - x0) * ddx + (y - y0) * ddy) * 256 / len2;
            t = clampi(t, 0, 256);
            uint32_t c;
            int a;
            if (grad_mode == 0) {
                c = lerg(fg, bg, t);
                a = ((c >> 24) & 255) * alpha / 255;
            } else {
                c = fg;
                a = ((fg >> 24) & 255) * (256 - t) / 256 * alpha / 255;
            }
            apply_point(x, y, (c & 0x00FFFFFFu) | 0xFF000000u, a);
        }
    }
    if (tgt == canvas) mark(rx0, ry0, rx1, ry1);
}

/* ---------------- заливка ---------------- */
static int *fill_stack;

static void flood(int sx, int sy)
{
    if (sx < 0 || sy < 0 || sx >= cw || sy >= ch) return;
    uint32_t old = canvas[sy * cw + sx];
    uint32_t nc = (fg & 0x00FFFFFFu) | 0xFF000000u;
    if (old == nc) return;
    if (!fill_stack) {
        fill_stack = api->alloc(40000 * sizeof(int));
        if (!fill_stack) return;
    }
    int sp = 0;
    fill_stack[sp++] = sx; fill_stack[sp++] = sy;
    int guard = 0;
    int alpha = bopac * 255 / 100;

    while (sp >= 2 && guard++ < 2000000) {
        int y = fill_stack[--sp];
        int x = fill_stack[--sp];
        if (x < 0 || x >= cw || y < 0 || y >= ch) continue;
        if (canvas[y * cw + x] != old) continue;

        int xl = x;
        while (xl > 0 && canvas[y * cw + xl - 1] == old) xl--;
        int xr = x;
        while (xr < cw - 1 && canvas[y * cw + xr + 1] == old) xr++;
        for (int i = xl; i <= xr; i++) apply_point(i, y, fg, alpha);
        mark(xl, y, xr, y);

        for (int d = -1; d <= 1; d += 2) {
            int ny = y + d;
            if (ny < 0 || ny >= ch) continue;
            int i = xl;
            while (i <= xr) {
                if (canvas[ny * cw + i] == old) {
                    int j = i;
                    while (j < xr && canvas[ny * cw + j + 1] == old) j++;
                    if (sp < 39990) { fill_stack[sp++] = j; fill_stack[sp++] = ny; }
                    i = j + 1;
                } else i++;
            }
        }
    }
    modified = 1;
}

/* ---------------- undo / redo ---------------- */
static void free_snaps(void)
{
    for (int i = 0; i < undo_n; i++) api->free(undo_buf[i].px);
    for (int i = 0; i < redo_n; i++) api->free(redo_buf[i].px);
    undo_n = redo_n = 0;
}

static void push_buf(snap_t *arr, int *n, int max)
{
    if (*n >= max) {
        api->free(arr[0].px);
        for (int i = 1; i < *n; i++) arr[i - 1] = arr[i];
        (*n)--;
    }
    uint32_t *b = api->alloc((uint32_t)cw * ch * 4);
    if (!b) {
        if (*n > 0) {
            api->free(arr[0].px);
            for (int i = 1; i < *n; i++) arr[i - 1] = arr[i];
            (*n)--;
            b = api->alloc((uint32_t)cw * ch * 4);
        }
        if (!b) return;
    }
    memcpy(b, canvas, (uint32_t)cw * ch * 4);
    arr[*n].px = b; arr[*n].w = cw; arr[*n].h = ch;
    (*n)++;
}

static void push_undo(void)
{
    push_buf(undo_buf, &undo_n, UNDO_MAX);
    for (int i = 0; i < redo_n; i++) api->free(redo_buf[i].px);
    redo_n = 0;
}

static void do_undo(void)
{
    if (!undo_n) return;
    snap_t s = undo_buf[--undo_n];
    if (s.w != cw || s.h != ch) { api->free(s.px); return; }
    push_buf(redo_buf, &redo_n, REDO_MAX);
    memcpy(canvas, s.px, (uint32_t)cw * ch * 4);
    api->free(s.px);
    modified = 1; mark_all(); need_full = 1;
}

static void do_redo(void)
{
    if (!redo_n) return;
    snap_t s = redo_buf[--redo_n];
    if (s.w != cw || s.h != ch) { api->free(s.px); return; }
    push_buf(undo_buf, &undo_n, UNDO_MAX);
    memcpy(canvas, s.px, (uint32_t)cw * ch * 4);
    api->free(s.px);
    modified = 1; mark_all(); need_full = 1;
}

/* ---------------- холст ---------------- */
static void free_float(void)
{
    if (floatbuf) { api->free(floatbuf); floatbuf = 0; }
    floating = 0;
}

static int canvas_new(int w, int h, int alpha)
{
    w = clampi(w, 16, CW_MAX);
    h = clampi(h, 16, CH_MAX);
    uint32_t *nc = api->alloc((uint32_t)w * h * 4);
    if (!nc) return -1;

    free_snaps();
    free_float();
    if (clipbuf) { api->free(clipbuf); clipbuf = 0; clip_w = clip_h = 0; }
    if (canvas) api->free(canvas);

    canvas = nc; cw = w; ch = h; canvas_alpha = alpha;
    uint32_t fill = alpha ? 0x00000000u : 0xFFFFFFFFu;
    for (int i = 0; i < cw * ch; i++) canvas[i] = fill;

    sel_on = 0;
    modified = 0;
    mark_all();
    need_full = 1;
    return 0;
}

static void clear_canvas(void)
{
    push_undo();
    uint32_t fill = canvas_alpha ? 0x00000000u : 0xFFFFFFFFu;
    for (int i = 0; i < cw * ch; i++) canvas[i] = fill;
    sel_on = 0;
    free_float();
    modified = 1;
    mark_all(); need_full = 1;
}

/* ---------------- выделение ---------------- */
static void sel_norm(void)
{
    if (sel_w < 0) { sel_x += sel_w; sel_w = -sel_w; }
    if (sel_h < 0) { sel_y += sel_h; sel_h = -sel_h; }
    if (sel_x < 0) { sel_w += sel_x; sel_x = 0; }
    if (sel_y < 0) { sel_h += sel_y; sel_y = 0; }
    if (sel_x + sel_w > cw) sel_w = cw - sel_x;
    if (sel_y + sel_h > ch) sel_h = ch - sel_y;
    if (sel_w < 1 || sel_h < 1) sel_on = 0;
}

static void commit_float(void)
{
    if (!floating || !floatbuf) return;
    set_target_canvas();
    for (int y = 0; y < float_h; y++)
        for (int x = 0; x < float_w; x++)
            tpix(float_x + x, float_y + y, floatbuf[y * float_w + x], 255);
    mark(float_x, float_y, float_x + float_w - 1, float_y + float_h - 1);
    sel_x = float_x; sel_y = float_y;
    sel_w = float_w; sel_h = float_h;
    sel_on = 1;
    free_float();
    modified = 1; need_full = 1;
}

static void sel_delete(void)
{
    if (!sel_on) return;
    push_undo();
    set_target_canvas();
    for (int y = sel_y; y < sel_y + sel_h; y++)
        for (int x = sel_x; x < sel_x + sel_w; x++)
            canvas[y * cw + x] = canvas_alpha ? 0u : 0xFFFFFFFFu;
    mark(sel_x, sel_y, sel_x + sel_w - 1, sel_y + sel_h - 1);
    modified = 1; need_full = 1;
}

static void sel_copy(int cut)
{
    if (!sel_on) return;
    if (clipbuf) api->free(clipbuf);
    clip_w = sel_w; clip_h = sel_h;
    clipbuf = api->alloc((uint32_t)clip_w * clip_h * 4);
    if (!clipbuf) { clip_w = clip_h = 0; return; }
    for (int y = 0; y < clip_h; y++)
        for (int x = 0; x < clip_w; x++)
            clipbuf[y * clip_w + x] = canvas[(sel_y + y) * cw + (sel_x + x)];
    if (cut) sel_delete();
}

static void sel_paste(void)
{
    if (!clipbuf) return;
    commit_float();
    push_undo();
    float_w = clip_w; float_h = clip_h;
    floatbuf = api->alloc((uint32_t)float_w * float_h * 4);
    if (!floatbuf) { float_w = float_h = 0; return; }
    memcpy(floatbuf, clipbuf, (uint32_t)float_w * float_h * 4);
    float_x = sel_on ? sel_x : 0;
    float_y = sel_on ? sel_y : 0;
    floating = 1;
    tool = T_SEL;
    need_full = 1;
}

static void sel_lift(void)
{
    if (!sel_on || floating) return;
    push_undo();
    float_w = sel_w; float_h = sel_h;
    floatbuf = api->alloc((uint32_t)float_w * float_h * 4);
    if (!floatbuf) { float_w = float_h = 0; return; }
    for (int y = 0; y < float_h; y++)
        for (int x = 0; x < float_w; x++)
            floatbuf[y * float_w + x] = canvas[(sel_y + y) * cw + (sel_x + x)];
    for (int y = sel_y; y < sel_y + sel_h; y++)
        for (int x = sel_x; x < sel_x + sel_w; x++)
            canvas[y * cw + x] = canvas_alpha ? 0u : 0xFFFFFFFFu;
    mark(sel_x, sel_y, sel_x + sel_w - 1, sel_y + sel_h - 1);
    float_x = sel_x; float_y = sel_y;
    floating = 1;
}

static void draw_sel_clip(int cx0, int cy0, int cx1, int cy1)
{
    if (floating) {
        for (int y = 0; y < float_h; y++) {
            int Y = float_y + y;
            if (Y < cy0 || Y > cy1 || Y < 0 || Y >= ch) continue;
            for (int x = 0; x < float_w; x++) {
                int X = float_x + x;
                if (X < cx0 || X > cx1 || X < 0 || X >= cw) continue;
                uint32_t bgc = canvas_alpha ? checker(X, Y) : C_WHITE;
                back[(CY + Y) * W + CX + X] =
                    over(bgc, floatbuf[y * float_w + x]);
            }
        }
    }
    int rx = floating ? float_x : sel_x;
    int ry = floating ? float_y : sel_y;
    int rw = floating ? float_w : sel_w;
    int rh = floating ? float_h : sel_h;
    if ((!sel_on && !floating) || rw < 1 || rh < 1) return;

    for (int i = 0; i < rw; i++) {
        int X = rx + i;
        if (X < cx0 || X > cx1 || X < 0 || X >= cw) continue;
        uint32_t c = ((i >> 2) & 1) ? C_WHITE : C_BLACK;
        if (ry >= cy0 && ry <= cy1 && ry >= 0 && ry < ch)
            back[(CY + ry) * W + CX + X] = c;
        int yb = ry + rh - 1;
        if (yb >= cy0 && yb <= cy1 && yb >= 0 && yb < ch)
            back[(CY + yb) * W + CX + X] = c;
    }
    for (int i = 0; i < rh; i++) {
        int Y = ry + i;
        if (Y < cy0 || Y > cy1 || Y < 0 || Y >= ch) continue;
        uint32_t c = ((i >> 2) & 1) ? C_WHITE : C_BLACK;
        if (rx >= cx0 && rx <= cx1 && rx >= 0 && rx < cw)
            back[(CY + Y) * W + CX + rx] = c;
        int xb = rx + rw - 1;
        if (xb >= cx0 && xb <= cx1 && xb >= 0 && xb < cw)
            back[(CY + Y) * W + CX + xb] = c;
    }
}

/* ---------------- BMP ---------------- */
static void wr16(uint8_t *p, uint16_t v)
{ p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

static void wr32(uint8_t *p, uint32_t v)
{ p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
  p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

static uint32_t rd32(const uint8_t *p)
{ return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
         ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }

static uint16_t rd16(const uint8_t *p)
{ return (uint16_t)(p[0] | ((uint16_t)p[1] << 8)); }

static int save_bmp(const char *path)
{
    int bpp = canvas_alpha ? 32 : 24;
    uint32_t rowsz = ((uint32_t)cw * (bpp / 8) + 3u) & ~3u;
    uint32_t total = 54 + rowsz * (uint32_t)ch;
    uint8_t *b = api->alloc(total);
    if (!b) return -1;
    memset(b, 0, total);
    b[0] = 'B'; b[1] = 'M';
    wr32(b + 2, total);
    wr32(b + 10, 54);
    wr32(b + 14, 40);
    wr32(b + 18, (uint32_t)cw);
    wr32(b + 22, (uint32_t)ch);
    wr16(b + 26, 1);
    wr16(b + 28, (uint16_t)bpp);
    wr32(b + 34, rowsz * (uint32_t)ch);

    for (int y = 0; y < ch; y++) {
        uint8_t *row = b + 54 + (uint32_t)(ch - 1 - y) * rowsz;
        for (int x = 0; x < cw; x++) {
            uint32_t c = canvas[y * cw + x];
            uint32_t rgb;
            if (canvas_alpha) {
                rgb = over(C_WHITE, c);
                row[x * 4 + 3] = (uint8_t)((c >> 24) & 255);
            } else {
                rgb = c & 0x00FFFFFFu;
            }
            row[x * (bpp / 8) + 0] = (uint8_t)(rgb & 255);
            row[x * (bpp / 8) + 1] = (uint8_t)((rgb >> 8) & 255);
            row[x * (bpp / 8) + 2] = (uint8_t)((rgb >> 16) & 255);
        }
    }
    int rc = api->fs_write_file(path, b, total);
    api->free(b);
    if (!rc) modified = 0;
    return rc;
}

static int load_bmp(const char *path)
{
    uint32_t sz = 0;
    if (api->fs_filesize(path, &sz) || sz < 54 || sz > 8u * 1024u * 1024u)
        return -1;
    uint8_t *b = api->alloc(sz);
    if (!b) return -1;
    uint32_t got = 0;
    if (api->fs_read(path, b, sz, &got) || got < 54) { api->free(b); return -1; }

    uint32_t off = rd32(b + 10);
    int32_t w = (int32_t)rd32(b + 18);
    int32_t h = (int32_t)rd32(b + 22);
    uint16_t bpp = rd16(b + 28);
    int topdown = 0;
    if (h < 0) { h = -h; topdown = 1; }
    if (w <= 0 || h <= 0 || (bpp != 24 && bpp != 32) || off >= got) {
        api->free(b); return -1;
    }
    uint32_t rowsz = ((uint32_t)w * (bpp / 8) + 3u) & ~3u;
    if (off + rowsz * (uint32_t)h > got) { api->free(b); return -1; }

    int nw = w > CW_MAX ? CW_MAX : w;
    int nh = h > CH_MAX ? CH_MAX : h;
    int has_a = (bpp == 32);
    if (canvas_new(nw, nh, has_a)) { api->free(b); return -1; }

    for (int y = 0; y < nh; y++) {
        int sy = topdown ? y : (h - 1 - y);
        const uint8_t *row = b + off + (uint32_t)sy * rowsz;
        for (int x = 0; x < nw; x++) {
            uint32_t bl = row[x * (bpp / 8) + 0];
            uint32_t gr = row[x * (bpp / 8) + 1];
            uint32_t rd = row[x * (bpp / 8) + 2];
            uint32_t al = has_a ? row[x * 4 + 3] : 255u;
            canvas[y * cw + x] = (al << 24) | (rd << 16) | (gr << 8) | bl;
        }
    }
    api->free(b);
    modified = 0;
    mark_all(); need_full = 1;
    return 0;
}

/* ---------------- палитра ---------------- */
static const uint32_t pal[32] = {
    0xFF000000, 0xFF404040, 0xFF808080, 0xFFFFFFFF,
    0xFF800000, 0xFFFF0000, 0xFFFF8080, 0xFFFFC0C0,
    0xFF804000, 0xFFFF8000, 0xFFFFC080, 0xFFFFE0C0,
    0xFF808000, 0xFFFFFF00, 0xFFFFFF80, 0xFFFFFFC0,
    0xFF008000, 0xFF00FF00, 0xFF80FF80, 0xFFC0FFC0,
    0xFF008080, 0xFF00FFFF, 0xFF80FFFF, 0xFFC0FFFF,
    0xFF000080, 0xFF0000FF, 0xFF8080FF, 0xFFC0C0FF,
    0xFF800080, 0xFFFF00FF, 0xFFFF80FF, 0xFFFFC0FF
};

/* ---------------- меню / панели ---------------- */
typedef struct { int x, w; const char *label; int act; } menu_t;
#define MA_NEW 0
#define MA_OPEN 1
#define MA_SAVE 2
#define MA_SAVEAS 3
#define MA_UNDO 4
#define MA_REDO 5
#define MA_CLEAR 6
#define MA_HELP 7
#define MA_QUIT 8

static const menu_t menu[] = {
    {   4, 44, "New",    MA_NEW },
    {  50, 48, "Open",   MA_OPEN },
    { 100, 48, "Save",   MA_SAVE },
    { 150, 62, "SaveAs", MA_SAVEAS },
    { 216, 48, "Undo",   MA_UNDO },
    { 266, 48, "Redo",   MA_REDO },
    { 316, 54, "Clear",  MA_CLEAR },
    { 374, 48, "Help",   MA_HELP },
    { 424, 48, "Quit",   MA_QUIT }
};
#define MENU_N ((int)(sizeof(menu) / sizeof(menu[0])))

static int menu_hot = -1, tool_hot = -1;

static void draw_menu(void)
{
    rect(0, 0, W, MENU_H, C_MENU);
    for (int i = 0; i < MENU_N; i++) {
        uint32_t bg = (i == menu_hot) ? C_HOT : C_BTN;
        rect(menu[i].x, 2, menu[i].w, MENU_H - 4, bg);
        text_c(menu[i].x, 4, menu[i].w, menu[i].label, C_TEXT, bg);
    }
    text(W - 250, 4, "F1 help  Esc quit", C_DIM, C_MENU);
}

static void draw_toolbar(void)
{
    rect(0, MENU_H, CX, H - MENU_H, C_PANEL);
    rect(CX - 1, MENU_H, 1, H - MENU_H, C_EDGE);
    for (int i = 0; i < T_COUNT; i++) {
        int y = 26 + i * 32;
        uint32_t bg = (i == tool) ? C_ACT : (i == tool_hot ? C_HOT : C_BTN);
        rect(2, y, 60, 30, bg);
        text_c(2, y + 1, 60, tool_key[i], C_TEXT, bg);
        text_c(2, y + 15, 60, tool_name[i], C_TEXT, bg);
    }
}

static void param_row(int y, const char *name, int val)
{
    char t[48]; t[0] = 0;
    scat(t, sizeof t, name);
    scat(t, sizeof t, " ");
    char n[12]; num_str(n, val);
    scat(t, sizeof t, n);
    text(RP_X + 6, y, t, C_TEXT, C_PANEL);
    rect(RP_X + 6, y + 17, 36, 18, C_BTN);
    text_c(RP_X + 6, y + 18, 36, "-", C_TEXT, C_BTN);
    rect(RP_X + 46, y + 17, 36, 18, C_BTN);
    text_c(RP_X + 46, y + 18, 36, "+", C_TEXT, C_BTN);
}

static void draw_right(void)
{
    rect(RP_X, MENU_H, W - RP_X, H - MENU_H, C_PANEL);
    rect(RP_X, MENU_H, 1, H - MENU_H, C_EDGE);

    text(RP_X + 6, 26, "Color", C_DIM, C_PANEL);
    rect(RP_X + 6, 42, 40, 22, fg & 0x00FFFFFFu);
    frame(RP_X + 6, 42, 40, 22, edit_bg ? C_EDGE : C_ACT);
    rect(RP_X + 50, 42, 36, 22, bg & 0x00FFFFFFu);
    frame(RP_X + 50, 42, 36, 22, edit_bg ? C_ACT : C_EDGE);

    rect(RP_X + 6, 68, 80, 16, C_BTN);
    text_c(RP_X + 6, 68, 80, "Swap", C_TEXT, C_BTN);

    for (int i = 0; i < 32; i++) {
        int cxx = RP_X + 6 + (i % 4) * 20;
        int cyy = 88 + (i / 4) * 20;
        rect(cxx, cyy, 19, 19, pal[i] & 0x00FFFFFFu);
    }

    rect(RP_X + 6, 252, 80, 18, C_BTN);
    text_c(RP_X + 6, 253, 80, "Edit...", C_TEXT, C_BTN);

    param_row(276, "Size", bsize);
    param_row(318, "Opac", bopac);
    param_row(360, "Soft", bsoft);

    text(RP_X + 6, 400, "Engine", C_DIM, C_PANEL);
    rect(RP_X + 6, 416, 80, 18, C_ACT);
    text_c(RP_X + 6, 417, 80, eng_name[engine], C_TEXT, C_ACT);

    text(RP_X + 6, 440, "Gradient", C_DIM, C_PANEL);
    rect(RP_X + 6, 456, 80, 18, C_BTN);
    text_c(RP_X + 6, 457, 80, grad_mode ? "FG>Alpha" : "FG>BG", C_TEXT, C_BTN);

    rect(RP_X + 6, 480, 80, 18, fillmode ? C_ACT : C_BTN);
    text_c(RP_X + 6, 481, 80, "Fill shape", C_TEXT, fillmode ? C_ACT : C_BTN);

    rect(RP_X + 6, 506, 80, 60, C_WHITE);
    frame(RP_X + 6, 506, 80, 60, C_EDGE);
    int r = bsize / 2; if (r > 26) r = 26;
    if (r < 1) r = 1;
    int soft = (engine == ENG_SOFT) ? bsoft : 0;
    int hard = r * (100 - soft) / 100;
    int span = r * r - hard * hard;
    if (span < 1) span = 1;
    for (int i = 0; i < 60; i++) {
        int xx = RP_X + 12 + i;
        int yy = 536 + i * 10 / 60;
        for (int dy = -r; dy <= r; dy++)
            for (int dx = -r; dx <= r; dx++) {
                int d2 = dx * dx + dy * dy;
                if (d2 > r * r) continue;
                int a = bopac * 255 / 100;
                if (d2 > hard * hard) a = a * (r * r - d2) / span;
                if (engine == ENG_SPRAY && (int)(nrand() & 255u) >= a) continue;
                int X = xx + dx, Y = yy + dy;
                if (X < RP_X + 7 || X >= RP_X + 85 || Y < 507 || Y >= 565) continue;
                uint32_t *p = &back[Y * W + X];
                *p = over(*p, ((uint32_t)a << 24) | (fg & 0x00FFFFFFu));
            }
    }
    text(RP_X + 6, 572, "Tab: engine", C_DIM, C_PANEL);
}

static void draw_status(void)
{
    rect(CX, CY + VH + 4, VW, H - CY - VH - 4, C_PANEL);
    char t[220]; t[0] = 0;
    scat(t, sizeof t, fname);
    if (modified) scat(t, sizeof t, " *");
    scat(t, sizeof t, "  ");
    char n[12];
    num_str(n, cw); scat(t, sizeof t, n);
    scat(t, sizeof t, "x");
    num_str(n, ch); scat(t, sizeof t, n);
    scat(t, sizeof t, canvas_alpha ? " RGBA  " : " RGB  ");
    scat(t, sizeof t, tool_name[tool]);
    scat(t, sizeof t, "/");
    scat(t, sizeof t, eng_name[engine]);
    scat(t, sizeof t, "  ");
    num_str(n, mx - CX); scat(t, sizeof t, n);
    scat(t, sizeof t, ",");
    num_str(n, my - CY); scat(t, sizeof t, n);
    if (sel_on) {
        scat(t, sizeof t, "  sel ");
        num_str(n, sel_w); scat(t, sizeof t, n);
        scat(t, sizeof t, "x");
        num_str(n, sel_h); scat(t, sizeof t, n);
    }
    text_clip(CX + 6, CY + VH + 8, t, C_TEXT, C_PANEL, VW - 12);
    text_clip(CX + 6, CY + VH + 28,
              "^A ^C ^X ^V  Del clear  Esc deselect  X swap  [ ] size  , . soft",
              C_DIM, C_PANEL, VW - 12);
    text_clip(CX + 6, CY + VH + 48,
              "F2 new  F3 open  F4 save  F5 save as  F6 undo  F7 redo  C curve  G grad",
              C_DIM, C_PANEL, VW - 12);
}

/* ---------------- превью фигур ---------------- */
static void draw_preview(void)
{
    if (!shape_active && curve_stage != 2) return;
    set_target_back();
    preview_mode = 1;

    if (curve_stage == 1) {
        shape_line(cvx0, cvy0, cvx1, cvy1);
    } else if (curve_stage == 2) {
        shape_curve(cvx0, cvy0, cvcx, cvcy, cvx1, cvy1);
    } else if (drawing) {
        if (tool == T_LINE) shape_line(sx0, sy0, sx1, sy1);
        else if (tool == T_RECT) shape_rect(sx0, sy0, sx1, sy1, fillmode);
        else if (tool == T_ELLI) shape_ellipse(sx0, sy0, sx1, sy1, fillmode);
        else if (tool == T_GRAD) {
            int rx0, ry0, rx1, ry1;
            grad_region(&rx0, &ry0, &rx1, &ry1);
            for (int x = rx0; x <= rx1; x++) {
                if (ry0 >= 0 && ry0 < ch) tpix(x, ry0, fg, 200);
                if (ry1 >= 0 && ry1 < ch) tpix(x, ry1, fg, 200);
            }
            for (int y = ry0; y <= ry1; y++) {
                if (rx0 >= 0 && rx0 < cw) tpix(rx0, y, fg, 200);
                if (rx1 >= 0 && rx1 < cw) tpix(rx1, y, fg, 200);
            }
            shape_line(sx0, sy0, sx1, sy1);
        }
    }
    preview_mode = 0;
    set_target_canvas();
}

/* ---------------- вывод ---------------- */
static void canvas_to_back(int x0, int y0, int x1, int y1)
{
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= cw) x1 = cw - 1;
    if (y1 >= ch) y1 = ch - 1;
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) {
            uint32_t base = canvas_alpha ? checker(x, y) : C_WHITE;
            back[(CY + y) * W + CX + x] = over(base, canvas[y * cw + x]);
        }
}

static void flush_rect(int x0, int y0, int x1, int y1)
{
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= cw) x1 = cw - 1;
    if (y1 >= ch) y1 = ch - 1;
    if (x0 > x1 || y0 > y1) return;
    canvas_to_back(x0, y0, x1, y1);
    draw_sel_clip(x0, y0, x1, y1);
    int w = x1 - x0 + 1;
    for (int y = y0; y <= y1; y++)
        api->fb_blit(CX + x0, CY + y, (uint32_t)w, 1,
                     &back[(CY + y) * W + CX + x0]);
}

/* ---------------- диалоги ---------------- */
static void msg_show(const char *t, const char *b)
{
    scpy(dlg_title, t, sizeof dlg_title);
    scpy(dlg_text, b, sizeof dlg_text);
    dlg = DLG_MSG; need_full = 1;
}

static void input_show(const char *t, const char *p, const char *init, int pend)
{
    scpy(dlg_title, t, sizeof dlg_title);
    scpy(dlg_text, p, sizeof dlg_text);
    scpy(dlg_buf, init, sizeof dlg_buf);
    dlg_len = slen(dlg_buf); dlg_pos = dlg_len;
    pending = pend; dlg = DLG_INPUT; need_full = 1;
}

static void yesno_show(const char *t, const char *b, int pend)
{
    scpy(dlg_title, t, sizeof dlg_title);
    scpy(dlg_text, b, sizeof dlg_text);
    pending = pend; dlg = DLG_YESNO; need_full = 1;
}

static void new_show(void)
{
    num_str(new_wbuf, cw); new_wlen = slen(new_wbuf);
    num_str(new_hbuf, ch); new_hlen = slen(new_hbuf);
    new_alpha = canvas_alpha;
    new_focus = 0;
    scpy(dlg_title, "New canvas", sizeof dlg_title);
    dlg = DLG_NEW; need_full = 1;
}

static void color_sync_from_rgb(void)
{ rgb2hsv(col_r, col_g, col_b, &col_h, &col_s, &col_v); }

static void color_sync_from_hsv(void)
{ hsv2rgb(col_h, col_s, col_v, &col_r, &col_g, &col_b); }

static void color_show(int want_bg)
{
    edit_bg = want_bg;
    col_save = want_bg ? bg : fg;
    uint32_t c = col_save;
    col_a = (c >> 24) & 255;
    col_r = (c >> 16) & 255;
    col_g = (c >> 8) & 255;
    col_b = c & 255;
    color_sync_from_rgb();
    col_drag = -1;
    scpy(dlg_title, want_bg ? "Background color" : "Foreground color",
         sizeof dlg_title);
    dlg = DLG_COLOR; need_full = 1;
}

static uint32_t color_current(void)
{
    return ((uint32_t)col_a << 24) | ((uint32_t)col_r << 16) |
           ((uint32_t)col_g << 8) | (uint32_t)col_b;
}

static void color_apply(void)
{
    uint32_t c = color_current();
    if (edit_bg) bg = c; else fg = c;
}

static void draw_dialog(void)
{
    if (dlg == DLG_NEW) {
        rect(ND_X, ND_Y, ND_W, ND_H, C_PANEL);
        frame(ND_X, ND_Y, ND_W, ND_H, C_EDGE);
        rect(ND_X + 1, ND_Y + 1, ND_W - 2, 20, C_BTN);
        text_c(ND_X + 1, ND_Y + 3, ND_W - 2, dlg_title, C_TEXT, C_BTN);

        text(ND_X + 20, ND_Y + 44, "Width", C_TEXT, C_PANEL);
        rect(ND_X + 120, ND_Y + 40, 110, 24, C_FIELD);
        frame(ND_X + 120, ND_Y + 40, 110, 24, new_focus == 0 ? C_ACT : C_EDGE);
        text(ND_X + 128, ND_Y + 44, new_wbuf, C_TEXT, C_FIELD);

        text(ND_X + 20, ND_Y + 78, "Height", C_TEXT, C_PANEL);
        rect(ND_X + 120, ND_Y + 74, 110, 24, C_FIELD);
        frame(ND_X + 120, ND_Y + 74, 110, 24, new_focus == 1 ? C_ACT : C_EDGE);
        text(ND_X + 128, ND_Y + 78, new_hbuf, C_TEXT, C_FIELD);

        text(ND_X + 244, ND_Y + 44, "max 640", C_DIM, C_PANEL);
        text(ND_X + 244, ND_Y + 78, "max 480", C_DIM, C_PANEL);

        static const int pw[3] = { 320, 480, 640 };
        static const int ph[3] = { 240, 360, 480 };
        for (int i = 0; i < 3; i++) {
            int bx = ND_X + 20 + i * 126;
            rect(bx, ND_Y + 112, 116, 22, C_BTN);
            char t[24]; t[0] = 0;
            char n[12];
            num_str(n, pw[i]); scat(t, sizeof t, n);
            scat(t, sizeof t, "x");
            num_str(n, ph[i]); scat(t, sizeof t, n);
            text_c(bx, ND_Y + 115, 116, t, C_TEXT, C_BTN);
        }

        rect(ND_X + 20, ND_Y + 148, 18, 18, C_FIELD);
        frame(ND_X + 20, ND_Y + 148, 18, 18, C_EDGE);
        if (new_alpha) {
            rect(ND_X + 24, ND_Y + 152, 10, 10, C_ACT);
        }
        text(ND_X + 46, ND_Y + 150, "Transparent canvas (alpha)", C_TEXT, C_PANEL);

        int by = ND_Y + ND_H - 34;
        rect(ND_X + ND_W - 190, by, 84, 24, C_BTN);
        text_c(ND_X + ND_W - 190, by + 4, 84, "OK", C_TEXT, C_BTN);
        rect(ND_X + ND_W - 96, by, 84, 24, C_BTN);
        text_c(ND_X + ND_W - 96, by + 4, 84, "Cancel", C_TEXT, C_BTN);
        return;
    }

    if (dlg == DLG_COLOR) {
        rect(CD_X, CD_Y, CD_W, CD_H, C_PANEL);
        frame(CD_X, CD_Y, CD_W, CD_H, C_EDGE);
        rect(CD_X + 1, CD_Y + 1, CD_W - 2, 20, C_BTN);
        text_c(CD_X + 1, CD_Y + 3, CD_W - 2, dlg_title, C_TEXT, C_BTN);

        rect(CD_X + CD_W - 100, CD_Y + 28, 88, 20, C_ACT);
        text_c(CD_X + CD_W - 100, CD_Y + 30, 88,
               col_mode ? "HSVA" : "RGBA", C_TEXT, C_ACT);

        static const char *lab_rgba[4] = { "R", "G", "B", "A" };
        static const char *lab_hsva[4] = { "H", "S", "V", "A" };
        int vals[4], maxs[4];
        if (col_mode == 0) {
            vals[0] = col_r; vals[1] = col_g; vals[2] = col_b; vals[3] = col_a;
            maxs[0] = 255; maxs[1] = 255; maxs[2] = 255; maxs[3] = 255;
        } else {
            vals[0] = col_h; vals[1] = col_s; vals[2] = col_v; vals[3] = col_a;
            maxs[0] = 359; maxs[1] = 100; maxs[2] = 100; maxs[3] = 255;
        }

        for (int i = 0; i < 4; i++) {
            int ry = CD_Y + 58 + i * 40;
            text(CD_X + 20, ry, (col_mode ? lab_hsva[i] : lab_rgba[i]),
                 C_TEXT, C_PANEL);
            rect(SL_X, ry, SL_W, 14, C_FIELD);
            frame(SL_X, ry, SL_W, 14, C_EDGE);
            int fillw = vals[i] * (SL_W - 2) / maxs[i];
            uint32_t barc = C_HOT;
            if (col_mode == 0 && i < 3) {
                int rr = i == 0 ? vals[0] : 0;
                int gg = i == 1 ? vals[1] : 0;
                int bb = i == 2 ? vals[2] : 0;
                barc = ((uint32_t)rr << 16) | ((uint32_t)gg << 8) | (uint32_t)bb;
            }
            rect(SL_X + 1, ry + 1, fillw, 12, barc);
            int hx = SL_X + fillw;
            rect(hx, ry - 3, 6, 20, C_TEXT);
            char n[12]; num_str(n, vals[i]);
            text(SL_X + SL_W + 10, ry, n, C_TEXT, C_PANEL);
        }

        uint32_t c = color_current();
        rect(CD_X + 380, CD_Y + 58, 70, 70, checker(0, 0));
        for (int y = 0; y < 70; y++)
            for (int x = 0; x < 70; x++)
                px(CD_X + 380 + x, CD_Y + 58 + y,
                   over(checker(x, y), c));
        frame(CD_X + 380, CD_Y + 58, 70, 70, C_EDGE);

        char t[40]; t[0] = 0;
        scat(t, sizeof t, "#");
        static const char hx[] = "0123456789ABCDEF";
        char hh[9];
        uint32_t v = c;
        for (int i = 0; i < 8; i++) hh[i] = hx[(v >> (28 - i * 4)) & 0xF];
        hh[8] = 0;
        scat(t, sizeof t, hh);
        text(CD_X + 380, CD_Y + 140, t, C_TEXT, C_PANEL);
        text(CD_X + 20, CD_Y + 228, "Drag sliders. Click mode to switch.",
             C_DIM, C_PANEL);

        int by = CD_Y + CD_H - 34;
        rect(CD_X + CD_W - 190, by, 84, 24, C_BTN);
        text_c(CD_X + CD_W - 190, by + 4, 84, "OK", C_TEXT, C_BTN);
        rect(CD_X + CD_W - 96, by, 84, 24, C_BTN);
        text_c(CD_X + CD_W - 96, by + 4, 84, "Cancel", C_TEXT, C_BTN);
        return;
    }

    int hh = (dlg == DLG_HELP) ? 300 : DLG_H;
    int yy = (H - hh) / 2;
    rect(DLG_X, yy, DLG_W, hh, C_PANEL);
    frame(DLG_X, yy, DLG_W, hh, C_EDGE);
    rect(DLG_X + 1, yy + 1, DLG_W - 2, 20, C_BTN);
    text_c(DLG_X + 1, yy + 3, DLG_W - 2, dlg_title, C_TEXT, C_BTN);

    int by = yy + hh - 34;
    if (dlg == DLG_INPUT) {
        text_clip(DLG_X + 16, yy + 34, dlg_text, C_TEXT, C_PANEL, DLG_W - 32);
        rect(DLG_X + 16, yy + 62, DLG_W - 32, 24, C_FIELD);
        frame(DLG_X + 16, yy + 62, DLG_W - 32, 24, C_EDGE);
        text_clip(DLG_X + 22, yy + 66, dlg_buf, C_TEXT, C_FIELD, DLG_W - 44);
        rect(DLG_X + 22 + dlg_pos * 8, yy + 65, 2, 18, C_HOT);
    } else {
        text_ml(DLG_X + 16, yy + 34, dlg_text, C_TEXT, C_PANEL, DLG_W - 32);
    }
    rect(DLG_OKX, by, DLG_BW, DLG_BH, C_BTN);
    text_c(DLG_OKX, by + 4, DLG_BW, "OK", C_TEXT, C_BTN);
    if (dlg == DLG_INPUT || dlg == DLG_YESNO) {
        rect(DLG_CAX, by, DLG_BW, DLG_BH, C_BTN);
        text_c(DLG_CAX, by + 4, DLG_BW, "Cancel", C_TEXT, C_BTN);
    }
}

static void render_all(void)
{
    rect(0, 0, W, H, C_DESK);
    draw_menu();
    draw_toolbar();
    draw_right();
    draw_status();
    rect(CX, CY, VW, VH, C_DESK);
    canvas_to_back(0, 0, cw - 1, ch - 1);
    draw_sel_clip(0, 0, cw - 1, ch - 1);
    draw_preview();
    frame(CX - 1, CY - 1, cw + 2, ch + 2, C_EDGE);
    if (dlg != DLG_NONE) draw_dialog();
    api->fb_blit(0, 0, W, H, back);
    cur_on = 0; cur_px = -1; cur_py = -1;
    dx0 = 1; dx1 = 0; dy0 = 1; dy1 = 0;
}

/* ---------------- курсор ---------------- */
static void cur_grab(int x, int y)
{
    for (int j = 0; j < CUR_H; j++) {
        const uint32_t *s = back + (y + j) * W + x;
        uint32_t *d = cur_patch + j * CUR_W;
        for (int i = 0; i < CUR_W; i++) d[i] = s[i];
    }
}

static void curs_present(int x, int y)
{
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x > W - CUR_W) x = W - CUR_W;
    if (y > H - CUR_H) y = H - CUR_H;
    if (cur_on && cur_px == x && cur_py == y) return;
    if (cur_on && cur_px >= 0) {
        cur_grab(cur_px, cur_py);
        api->fb_blit(cur_px, cur_py, CUR_W, CUR_H, cur_patch);
    }
    cur_grab(x, y);
    for (int j = 0; j < CUR_H; j++)
        for (int i = 0; i < CUR_W; i++) {
            char m = cur_mask[j][i];
            if (m == 'X') cur_patch[j * CUR_W + i] = C_BLACK;
            else if (m == 'W') cur_patch[j * CUR_W + i] = C_WHITE;
        }
    api->fb_blit(x, y, CUR_W, CUR_H, cur_patch);
    cur_px = x; cur_py = y; cur_on = 1;
}

/* ---------------- действия ---------------- */
static void do_save(int as)
{
    if (as || !fname[0]) {
        input_show("Save As", "BMP file path:", fname, PD_SAVEAS);
        return;
    }
    if (save_bmp(fname)) msg_show("Save", "Save failed");
    else need_full = 1;
}

static void menu_action(int a)
{
    switch (a) {
    case MA_NEW:  new_show(); break;
    case MA_OPEN: input_show("Open", "BMP file path:", fname, PD_OPEN); break;
    case MA_SAVE: do_save(0); break;
    case MA_SAVEAS: do_save(1); break;
    case MA_UNDO: do_undo(); break;
    case MA_REDO: do_redo(); break;
    case MA_CLEAR:
        yesno_show("Clear", "Clear the whole canvas?", PD_CLEAR);
        break;
    case MA_HELP:
        scpy(dlg_title, "KerPaint help", sizeof dlg_title);
        scpy(dlg_text,
             "B brush  P pencil  A spray  E eraser  S smudge\n"
             "L line  C curve  R rect  O ellipse  G gradient\n"
             "F fill  I picker  M select   (RMB = picker)\n"
             "Tab cycles ENGINE: Solid/Soft/Spray/Erase/Smudge\n"
             "Shapes, curve and gradient use that engine too\n"
             "Curve: drag chord, then move to bend, click to fix\n"
             "Gradient: drag axis; region = selection or canvas\n"
             "[ ] size   - + opacity   , . softness   X swap\n"
             "Ctrl+A/C/X/V  Del clear  Esc deselect\n"
             "Ctrl+Z undo  Ctrl+Y redo\n"
             "F2 new F3 open F4 save F5 save as F6 undo F7 redo",
             sizeof dlg_text);
        dlg = DLG_HELP; need_full = 1;
        break;
    case MA_QUIT:
        if (modified) yesno_show("Quit", "Discard changes and quit?", PD_QUIT);
        else quit_flag = 1;
        break;
    default: break;
    }
}

static void edit_line(char *b, int *len, int *pos, int max, int k)
{
    if (k == KEY_LEFT)  { if (*pos > 0) (*pos)--; return; }
    if (k == KEY_RIGHT) { if (*pos < *len) (*pos)++; return; }
    if (k == KEY_HOME)  { *pos = 0; return; }
    if (k == KEY_END)   { *pos = *len; return; }
    if (k == '\b') {
        if (*pos > 0) {
            mmove(b + *pos - 1, b + *pos, (size_t)(*len - *pos + 1));
            (*pos)--; (*len)--;
        }
        return;
    }
    if (k == KEY_DELETE) {
        if (*pos < *len) {
            mmove(b + *pos, b + *pos + 1, (size_t)(*len - *pos));
            (*len)--;
        }
        return;
    }
    if (k >= 32 && k < 127 && *len < max) {
        mmove(b + *pos + 1, b + *pos, (size_t)(*len - *pos + 1));
        b[*pos] = (char)k;
        (*pos)++; (*len)++;
    }
}

static int parse_dec(const char *s)
{
    int v = 0;
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); s++; }
    return v;
}

static void new_accept(void)
{
    int w = parse_dec(new_wbuf);
    int h = parse_dec(new_hbuf);
    dlg = DLG_NONE;
    if (canvas_new(w, h, new_alpha))
        msg_show("New", "Not enough memory for canvas");
    need_full = 1;
}

static void dialog_accept(void)
{
    int pd = pending;
    dlg = DLG_NONE; pending = PD_NONE;

    if (pd == PD_CLEAR) clear_canvas();
    else if (pd == PD_QUIT) quit_flag = 1;
    else if (pd == PD_OPEN) {
        if (dlg_buf[0]) {
            scpy(fname, dlg_buf, sizeof fname);
            if (load_bmp(fname)) msg_show("Open", "Cannot load BMP");
        }
    } else if (pd == PD_SAVEAS) {
        if (dlg_buf[0]) {
            scpy(fname, dlg_buf, sizeof fname);
            if (save_bmp(fname)) msg_show("Save", "Save failed");
        }
    }
    need_full = 1;
}

static void dialog_key(int k)
{
    if (k == KEY_ESC) {
        if (dlg == DLG_COLOR) {
            if (edit_bg) bg = col_save; else fg = col_save;
        }
        dlg = DLG_NONE; pending = PD_NONE; need_full = 1; return;
    }
    if (dlg == DLG_NEW) {
        if (k == '\t') { new_focus ^= 1; need_full = 1; return; }
        if (k == '\n' || k == '\r') { new_accept(); return; }
        if (k == ' ') { new_alpha ^= 1; need_full = 1; return; }
        if (k >= '0' && k <= '9') {
            if (new_focus == 0) {
                if (new_wlen < 3) { new_wbuf[new_wlen++] = (char)k; new_wbuf[new_wlen] = 0; }
            } else {
                if (new_hlen < 3) { new_hbuf[new_hlen++] = (char)k; new_hbuf[new_hlen] = 0; }
            }
            need_full = 1;
        }
        if (k == '\b') {
            if (new_focus == 0) { if (new_wlen) new_wbuf[--new_wlen] = 0; }
            else { if (new_hlen) new_hbuf[--new_hlen] = 0; }
            need_full = 1;
        }
        return;
    }
    if (dlg == DLG_COLOR) {
        if (k == '\n' || k == '\r') { color_apply(); dlg = DLG_NONE; need_full = 1; }
        if (k == '\t') {
            col_mode ^= 1;
            if (col_mode) color_sync_from_rgb(); else color_sync_from_hsv();
            need_full = 1;
        }
        return;
    }
    if (dlg == DLG_INPUT) {
        if (k == '\n' || k == '\r') { dialog_accept(); return; }
        edit_line(dlg_buf, &dlg_len, &dlg_pos, 120, k);
        need_full = 1;
        return;
    }
    if (k == '\n' || k == '\r' || k == 'y' || k == 'Y') dialog_accept();
}

static void color_slider_set(int idx, int x)
{
    int maxs[4];
    if (col_mode == 0) { maxs[0] = 255; maxs[1] = 255; maxs[2] = 255; maxs[3] = 255; }
    else { maxs[0] = 359; maxs[1] = 100; maxs[2] = 100; maxs[3] = 255; }
    int v = (x - SL_X) * maxs[idx] / (SL_W - 1);
    v = clampi(v, 0, maxs[idx]);
    if (idx == 3) { col_a = v; }
    else if (col_mode == 0) {
        if (idx == 0) col_r = v;
        else if (idx == 1) col_g = v;
        else col_b = v;
        color_sync_from_rgb();
    } else {
        if (idx == 0) col_h = v;
        else if (idx == 1) col_s = v;
        else col_v = v;
        color_sync_from_hsv();
    }
    color_apply();
    need_full = 1;
}

/* ---------------- ввод: холст ---------------- */
static int in_canvas(int x, int y)
{ return inside(x, y, CX, CY, cw, ch); }

static void canvas_press(int cxp, int cyp, int right)
{
    if (right || tool == T_PICK) {
        if (cxp >= 0 && cyp >= 0 && cxp < cw && cyp < ch)
            fg = canvas[cyp * cw + cxp];
        need_full = 1;
        return;
    }

    if (curve_stage == 2) {
        push_undo();
        set_target_canvas();
        shape_curve(cvx0, cvy0, cxp, cyp, cvx1, cvy1);
        curve_stage = 0;
        shape_active = 0;
        modified = 1; need_full = 1;
        return;
    }

    if (tool == T_SEL) {
        if (floating && inside(cxp, cyp, float_x, float_y, float_w, float_h)) {
            drag_sel = 1; drag_ox = cxp - float_x; drag_oy = cyp - float_y;
            return;
        }
        if (floating) { commit_float(); return; }
        if (sel_on && inside(cxp, cyp, sel_x, sel_y, sel_w, sel_h)) {
            sel_lift();
            if (floating) {
                drag_sel = 1; drag_ox = cxp - float_x; drag_oy = cyp - float_y;
            }
            return;
        }
        sel_on = 1;
        sel_x = cxp; sel_y = cyp; sel_w = 0; sel_h = 0;
        sx0 = cxp; sy0 = cyp;
        drawing = 1; shape_active = 1;
        need_full = 1;
        return;
    }

    commit_float();

    if (tool == T_FILL) {
        push_undo();
        set_target_canvas();
        flood(cxp, cyp);
        need_full = 1;
        return;
    }

    if (tool == T_CURVE) {
        cvx0 = cxp; cvy0 = cyp;
        cvx1 = cxp; cvy1 = cyp;
        curve_stage = 1;
        drawing = 1; shape_active = 1;
        need_full = 1;
        return;
    }

    if (tool >= T_LINE && tool <= T_GRAD) {
        sx0 = cxp; sy0 = cyp; sx1 = cxp; sy1 = cyp;
        drawing = 1; shape_active = 1;
        need_full = 1;
        return;
    }

    push_undo();
    drawing = 1;
    last_x = cxp; last_y = cyp;
    smudge_col = (cxp >= 0 && cyp >= 0 && cxp < cw && cyp < ch)
               ? canvas[cyp * cw + cxp] : 0xFFFFFFFFu;
    set_target_canvas();
    stamp(cxp, cyp, bsize);
    modified = 1;
}

static void canvas_move(int cxp, int cyp)
{
    if (drag_sel && floating) {
        int ox = float_x, oy = float_y;
        float_x = cxp - drag_ox;
        float_y = cyp - drag_oy;
        mark(ox - 1, oy - 1, ox + float_w, oy + float_h);
        mark(float_x - 1, float_y - 1, float_x + float_w, float_y + float_h);
        need_full = 1;
        return;
    }
    if (curve_stage == 2) {
        cvcx = cxp; cvcy = cyp;
        need_full = 1;
        return;
    }
    if (!drawing) return;

    if (tool == T_SEL) {
        sel_x = sx0; sel_y = sy0;
        sel_w = cxp - sx0; sel_h = cyp - sy0;
        sel_norm();
        need_full = 1;
        return;
    }
    if (tool == T_CURVE) {
        cvx1 = cxp; cvy1 = cyp;
        need_full = 1;
        return;
    }
    if (tool >= T_LINE && tool <= T_GRAD) {
        sx1 = cxp; sy1 = cyp;
        need_full = 1;
        return;
    }
    set_target_canvas();
    stroke_to(cxp, cyp);
    modified = 1;
}

static void canvas_release(int cxp, int cyp)
{
    if (drag_sel) { drag_sel = 0; commit_float(); return; }
    if (!drawing) return;
    drawing = 0;

    if (tool == T_SEL) { sel_norm(); shape_active = 0; need_full = 1; return; }

    if (tool == T_CURVE) {
        cvx1 = cxp; cvy1 = cyp;
        cvcx = (cvx0 + cvx1) / 2;
        cvcy = (cvy0 + cvy1) / 2;
        curve_stage = 2;
        need_full = 1;
        return;
    }

    if (tool >= T_LINE && tool <= T_GRAD) {
        push_undo();
        set_target_canvas();
        if (tool == T_LINE) shape_line(sx0, sy0, cxp, cyp);
        else if (tool == T_RECT) shape_rect(sx0, sy0, cxp, cyp, fillmode);
        else if (tool == T_ELLI) shape_ellipse(sx0, sy0, cxp, cyp, fillmode);
        else shape_gradient(sx0, sy0, cxp, cyp);
        modified = 1;
        shape_active = 0;
        need_full = 1;
    }
}

/* ---------------- ввод: интерфейс ---------------- */
static void ui_click(int x, int y)
{
    if (y < MENU_H) {
        for (int i = 0; i < MENU_N; i++)
            if (inside(x, y, menu[i].x, 2, menu[i].w, MENU_H - 4)) {
                menu_action(menu[i].act);
                return;
            }
        return;
    }
    if (x < CX) {
        for (int i = 0; i < T_COUNT; i++)
            if (inside(x, y, 2, 26 + i * 32, 60, 30)) {
                commit_float();
                curve_stage = 0; shape_active = 0;
                tool = i;
                if (i == T_BRUSH) engine = ENG_SOFT;
                else if (i == T_PENCIL) engine = ENG_SOLID;
                else if (i == T_AIR) engine = ENG_SPRAY;
                else if (i == T_ERASER) engine = ENG_ERASE;
                else if (i == T_SMUDGE) engine = ENG_SMUDGE;
                need_full = 1;
                return;
            }
        return;
    }
    if (x >= RP_X) {
        if (inside(x, y, RP_X + 6, 42, 40, 22)) { color_show(0); return; }
        if (inside(x, y, RP_X + 50, 42, 36, 22)) { color_show(1); return; }
        if (inside(x, y, RP_X + 6, 68, 80, 16)) {
            uint32_t t = fg; fg = bg; bg = t; need_full = 1; return;
        }
        for (int i = 0; i < 32; i++) {
            int cxx = RP_X + 6 + (i % 4) * 20;
            int cyy = 88 + (i / 4) * 20;
            if (inside(x, y, cxx, cyy, 19, 19)) {
                uint32_t c = (fg & 0xFF000000u) | (pal[i] & 0x00FFFFFFu);
                if (edit_bg) bg = c; else fg = c;
                need_full = 1; return;
            }
        }
        if (inside(x, y, RP_X + 6, 252, 80, 18)) { color_show(edit_bg); return; }
        if (inside(x, y, RP_X + 6, 293, 36, 18)) { if (bsize > 1) bsize--; need_full = 1; return; }
        if (inside(x, y, RP_X + 46, 293, 36, 18)) { if (bsize < 64) bsize++; need_full = 1; return; }
        if (inside(x, y, RP_X + 6, 335, 36, 18)) { if (bopac > 5) bopac -= 5; need_full = 1; return; }
        if (inside(x, y, RP_X + 46, 335, 36, 18)) { if (bopac < 100) bopac += 5; need_full = 1; return; }
        if (inside(x, y, RP_X + 6, 377, 36, 18)) { if (bsoft > 0) bsoft -= 10; need_full = 1; return; }
        if (inside(x, y, RP_X + 46, 377, 36, 18)) { if (bsoft < 100) bsoft += 10; need_full = 1; return; }
        if (inside(x, y, RP_X + 6, 416, 80, 18)) {
            engine = (engine + 1) % ENG_COUNT; need_full = 1; return;
        }
        if (inside(x, y, RP_X + 6, 456, 80, 18)) { grad_mode ^= 1; need_full = 1; return; }
        if (inside(x, y, RP_X + 6, 480, 80, 18)) { fillmode ^= 1; need_full = 1; return; }
        return;
    }
}

static void on_click(int x, int y, int right)
{
    if (dlg == DLG_NEW) {
        if (inside(x, y, ND_X + 120, ND_Y + 40, 110, 24)) { new_focus = 0; need_full = 1; return; }
        if (inside(x, y, ND_X + 120, ND_Y + 74, 110, 24)) { new_focus = 1; need_full = 1; return; }
        for (int i = 0; i < 3; i++) {
            if (inside(x, y, ND_X + 20 + i * 126, ND_Y + 112, 116, 22)) {
                static const int pw[3] = { 320, 480, 640 };
                static const int ph[3] = { 240, 360, 480 };
                num_str(new_wbuf, pw[i]); new_wlen = slen(new_wbuf);
                num_str(new_hbuf, ph[i]); new_hlen = slen(new_hbuf);
                need_full = 1; return;
            }
        }
        if (inside(x, y, ND_X + 20, ND_Y + 148, 240, 18)) { new_alpha ^= 1; need_full = 1; return; }
        int by = ND_Y + ND_H - 34;
        if (inside(x, y, ND_X + ND_W - 190, by, 84, 24)) { new_accept(); return; }
        if (inside(x, y, ND_X + ND_W - 96, by, 84, 24)) { dlg = DLG_NONE; need_full = 1; }
        return;
    }
    if (dlg == DLG_COLOR) {
        if (inside(x, y, CD_X + CD_W - 100, CD_Y + 28, 88, 20)) {
            col_mode ^= 1;
            if (col_mode) color_sync_from_rgb(); else color_sync_from_hsv();
            need_full = 1; return;
        }
        for (int i = 0; i < 4; i++) {
            int ry = CD_Y + 58 + i * 40;
            if (inside(x, y, SL_X, ry - 3, SL_W, 20)) {
                col_drag = i;
                color_slider_set(i, x);
                return;
            }
        }
        int by = CD_Y + CD_H - 34;
        if (inside(x, y, CD_X + CD_W - 190, by, 84, 24)) {
            color_apply(); dlg = DLG_NONE; need_full = 1; return;
        }
        if (inside(x, y, CD_X + CD_W - 96, by, 84, 24)) {
            if (edit_bg) bg = col_save; else fg = col_save;
            dlg = DLG_NONE; need_full = 1; return;
        }
        return;
    }
    if (dlg != DLG_NONE) {
        int hh = (dlg == DLG_HELP) ? 300 : DLG_H;
        int yy = (H - hh) / 2;
        int by = yy + hh - 34;
        if (inside(x, y, DLG_OKX, by, DLG_BW, DLG_BH)) { dialog_accept(); return; }
        if ((dlg == DLG_INPUT || dlg == DLG_YESNO) &&
            inside(x, y, DLG_CAX, by, DLG_BW, DLG_BH)) {
            dlg = DLG_NONE; pending = PD_NONE; need_full = 1;
        }
        return;
    }
    if (in_canvas(x, y)) { canvas_press(x - CX, y - CY, right); return; }
    if (!right) ui_click(x, y);
}

static void set_tool(int t)
{
    commit_float();
    curve_stage = 0; shape_active = 0;
    tool = t;
    if (t == T_BRUSH) engine = ENG_SOFT;
    else if (t == T_PENCIL) engine = ENG_SOLID;
    else if (t == T_AIR) engine = ENG_SPRAY;
    else if (t == T_ERASER) engine = ENG_ERASE;
    else if (t == T_SMUDGE) engine = ENG_SMUDGE;
    need_full = 1;
}

static void shell_key(int k)
{
    if (k == KEY_ESC) {
        if (curve_stage) { curve_stage = 0; shape_active = 0; need_full = 1; return; }
        if (floating) { commit_float(); return; }
        if (sel_on) { sel_on = 0; need_full = 1; return; }
        menu_action(MA_QUIT);
        return;
    }
    if (k == '\t') { engine = (engine + 1) % ENG_COUNT; need_full = 1; return; }
    if (k == 0x01) { sel_on = 1; sel_x = 0; sel_y = 0; sel_w = cw; sel_h = ch; tool = T_SEL; need_full = 1; return; }
    if (k == 0x03) { sel_copy(0); return; }
    if (k == 0x18) { sel_copy(1); return; }
    if (k == 0x16) { sel_paste(); return; }
    if (k == 0x1A) { do_undo(); return; }
    if (k == 0x19) { do_redo(); return; }
    if (k == 0x13) { do_save(0); return; }
    if (k == KEY_DELETE) { sel_delete(); return; }

    if (k == '[') { if (bsize > 1) bsize--; need_full = 1; return; }
    if (k == ']') { if (bsize < 64) bsize++; need_full = 1; return; }
    if (k == '-') { if (bopac > 5) bopac -= 5; need_full = 1; return; }
    if (k == '+' || k == '=') { if (bopac < 100) bopac += 5; need_full = 1; return; }
    if (k == ',') { if (bsoft > 0) bsoft -= 10; need_full = 1; return; }
    if (k == '.') { if (bsoft < 100) bsoft += 10; need_full = 1; return; }
    if (k == 'x' || k == 'X') { uint32_t t = fg; fg = bg; bg = t; need_full = 1; return; }

    if (k >= KEY_F1 && k <= KEY_F7) {
        static const int fmap[7] = { MA_HELP, MA_NEW, MA_OPEN, MA_SAVE,
                                     MA_SAVEAS, MA_UNDO, MA_REDO };
        menu_action(fmap[k - KEY_F1]);
        return;
    }
    if (k == 'b' || k == 'B') { set_tool(T_BRUSH); return; }
    if (k == 'p' || k == 'P') { set_tool(T_PENCIL); return; }
    if (k == 'a' || k == 'A') { set_tool(T_AIR); return; }
    if (k == 'e' || k == 'E') { set_tool(T_ERASER); return; }
    if (k == 's' || k == 'S') { set_tool(T_SMUDGE); return; }
    if (k == 'l' || k == 'L') { set_tool(T_LINE); return; }
    if (k == 'c' || k == 'C') { set_tool(T_CURVE); return; }
    if (k == 'r' || k == 'R') { set_tool(T_RECT); return; }
    if (k == 'o' || k == 'O') { set_tool(T_ELLI); return; }
    if (k == 'g' || k == 'G') { set_tool(T_GRAD); return; }
    if (k == 'f' || k == 'F') { set_tool(T_FILL); return; }
    if (k == 'i' || k == 'I') { set_tool(T_PICK); return; }
    if (k == 'm' || k == 'M') { set_tool(T_SEL); return; }
}

/* ---------------- главный цикл ---------------- */
static void main_loop(void)
{
    while (!quit_flag) {
        int k = api->poll_key ? api->poll_key() : -1;
        if (k >= 0) {
            if (dlg != DLG_NONE) dialog_key(k);
            else shell_key(k);
        }

        int32_t nx, ny; uint32_t nb;
        if (api->mouse_poll && api->mouse_poll(&nx, &ny, &nb)) {
            mx = nx; my = ny; mb = (int)nb;
            int mh = -1, th = -1;
            if (dlg == DLG_NONE) {
                if (my < MENU_H)
                    for (int i = 0; i < MENU_N; i++)
                        if (inside(mx, my, menu[i].x, 2, menu[i].w, MENU_H - 4)) mh = i;
                if (mx < CX)
                    for (int i = 0; i < T_COUNT; i++)
                        if (inside(mx, my, 2, 26 + i * 32, 60, 30)) th = i;
            }
            if (mh != menu_hot || th != tool_hot) {
                menu_hot = mh; tool_hot = th; need_full = 1;
            }
            if (dlg == DLG_COLOR && col_drag >= 0 && (mb & 1))
                color_slider_set(col_drag, clampi(mx, SL_X, SL_X + SL_W - 1));
            if (dlg == DLG_NONE && (mb & 3) && in_canvas(mx, my))
                canvas_move(mx - CX, my - CY);
            else if (dlg == DLG_NONE && curve_stage == 2)
                canvas_move(mx - CX, my - CY);
        }

        if ((mb & 1) && !(prev_mb & 1)) on_click(mx, my, 0);
        if ((mb & 2) && !(prev_mb & 2)) on_click(mx, my, 1);
        if (!(mb & 1) && (prev_mb & 1)) {
            col_drag = -1;
            if (dlg == DLG_NONE && drawing) canvas_release(mx - CX, my - CY);
            drag_sel = 0;
        }
        prev_mb = mb;

        if (need_full) { render_all(); need_full = 0; }
        else if (dx0 <= dx1 && dy0 <= dy1) {
            flush_rect(dx0, dy0, dx1, dy1);
            dx0 = 1; dx1 = 0; dy0 = 1; dy1 = 0;
            cur_on = 0; cur_px = -1;
        }

        curs_present(mx, my);
        if (api->idle) api->idle();
    }
}

/* ---------------- вход ---------------- */
PROGRAM_ENTRY void prog_main(kapi_t *a)
{
    api = a;
    if (!api) return;

    if (api->version < 11 || !api->gfx_set_mode || !api->fb_blit ||
        !api->alloc || !api->font8x16 || !api->fs_write_file) {
        if (api->printf) api->printf("paint: requires API v11\n");
        return;
    }

    font = api->font8x16();
    back = api->alloc(W * H * 4);
    if (!font || !back) {
        if (back) api->free(back);
        api->printf("paint: no memory / font\n");
        return;
    }

    if (api->gfx_set_mode(W, H, 32) != 0) {
        api->free(back);
        api->printf("paint: mode failed\n");
        return;
    }
    if (api->mouse_bounds) api->mouse_bounds(W, H);

    if (canvas_new(640, 480, 0)) {
        api->free(back);
        api->gfx_text_mode();
        api->printf("paint: no canvas memory\n");
        return;
    }

    if (api->arg && api->arg[0]) {
        scpy(fname, api->arg, sizeof fname);
        load_bmp(fname);
    }

    set_target_canvas();
    mx = CX + cw / 2; my = CY + ch / 2;
    dx0 = 1; dx1 = 0; dy0 = 1; dy1 = 0;
    need_full = 1;

    main_loop();

    free_snaps();
    if (clipbuf) api->free(clipbuf);
    if (floatbuf) api->free(floatbuf);
    if (fill_stack) api->free(fill_stack);
    api->free(canvas);
    api->free(back);
    api->gfx_text_mode();
}