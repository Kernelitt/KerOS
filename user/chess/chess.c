#include <stdint.h>
#include <stddef.h>
#include <kernel/kapi.h>
#include <kernel/keys.h>

/* ---------------- геометрия ---------------- */
#define W 800
#define H 600
#define TOP_H 24

#define SQ_SZ 64
#define BRD_W (SQ_SZ * 8) /* 512 */
#define BRD_H (SQ_SZ * 8) /* 512 */
#define BRD_X 36
#define BRD_Y 44

#define PANEL_X (BRD_X + BRD_W + 24)
#define PANEL_W (W - PANEL_X - 20)

#define CUR_W 12
#define CUR_H 18

static uint32_t cur_patch[CUR_W * CUR_H];
static int cur_px = -1, cur_py = -1;
static int cur_on;

/* X = чёрный контур, W = белое тело, . = прозрачно */
static const char cur_mask[CUR_H][CUR_W + 1] = {
    "X...........",
    "XX..........",
    "XWX.........",
    "XWWX........",
    "XWWWX.......",
    "XWWWWX......",
    "XWWWWWX.....",
    "XWWWWWWX....",
    "XWWWWWWWX...",
    "XWWWWWWWWX..",
    "XWWWWWWWWWX.",
    "XWWWWWXXXXX.",
    "XWWXWWX.....",
    "XWXXWWWX....",
    "XX..XWWWX...",
    "X....XWWWX..",
    "......XWWX..",
    ".......XX..."
};

/* ---------------- палитра ---------------- */
#define C_BG      0x00182838u
#define C_TOP     0x00203848u
#define C_EDGE    0x0080C0E0u
#define C_PANEL   0x00103058u
#define C_TEXT    0x00D8E8F8u
#define C_DIM     0x0090A8C0u
#define C_ACC     0x0060C0E0u
#define C_BTN     0x0000A8A8u
#define C_BTNTX   0x00001020u

#define C_SQ_L    0x00E6D5B8u
#define C_SQ_D    0x009E7B56u
#define C_SEL     0x0040B060u
#define C_LAST    0x00C8C050u
#define C_HINT    0x00308848u
#define C_CHECK   0x00D83030u

#define C_W_FILL  0x00F8F8FFu
#define C_W_EDGE  0x00181820u
#define C_B_FILL  0x00242834u
#define C_B_EDGE  0x00D8E0F0u

/* ---------------- память/строки ---------------- */
void *memset(void *d, int c, size_t n)
{ unsigned char *p = d; while (n--) *p++ = (unsigned char)c; return d; }

void *memcpy(void *d, const void *s, size_t n)
{ unsigned char *a = d; const unsigned char *b = s; while (n--) *a++ = *b++; return d; }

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

static void scat(char *d, const char *s, int max)
{ int n = slen(d); if (n < max - 1) scpy(d + n, s, max - n); }

static int iabs(int x) { return x < 0 ? -x : x; }

/* ---------------- состояние системы ---------------- */
static kapi_t *api;
static const uint8_t *font;
static uint32_t *back;

static int need_redraw = 1;
static int quit_flag = 0;

static int mx = W / 2, my = H / 2, mb = 0, prev_mb = 0;
static int hot_btn = -1;

/* ---------------- примитивы графики ---------------- */
static void px(int x, int y, uint32_t c)
{ if (x >= 0 && y >= 0 && x < W && y < H) back[y * W + x] = c; }

static void rect(int x, int y, int w, int h, uint32_t c)
{ for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) px(x + i, y + j, c); }

static void frame(int x, int y, int w, int h, uint32_t c)
{
    rect(x, y, w, 1, c);
    rect(x, y + h - 1, w, 1, c);
    rect(x, y, 1, h, c);
    rect(x + w - 1, y, 1, h, c);
}

static void frect(int x, int y, int w, int h, uint32_t fill, uint32_t edge)
{
    rect(x, y, w, h, fill);
    frame(x, y, w, h, edge);
}

static void circle(int cx, int cy, int r, uint32_t fill, uint32_t edge)
{
    int r2 = r * r;
    int re2 = (r - 1) * (r - 1);
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            int d2 = dx * dx + dy * dy;
            if (d2 <= r2) {
                px(cx + dx, cy + dy, (d2 >= re2) ? edge : fill);
            }
        }
    }
}

static void trap(int cx, int y, int w_top, int w_bot, int h, uint32_t fill, uint32_t edge)
{
    if (h <= 0) return;
    for (int j = 0; j < h; j++) {
        int cur_w = w_top + (w_bot - w_top) * j / h;
        int x0 = cx - cur_w / 2;
        for (int i = 0; i < cur_w; i++) {
            int is_edge = (j == 0 || j == h - 1 || i == 0 || i == cur_w - 1);
            px(x0 + i, y + j, is_edge ? edge : fill);
        }
    }
}

static void ch(int x, int y, char c, uint32_t fg, uint32_t bg, int transp)
{
    if (!font) return;
    const uint8_t *g = font + (uint32_t)(uint8_t)c * 32u;
    for (int j = 0; j < 16; j++) {
        uint8_t bits = g[j];
        for (int i = 0; i < 8; i++) {
            if (bits & (0x80u >> i)) px(x + i, y + j, fg);
            else if (!transp) px(x + i, y + j, bg);
        }
    }
}

static void text(int x, int y, const char *s, uint32_t fg, uint32_t bg)
{ if (!s) return; while (*s) { ch(x, y, *s++, fg, bg, 0); x += 8; } }

static void text_t(int x, int y, const char *s, uint32_t fg)
{ if (!s) return; while (*s) { ch(x, y, *s++, fg, 0, 1); x += 8; } }

static void text_c(int x, int y, int w, const char *s, uint32_t fg, uint32_t bg)
{
    int tw = slen(s) * 8;
    int tx = x + (w - tw) / 2;
    if (tx < x + 2) tx = x + 2;
    text(tx, y, s, fg, bg);
}

static int inside(int px_, int py_, int x, int y, int w, int h)
{ return px_ >= x && px_ < x + w && py_ >= y && py_ < y + h; }

/* ---------------- курсор ---------------- */
static void cur_clamp(int *x, int *y)
{
    if (*x < 0) *x = 0;
    if (*y < 0) *y = 0;
    if (*x > W - CUR_W) *x = W - CUR_W;
    if (*y > H - CUR_H) *y = H - CUR_H;
}

static void cur_grab(int x, int y)
{
    for (int j = 0; j < CUR_H; j++) {
        const uint32_t *src = back + (y + j) * W + x;
        uint32_t *dst = cur_patch + j * CUR_W;
        for (int i = 0; i < CUR_W; i++)
            dst[i] = src[i];
    }
}

static void curs_erase(void)
{
    if (!cur_on || cur_px < 0)
        return;
    cur_grab(cur_px, cur_py);
    api->fb_blit(cur_px, cur_py, CUR_W, CUR_H, cur_patch);
    cur_on = 0;
}

static void curs_reset(void)
{
    cur_on = 0;
    cur_px = -1;
    cur_py = -1;
}

static void curs_present(int x, int y)
{
    cur_clamp(&x, &y);

    if (cur_on && cur_px == x && cur_py == y)
        return;

    curs_erase();
    cur_grab(x, y);

    for (int j = 0; j < CUR_H; j++)
        for (int i = 0; i < CUR_W; i++) {
            char m = cur_mask[j][i];
            if (m == 'X') cur_patch[j * CUR_W + i] = 0x00000000u;
            else if (m == 'W') cur_patch[j * CUR_W + i] = 0x00FFFFFFu;
        }

    api->fb_blit(x, y, CUR_W, CUR_H, cur_patch);

    cur_px = x;
    cur_py = y;
    cur_on = 1;
}

/* ---------------- логика шахмат ---------------- */
enum { EMPTY = 0, PAWN, KNIGHT, BISHOP, ROOK, QUEEN, KING };
enum { WHITE = 1, BLACK = 2 };

typedef struct {
    int8_t b[8][8];      /* >0 белые, <0 черные */
    int turn;            /* WHITE или BLACK */
    int castle;          /* биты: 1=WK, 2=WQ, 4=BK, 8=BQ */
    int ep_r, ep_c;      /* цель для взятия на проходе (-1 если нет) */
    int last_r1, last_c1, last_r2, last_c2;
    char move_str[10];   /* запись хода, сделавшего это состояние */
} game_t;

static game_t G;
#define HIST_MAX 64
static game_t hist[HIST_MAX];
static int hist_n = 0;
static int total_plies = 0;

static int sel_r = -1, sel_c = -1;
static uint8_t valid_moves[8][8];
static int promo_active = 0;
static int promo_r1, promo_c1, promo_r2, promo_c2;

static int game_status = 0; /* 0=игра, 1=шах, 2=мат, 3=пат */
static char status_msg[40];

static int piece_color(int p) { return p > 0 ? WHITE : (p < 0 ? BLACK : 0); }
static int piece_type(int p)  { return iabs(p); }
static int in_brd(int r, int c) { return r >= 0 && r < 8 && c >= 0 && c < 8; }

static void push_hist(void)
{
    if (hist_n < HIST_MAX) {
        hist[hist_n++] = G;
    } else {
        for (int i = 1; i < HIST_MAX; i++) hist[i - 1] = hist[i];
        hist[HIST_MAX - 1] = G;
    }
    total_plies++;
}

static void pop_hist(void)
{
    if (hist_n > 0) {
        G = hist[--hist_n];
        if (total_plies > 0) total_plies--;
        sel_r = -1; sel_c = -1;
        promo_active = 0;
    }
}

/* Проверка, атакована ли клетка (r, c) фигурами цвета by_color */
static int is_attacked(const game_t *st, int r, int c, int by_color)
{
    int sign = (by_color == WHITE) ? 1 : -1;

    /* Пешки */
    int pr = r + sign;
    if (in_brd(pr, c - 1) && st->b[pr][c - 1] == sign * PAWN) return 1;
    if (in_brd(pr, c + 1) && st->b[pr][c + 1] == sign * PAWN) return 1;

    /* Кони */
    static const int kn[8][2] = {{-2,-1},{-2,1},{-1,-2},{-1,2},{1,-2},{1,2},{2,-1},{2,1}};
    for (int i = 0; i < 8; i++) {
        int nr = r + kn[i][0], nc = c + kn[i][1];
        if (in_brd(nr, nc) && st->b[nr][nc] == sign * KNIGHT) return 1;
    }

    /* Король */
    for (int dr = -1; dr <= 1; dr++) {
        for (int dc = -1; dc <= 1; dc++) {
            if (!dr && !dc) continue;
            int nr = r + dr, nc = c + dc;
            if (in_brd(nr, nc) && st->b[nr][nc] == sign * KING) return 1;
        }
    }

    /* Ладья / Ферзь (прямые) */
    static const int d4[4][2] = {{-1,0},{1,0},{0,-1},{0,1}};
    for (int d = 0; d < 4; d++) {
        int nr = r + d4[d][0], nc = c + d4[d][1];
        while (in_brd(nr, nc)) {
            int p = st->b[nr][nc];
            if (p != EMPTY) {
                if (p == sign * ROOK || p == sign * QUEEN) return 1;
                break;
            }
            nr += d4[d][0]; nc += d4[d][1];
        }
    }

    /* Слон / Ферзь (диагонали) */
    static const int x4[4][2] = {{-1,-1},{-1,1},{1,-1},{1,1}};
    for (int d = 0; d < 4; d++) {
        int nr = r + x4[d][0], nc = c + x4[d][1];
        while (in_brd(nr, nc)) {
            int p = st->b[nr][nc];
            if (p != EMPTY) {
                if (p == sign * BISHOP || p == sign * QUEEN) return 1;
                break;
            }
            nr += x4[d][0]; nc += x4[d][1];
        }
    }

    return 0;
}

static int in_check(const game_t *st, int color)
{
    int king = (color == WHITE) ? KING : -KING;
    int opp  = (color == WHITE) ? BLACK : WHITE;
    for (int r = 0; r < 8; r++) {
        for (int c = 0; c < 8; c++) {
            if (st->b[r][c] == king)
return is_attacked(st, r, c, opp);
}
}
return 0;
}
/* Применение хода к состоянию без проверки легальности */
static void apply_move_raw(game_t *st, int r1, int c1, int r2, int c2, int promo_piece)
{
int p = st->b[r1][c1];
int pt = piece_type(p);
int col = piece_color(p);
int sign = (col == WHITE) ? 1 : -1;
int is_cap = (st->b[r2][c2] != EMPTY) || (pt == PAWN && r2 == st->ep_r && c2 == st->ep_c);
/* Формирование записи хода */
char ms[10];
int mi = 0;
if (pt == KING && iabs(c2 - c1) == 2) {
if (c2 == 6) { scpy(ms, "O-O", sizeof ms); mi = 3; }
else         { scpy(ms, "O-O-O", sizeof ms); mi = 5; }
} else {
static const char pchar[] = " PNBRQK";
if (pt != PAWN) {
ms[mi++] = pchar[pt];
ms[mi++] = (char)('a' + c1);
ms[mi++] = (char)('8' - r1);
if (is_cap) ms[mi++] = 'x';
} else if (is_cap) {
ms[mi++] = (char)('a' + c1);
ms[mi++] = 'x';
}
ms[mi++] = (char)('a' + c2);
ms[mi++] = (char)('8' - r2);
if (pt == PAWN && (r2 == 0 || r2 == 7)) {
int pp = promo_piece ? promo_piece : QUEEN;
ms[mi++] = '=';
ms[mi++] = pchar[pp];
}
ms[mi] = 0;
}
scpy(st->move_str, ms, sizeof st->move_str);
/* Взятие на проходе */
if (pt == PAWN && r2 == st->ep_r && c2 == st->ep_c) {
st->b[r1][c2] = EMPTY;
}
/* Сброс en passant */
st->ep_r = -1; st->ep_c = -1;
if (pt == PAWN && iabs(r2 - r1) == 2) {
st->ep_r = (r1 + r2) / 2;
st->ep_c = c1;
}
/* Рокировка (перемещение ладьи) */
if (pt == KING && iabs(c2 - c1) == 2) {
if (c2 == 6) { st->b[r1][5] = st->b[r1][7]; st->b[r1][7] = EMPTY; }
if (c2 == 2) { st->b[r1][3] = st->b[r1][0]; st->b[r1][0] = EMPTY; }
}
/* Обновление флагов рокировки */
if (pt == KING) {
if (col == WHITE) st->castle &= ~3;
else st->castle &= ~12;
}
if ((r1 == 7 && c1 == 7) || (r2 == 7 && c2 == 7)) st->castle &= ~1;
if ((r1 == 7 && c1 == 0) || (r2 == 7 && c2 == 0)) st->castle &= ~2;
if ((r1 == 0 && c1 == 7) || (r2 == 0 && c2 == 7)) st->castle &= ~4;
if ((r1 == 0 && c1 == 0) || (r2 == 0 && c2 == 0)) st->castle &= ~8;
/* Перемещение фигуры */
st->b[r2][c2] = (int8_t)p;
st->b[r1][c1] = EMPTY;
/* Превращение пешки */
if (pt == PAWN && (r2 == 0 || r2 == 7)) {
st->b[r2][c2] = (int8_t)(sign * (promo_piece ? promo_piece : QUEEN));
}
st->last_r1 = r1; st->last_c1 = c1;
st->last_r2 = r2; st->last_c2 = c2;
st->turn = (col == WHITE) ? BLACK : WHITE;
}
/* Проверка, что ход не оставляет короля под шахом */
static int test_legal(const game_t *st, int r1, int c1, int r2, int c2)
{
game_t tmp = *st;
int col = piece_color(tmp.b[r1][c1]);
apply_move_raw(&tmp, r1, c1, r2, c2, QUEEN);
return !in_check(&tmp, col);
}
/* Генерация легальных ходов для фигуры на (r, c) */
static int gen_moves_for(const game_t *st, int r, int c, uint8_t out[8][8])
{
memset(out, 0, 64);
int p = st->b[r][c];
int col = piece_color(p);
if (!col || col != st->turn) return 0;
int pt = piece_type(p);
int opp = (col == WHITE) ? BLACK : WHITE;
int cnt = 0;
if (pt == PAWN) {
int dir = (col == WHITE) ? -1 : 1;
int start_r = (col == WHITE) ? 6 : 1;
if (in_brd(r + dir, c) && st->b[r + dir][c] == EMPTY) {
if (test_legal(st, r, c, r + dir, c)) { out[r + dir][c] = 1; cnt++; }
if (r == start_r && st->b[r + 2 * dir][c] == EMPTY) {
if (test_legal(st, r, c, r + 2 * dir, c)) { out[r + 2 * dir][c] = 1; cnt++; }
}
}
for (int dc = -1; dc <= 1; dc += 2) {
int nr = r + dir, nc = c + dc;
if (!in_brd(nr, nc)) continue;
if (piece_color(st->b[nr][nc]) == opp || (nr == st->ep_r && nc == st->ep_c)) {
if (test_legal(st, r, c, nr, nc)) { out[nr][nc] = 1; cnt++; }
}
}
} else if (pt == KNIGHT) {
static const int kn[8][2] = {{-2,-1},{-2,1},{-1,-2},{-1,2},{1,-2},{1,2},{2,-1},{2,1}};
for (int i = 0; i < 8; i++) {
int nr = r + kn[i][0], nc = c + kn[i][1];
if (in_brd(nr, nc) && piece_color(st->b[nr][nc]) != col) {
if (test_legal(st, r, c, nr, nc)) { out[nr][nc] = 1; cnt++; }
}
}
} else if (pt == KING) {
for (int dr = -1; dr <= 1; dr++) {
for (int dc = -1; dc <= 1; dc++) {
if (!dr && !dc) continue;
int nr = r + dr, nc = c + dc;
if (in_brd(nr, nc) && piece_color(st->b[nr][nc]) != col) {
if (test_legal(st, r, c, nr, nc)) { out[nr][nc] = 1; cnt++; }
}
}
}
if (!in_check(st, col)) {
int row = (col == WHITE) ? 7 : 0;
int k_bit = (col == WHITE) ? 1 : 4;
int q_bit = (col == WHITE) ? 2 : 8;
if (r == row && c == 4) {
if ((st->castle & k_bit) && st->b[row][5] == EMPTY && st->b[row][6] == EMPTY &&
!is_attacked(st, row, 5, opp) && !is_attacked(st, row, 6, opp)) {
out[row][6] = 1; cnt++;
}
if ((st->castle & q_bit) && st->b[row][1] == EMPTY && st->b[row][2] == EMPTY && st->b[row][3] == EMPTY &&
!is_attacked(st, row, 3, opp) && !is_attacked(st, row, 2, opp)) {
out[row][2] = 1; cnt++;
}
}
}
} else {
static const int dirs[8][2] = {{-1,0},{1,0},{0,-1},{0,1},{-1,-1},{-1,1},{1,-1},{1,1}};
int s = (pt == BISHOP) ? 4 : 0;
int e = (pt == ROOK) ? 4 : 8;
for (int d = s; d < e; d++) {
int nr = r + dirs[d][0], nc = c + dirs[d][1];
while (in_brd(nr, nc)) {
int tc = piece_color(st->b[nr][nc]);
if (tc == col) break;
if (test_legal(st, r, c, nr, nc)) { out[nr][nc] = 1; cnt++; }
if (tc == opp) break;
nr += dirs[d][0]; nc += dirs[d][1];
}
}
}
return cnt;
}
static void update_game_state(void)
{
uint8_t tmp[8][8];
int total_moves = 0;
for (int r = 0; r < 8; r++) {
for (int c = 0; c < 8; c++) {
if (piece_color(G.b[r][c]) == G.turn) {
total_moves += gen_moves_for(&G, r, c, tmp);
}
}
}
int chk = in_check(&G, G.turn);
if (total_moves == 0) {
if (chk) {
game_status = 2;
scpy(status_msg, G.turn == WHITE ? "CHECKMATE! Black wins" : "CHECKMATE! White wins", sizeof status_msg);
if (G.move_str[0] && slen(G.move_str) < 8) scat(G.move_str, "#", sizeof G.move_str);
} else {
game_status = 3;
scpy(status_msg, "STALEMATE! Draw", sizeof status_msg);
}
} else if (chk) {
game_status = 1;
scpy(status_msg, G.turn == WHITE ? "White is in CHECK!" : "Black is in CHECK!", sizeof status_msg);
if (G.move_str[0] && slen(G.move_str) < 8) scat(G.move_str, "+", sizeof G.move_str);
} else {
game_status = 0;
scpy(status_msg, G.turn == WHITE ? "White to move" : "Black to move", sizeof status_msg);
}
}
static void game_init(void)
{
memset(&G, 0, sizeof G);
static const int back_row[8] = {ROOK, KNIGHT, BISHOP, QUEEN, KING, BISHOP, KNIGHT, ROOK};
for (int c = 0; c < 8; c++) {
G.b[0][c] = (int8_t)(-back_row[c]);
G.b[1][c] = -PAWN;
G.b[6][c] = PAWN;
G.b[7][c] = (int8_t)back_row[c];
}
G.turn = WHITE;
G.castle = 15;
G.ep_r = -1; G.ep_c = -1;
G.last_r1 = -1;
hist_n = 0;
total_plies = 0;
sel_r = -1; sel_c = -1;
promo_active = 0;
update_game_state();
}
/* ---------------- отрисовка фигур из примитивов ---------------- */
static void draw_piece(int x, int y, int p)
{
if (p == EMPTY) return;
int col = piece_color(p);
int pt  = piece_type(p);
uint32_t f = (col == WHITE) ? C_W_FILL : C_B_FILL;
uint32_t e = (col == WHITE) ? C_W_EDGE : C_B_EDGE;
int cx = x + SQ_SZ / 2;
/* Общий пьедестал для всех фигур */
frect(cx - 18, y + 50, 36, 6, f, e);
frect(cx - 14, y + 46, 28, 5, f, e);
switch (pt) {
case PAWN:
trap(cx, y + 29, 10, 22, 18, f, e);
frect(cx - 9, y + 26, 18, 4, f, e);
circle(cx, y + 19, 8, f, e);
break;
case ROOK:
trap(cx, y + 20, 16, 22, 27, f, e);
frect(cx - 13, y + 16, 26, 5, f, e);
frect(cx - 13, y + 10, 6, 7, f, e);
frect(cx - 3,  y + 10, 6, 7, f, e);
frect(cx + 7,  y + 10, 6, 7, f, e);
break;
case KNIGHT:
trap(cx + 2, y + 32, 16, 24, 15, f, e);
/* Шея и голова коня */
trap(cx + 1, y + 16, 14, 18, 18, f, e);
frect(cx - 13, y + 14, 18, 10, f, e);
frect(cx - 15, y + 18, 8, 6, f, e);
/* Ухо (опущено на 3 пикселя вниз) и грива */
trap(cx + 4, y + 11, 2, 7, 7, f, e);
rect(cx + 7, y + 16, 3, 16, e);
/* Глаз */
rect(cx - 6, y + 17, 2, 2, e);
break;
case BISHOP:
trap(cx, y + 26, 12, 22, 21, f, e);
frect(cx - 10, y + 24, 20, 4, f, e);
circle(cx, y + 17, 8, f, e);
circle(cx, y + 7, 3, f, e);
for (int k = 0; k < 6; k++) px(cx + k - 1, y + 14 + k, e);
break;
case QUEEN:
trap(cx, y + 21, 13, 24, 26, f, e);
frect(cx - 12, y + 18, 24, 4, f, e);
trap(cx - 10, y + 10, 2, 6, 9, f, e);
trap(cx - 5,  y + 8,  2, 6, 11, f, e);
trap(cx,      y + 7,  2, 6, 12, f, e);
trap(cx + 5,  y + 8,  2, 6, 11, f, e);
trap(cx + 10, y + 10, 2, 6, 9, f, e);
circle(cx - 10, y + 9, 2, f, e);
circle(cx,      y + 6, 2, f, e);
circle(cx + 10, y + 9, 2, f, e);
break;
case KING:
trap(cx, y + 20, 14, 24, 27, f, e);
frect(cx - 13, y + 17, 26, 4, f, e);
trap(cx, y + 11, 20, 14, 7, f, e);
frect(cx - 2, y + 3, 4, 10, f, e);
frect(cx - 5, y + 5, 10, 4, f, e);
break;
}
}
/* ---------------- отрисовка интерфейса ---------------- */
static void draw_board(void)
{
frame(BRD_X - 4, BRD_Y - 4, BRD_W + 8, BRD_H + 8, C_EDGE);
rect(BRD_X - 3, BRD_Y - 3, BRD_W + 6, BRD_H + 6, C_TOP);
int chk_w = in_check(&G, WHITE);
int chk_b = in_check(&G, BLACK);
for (int r = 0; r < 8; r++) {
for (int c = 0; c < 8; c++) {
int sx = BRD_X + c * SQ_SZ;
int sy = BRD_Y + r * SQ_SZ;
uint32_t sq_col = ((r + c) & 1) ? C_SQ_D : C_SQ_L;
if (G.last_r1 >= 0 && ((r == G.last_r1 && c == G.last_c1) || (r == G.last_r2 && c == G.last_c2)))
sq_col = C_LAST;
if (r == sel_r && c == sel_c)
sq_col = C_SEL;
if ((chk_w && G.b[r][c] == KING) || (chk_b && G.b[r][c] == -KING))
sq_col = C_CHECK;
rect(sx, sy, SQ_SZ, SQ_SZ, sq_col);
if (sel_r >= 0 && valid_moves[r][c]) {
if (G.b[r][c] != EMPTY || (r == G.ep_r && c == G.ep_c && piece_type(G.b[sel_r][sel_c]) == PAWN)) {
frame(sx + 2, sy + 2, SQ_SZ - 4, SQ_SZ - 4, C_HINT);
frame(sx + 3, sy + 3, SQ_SZ - 6, SQ_SZ - 6, C_HINT);
} else {
circle(sx + SQ_SZ / 2, sy + SQ_SZ / 2, 8, C_HINT, C_W_EDGE);
}
}
draw_piece(sx, sy, G.b[r][c]);
}
}
for (int i = 0; i < 8; i++) {
char f_lbl[2] = { (char)('a' + i), 0 };
char r_lbl[2] = { (char)('8' - i), 0 };
text_t(BRD_X + i * SQ_SZ + 28, BRD_Y + BRD_H + 8, f_lbl, C_DIM);
text_t(BRD_X - 18, BRD_Y + i * SQ_SZ + 24, r_lbl, C_DIM);
}
}
static void draw_button(int idx, int x, int y, int w, int h, const char *lbl)
{
uint32_t bg = (hot_btn == idx) ? C_ACC : C_BTN;
frect(x, y, w, h, bg, C_EDGE);
text_c(x, y + (h - 16) / 2, w, lbl, C_BTNTX, bg);
}
static void int_to_str(int v, char *out)
{
char t[12];
int n = 0, i = 0;
if (v <= 0) { out[0] = '0'; out[1] = 0; return; }
while (v > 0) { t[n++] = (char)('0' + (v % 10)); v /= 10; }
while (n > 0) out[i++] = t[--n];
out[i] = 0;
}
static void draw_history_box(int x, int y, int w, int h)
{
text_t(x, y, "Last moves:", C_ACC);
int by = y + 20;
int bh = h - 20;
frect(x, by, w, bh, C_BG, C_EDGE);
if (total_plies == 0) {
text_c(x, by + (bh - 16) / 2, w, "No moves yet", C_DIM, C_BG);
return;
}
/* Собираем указатели на все доступные в буфере полуходы (до HIST_MAX + 1) */
const char *plies[HIST_MAX + 1];
int cnt = 0;
for (int i = 1; i < hist_n; i++) {
plies[cnt++] = hist[i].move_str;
}
if (G.move_str[0]) {
plies[cnt++] = G.move_str;
}
int first_ply = total_plies - cnt; /* 0-based глобальный индекс plies[0] */
int first_pair = first_ply / 2;
int last_pair  = (total_plies - 1) / 2;
int max_rows   = (bh - 10) / 18;
int start_pair = last_pair - max_rows + 1;
if (start_pair < first_pair) start_pair = first_pair;
int ry = by + 6;
for (int p = start_pair; p <= last_pair; p++) {
char line[36];
char num[12];
int_to_str(p + 1, num);
scpy(line, num, sizeof line);
scat(line, ". ", sizeof line);
int w_idx = p * 2 - first_ply;
int b_idx = p * 2 + 1 - first_ply;
if (w_idx >= 0 && w_idx < cnt) {
scat(line, plies[w_idx], sizeof line);
} else {
scat(line, "...", sizeof line);
}
while (slen(line) < 13) scat(line, " ", sizeof line);
if (b_idx >= 0 && b_idx < cnt) {
scat(line, plies[b_idx], sizeof line);
}
uint32_t col = (p == last_pair) ? C_ACC : C_TEXT;
text(x + 8, ry, line, col, C_BG);
ry += 18;
}
}
static void draw_panel(void)
{
int x = PANEL_X, y = BRD_Y - 4, w = PANEL_W, h = BRD_H + 8;
frect(x, y, w, h, C_PANEL, C_EDGE);
/* Индикатор очереди хода */
rect(x + 1, y + 1, w - 2, 24, C_TOP);
text_c(x, y + 5, w, "GAME STATUS", C_ACC, C_TOP);
int box_y = y + 36;
frect(x + 14, box_y, w - 28, 64, C_BG, C_EDGE);
uint32_t st_col = (game_status == 2) ? C_CHECK : (game_status == 1 ? C_LAST : C_TEXT);
text_c(x + 14, box_y + 12, w - 28, status_msg, st_col, C_BG);
char move_num[24] = "Move: ";
char num[12];
int_to_str(total_plies / 2 + 1, num);
scat(move_num, num, sizeof move_num);
text_c(x + 14, box_y + 38, w - 28, move_num, C_DIM, C_BG);
/* Кнопки управления */
draw_button(0, x + 14, y + 114, w - 28, 30, "New Game (N)");
draw_button(1, x + 14, y + 152, w - 28, 30, "Undo Move (U)");
draw_button(2, x + 14, y + 190, w - 28, 30, "Quit (Esc)");
/* Блок последних ходов */
draw_history_box(x + 14, y + 234, w - 28, h - 248);
}
static void draw_promo_dialog(void)
{
int dw = 320, dh = 130;
int dx = BRD_X + (BRD_W - dw) / 2;
int dy = BRD_Y + (BRD_H - dh) / 2;
frect(dx, dy, dw, dh, C_TOP, C_ACC);
text_c(dx, dy + 10, dw, "Promote pawn to:", C_TEXT, C_TOP);
static const int opts[4] = { QUEEN, ROOK, BISHOP, KNIGHT };
int sign = (G.turn == WHITE) ? 1 : -1;
for (int i = 0; i < 4; i++) {
int bx = dx + 16 + i * 74;
int by = dy + 42;
uint32_t bg = inside(mx, my, bx, by, SQ_SZ, SQ_SZ) ? C_SEL : C_SQ_L;
frect(bx, by, SQ_SZ, SQ_SZ, bg, C_EDGE);
draw_piece(bx, by, sign * opts[i]);
}
}
static void render_all(void)
{
rect(0, 0, W, H, C_BG);
rect(0, 0, W, TOP_H, C_TOP);
text(12, 4, "KerOS Chess", C_ACC, C_TOP);
text(W - 220, 4, "LMB: move   RMB: cancel", C_DIM, C_TOP);
rect(0, TOP_H - 1, W, 1, C_EDGE);
draw_board();
draw_panel();
if (promo_active) draw_promo_dialog();
api->fb_blit(0, 0, W, H, back);
curs_reset();
}
/* ---------------- обработка ввода ---------------- */
static void finish_move(int r1, int c1, int r2, int c2, int promo_piece)
{
push_hist();
apply_move_raw(&G, r1, c1, r2, c2, promo_piece);
sel_r = -1; sel_c = -1;
promo_active = 0;
update_game_state();
need_redraw = 1;
}
static void on_click(int x, int y, int btn)
{
if (btn == 2) {
if (sel_r >= 0 && !promo_active) {
sel_r = -1; sel_c = -1;
need_redraw = 1;
}
return;
}
if (promo_active) {
int dw = 320, dh = 130;
int dx = BRD_X + (BRD_W - dw) / 2;
int dy = BRD_Y + (BRD_H - dh) / 2;
static const int opts[4] = { QUEEN, ROOK, BISHOP, KNIGHT };
for (int i = 0; i < 4; i++) {
int bx = dx + 16 + i * 74;
int by = dy + 42;
if (inside(x, y, bx, by, SQ_SZ, SQ_SZ)) {
finish_move(promo_r1, promo_c1, promo_r2, promo_c2, opts[i]);
return;
}
}
return;
}
int px_base = PANEL_X + 14, pw = PANEL_W - 28, py_base = BRD_Y - 4;
if (inside(x, y, px_base, py_base + 114, pw, 30)) { game_init(); need_redraw = 1; return; }
if (inside(x, y, px_base, py_base + 152, pw, 30)) { pop_hist(); update_game_state(); need_redraw = 1; return; }
if (inside(x, y, px_base, py_base + 190, pw, 30)) { quit_flag = 1; return; }
if (game_status >= 2) return;
if (inside(x, y, BRD_X, BRD_Y, BRD_W, BRD_H)) {
int c = (x - BRD_X) / SQ_SZ;
int r = (y - BRD_Y) / SQ_SZ;
if (sel_r >= 0 && valid_moves[r][c]) {
int pt = piece_type(G.b[sel_r][sel_c]);
if (pt == PAWN && (r == 0 || r == 7)) {
promo_active = 1;
promo_r1 = sel_r; promo_c1 = sel_c;
promo_r2 = r; promo_c2 = c;
need_redraw = 1;
} else {
finish_move(sel_r, sel_c, r, c, 0);
}
return;
}
if (piece_color(G.b[r][c]) == G.turn) {
sel_r = r; sel_c = c;
gen_moves_for(&G, r, c, valid_moves);
need_redraw = 1;
} else if (sel_r >= 0) {
sel_r = -1; sel_c = -1;
need_redraw = 1;
}
}
}
static void on_key(int k)
{
if (promo_active) {
if (k == '1' || k == 'q' || k == 'Q') finish_move(promo_r1, promo_c1, promo_r2, promo_c2, QUEEN);
else if (k == '2' || k == 'r' || k == 'R') finish_move(promo_r1, promo_c1, promo_r2, promo_c2, ROOK);
else if (k == '3' || k == 'b' || k == 'B') finish_move(promo_r1, promo_c1, promo_r2, promo_c2, BISHOP);
else if (k == '4' || k == 'n' || k == 'N') finish_move(promo_r1, promo_c1, promo_r2, promo_c2, KNIGHT);
return;
}
if (k == KEY_ESC) { quit_flag = 1; return; }
if (k == 'n' || k == 'N') { game_init(); need_redraw = 1; return; }
if (k == 'u' || k == 'U') { pop_hist(); update_game_state(); need_redraw = 1; return; }
}
/* ---------------- главный цикл ---------------- */
static void main_loop(void)
{
while (!quit_flag) {
int k = api->poll_key ? api->poll_key() : -1;
if (k >= 0) on_key(k);
int32_t nx, ny;
uint32_t nb;
if (api->mouse_poll && api->mouse_poll(&nx, &ny, &nb)) {
int old_mx = mx, old_my = my;
mx = nx; my = ny; mb = (int)nb;
int hot = -1;
int px_base = PANEL_X + 14, pw = PANEL_W - 28, py_base = BRD_Y - 4;
if (inside(mx, my, px_base, py_base + 114, pw, 30)) hot = 0;
else if (inside(mx, my, px_base, py_base + 152, pw, 30)) hot = 1;
else if (inside(mx, my, px_base, py_base + 190, pw, 30)) hot = 2;
if (hot != hot_btn || (promo_active && (old_mx != mx || old_my != my))) {
hot_btn = hot;
need_redraw = 1;
}
}
if ((mb & 1) && !(prev_mb & 1)) on_click(mx, my, 1);
if ((mb & 2) && !(prev_mb & 2)) on_click(mx, my, 2);
prev_mb = mb;
if (need_redraw) { render_all(); need_redraw = 0; }
curs_present(mx, my);
if (api->idle) api->idle();
}
}
/* ---------------- точка входа ---------------- */
PROGRAM_ENTRY void prog_main(kapi_t *a)
{
api = a;
if (!api) return;
if (api->version < 11 || !api->gfx_set_mode || !api->fb_blit ||
!api->alloc || !api->font8x16) {
if (api->printf) api->printf("chess: requires API v11\n");
return;
}
font = api->font8x16();
if (!font) return;
back = api->alloc(W * H * 4);
if (!back) return;
if (api->gfx_set_mode(W, H, 32) != 0) {
api->free(back);
return;
}
if (api->mouse_bounds) api->mouse_bounds(W, H);
game_init();
need_redraw = 1;
main_loop();
api->free(back);
api->gfx_text_mode();
}