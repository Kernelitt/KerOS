/* KerOS Commander - монолитная графическая оболочка в стиле Norton Commander */
#include <stdint.h>
#include <stddef.h>
#include <kernel/kapi.h>
#include <kernel/fsent.h>
#include <kernel/keys.h>

/* ---------------- геометрия ---------------- */
#define W 800
#define H 600
#define TOP_H   20
#define PNL_Y   22
#define PNL_H  492
#define PNL_W  396
#define PNL_LX   2
#define PNL_RX 402
#define HEAD_H  20
#define FOOT_H  18
#define ROW_H   18
#define CMD_Y  518
#define CMD_H   24
#define BAR_Y  548
#define BAR_H   26
#define HINT_Y 580
#define BAR_N   10
#define BAR_W   (W / BAR_N)

#define MAXENT 256
#define CMD_MAX 200

#define DLG_W 560
#define DLG_H 200
#define DLG_X ((W - DLG_W) / 2)
#define DLG_Y ((H - DLG_H) / 2)
#define DLG_BTN_Y (DLG_Y + DLG_H - 36)
#define DLG_BTN_W 84
#define DLG_BTN_H 24
#define DLG_OK_X  (DLG_X + DLG_W - 200)
#define DLG_CA_X  (DLG_X + DLG_W - 104)

#define VW_X 40
#define VW_Y 30
#define VW_W 720
#define VW_H 540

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
#define C_DESK    0x00182838u
#define C_TOP     0x00203848u
#define C_PNL     0x00103878u
#define C_EDGE_A  0x0080C0E0u
#define C_EDGE_I  0x00406090u
#define C_HEAD_A  0x002060B0u
#define C_HEAD_I  0x00184070u
#define C_TEXT    0x00D8E8F8u
#define C_DIM     0x0090A8C0u
#define C_DIR     0x00FFE070u
#define C_EXEC    0x0080F090u
#define C_MARK    0x00FFC040u
#define C_SEL     0x0000A8A8u
#define C_SELTX   0x00001020u
#define C_CMD     0x00081828u
#define C_BAR     0x00203848u
#define C_BTN     0x0000A8A8u
#define C_BTNTX   0x00001020u
#define C_BTNUM   0x00102030u
#define C_ACC     0x0060C0E0u
#define C_DLG     0x00204060u
#define C_DLGEG   0x0080C0E0u
#define C_FIELD   0x00081828u
#define C_WARN    0x00FF8060u

/* ---------------- память/строки ---------------- */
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

static void scat(char *d, const char *s, int max)
{ int n = slen(d); if (n < max - 1) scpy(d + n, s, max - n); }

static int scmp(const char *a, const char *b)
{ while (*a && *a == *b) { a++; b++; }
  return (int)(unsigned char)*a - (int)(unsigned char)*b; }

static int seq(const char *a, const char *b) { return scmp(a, b) == 0; }

static void num_str(char *out, uint32_t v)
{
    char t[12]; int n = 0, i = 0;
    if (!v) { out[0] = '0'; out[1] = 0; return; }
    while (v) { t[n++] = (char)('0' + v % 10); v /= 10; }
    while (n > 0) out[i++] = t[--n];
    out[i] = 0;
}

/* ---------------- состояние ---------------- */
static kapi_t *api;
static const uint8_t *font;
static uint32_t *back;

typedef struct {
    char path[256];
    fs_entry_t *e;
    unsigned char mark[MAXENT];
    int count, sel, top, x;
} panel_t;

static panel_t P[2];
static int act;
static int need_redraw = 1;
static int quit_flag;

static char cmd[CMD_MAX + 1];
static int cmd_len, cmd_pos;

static int mx, my, mb, prev_mb;
static int bar_hot = -1;


/* диалоги */
#define DLG_NONE 0
#define DLG_INPUT 1
#define DLG_YESNO 2
#define DLG_MSG 3
#define DLG_HELP 4
#define DLG_VIEW 5
static int dlg;
static int pending;
#define PD_NONE 0
#define PD_COPY 1
#define PD_MOVE 2
#define PD_DEL  3
#define PD_MKDIR 4
#define PD_REBOOT 5
#define PD_OFF    6
static char dlg_title[80];
static char dlg_text[300];
static char dlg_buf[200];
static int dlg_len, dlg_pos;

static char *view_buf;
static uint32_t view_len;
static int view_top;
static char view_title[160];

/* ассоциации */
#define ASSOC_MAX 40
typedef struct { char ext[12]; char prog[128]; } assoc_t;
static assoc_t assoc[ASSOC_MAX];
static int assoc_n;

/* ---------------- примитивы ---------------- */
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

static void ch(int x, int y, char c, uint32_t fg, uint32_t bg)
{
    if (!font) return;
    const uint8_t *g = font + (uint32_t)(uint8_t)c * 32u;
    for (int j = 0; j < 16; j++) {
        uint8_t bits = g[j];
        for (int i = 0; i < 8; i++)
            px(x + i, y + j, (bits & (0x80u >> i)) ? fg : bg);
    }
}

static void text(int x, int y, const char *s, uint32_t fg, uint32_t bg)
{ if (!s) return; while (*s) { ch(x, y, *s++, fg, bg); x += 8; } }

static void text_clip(int x, int y, const char *s, uint32_t fg, uint32_t bg, int mw)
{
    if (!s) return;
    int x0 = x;
    while (*s && (x - x0) + 8 <= mw) { ch(x, y, *s++, fg, bg); x += 8; }
}

static void text_c(int x, int y, int w, const char *s, uint32_t fg, uint32_t bg)
{
    int tw = slen(s) * 8;
    int tx = x + (w - tw) / 2;
    if (tx < x + 2) tx = x + 2;
    text_clip(tx, y, s, fg, bg, w - 4);
}

static void text_ml(int x, int y, const char *s, uint32_t fg, uint32_t bg, int mw)
{
    char line[128];
    int n = 0;
    while (*s) {
        if (*s == '\n') { line[n] = 0; text_clip(x, y, line, fg, bg, mw); y += 18; n = 0; }
        else if (n < 126) line[n++] = *s;
        s++;
    }
    line[n] = 0;
    if (n) text_clip(x, y, line, fg, bg, mw);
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

/* Копируем кусок чистого back в плотный патч (шаг = CUR_W) */
static void cur_grab(int x, int y)
{
    for (int j = 0; j < CUR_H; j++) {
        const uint32_t *src = back + (y + j) * W + x;
        uint32_t *dst = cur_patch + j * CUR_W;
        for (int i = 0; i < CUR_W; i++)
            dst[i] = src[i];
    }
}

/* Стереть курсор: вывести незамазанный кусок back */
static void curs_erase(void)
{
    if (!cur_on || cur_px < 0)
        return;
    cur_grab(cur_px, cur_py);
    api->fb_blit(cur_px, cur_py, CUR_W, CUR_H, cur_patch);
    cur_on = 0;
}

/* После полной перерисовки экрана курсора на экране уже нет */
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

/* ---------------- пути и панели ---------------- */
static void path_join(char *out, int max, const char *dir, const char *name)
{
    char t[256];
    scpy(t, dir, sizeof t);
    int n = slen(t);
    if (n > 0 && t[n - 1] != '/') scat(t, "/", sizeof t);
    scat(t, name, sizeof t);
    scpy(out, t, max);
}

static void path_parent(char *p)
{
    if (seq(p, "/")) return;
    int n = slen(p);
    while (n > 0 && p[n - 1] == '/') n--;
    while (n > 1 && p[n - 1] != '/') n--;
    p[n] = 0;
    if (!p[0]) { p[0] = '/'; p[1] = 0; }
}

static int rows_vis(void) { return (PNL_H - HEAD_H - 4 - FOOT_H) / ROW_H; }

static void pnl_scroll(panel_t *p)
{
    int v = rows_vis();
    if (p->sel < p->top) p->top = p->sel;
    if (p->sel >= p->top + v) p->top = p->sel - v + 1;
    if (p->top < 0) p->top = 0;
}

static int ent_rank(const fs_entry_t *e)
{
    if (e->name[0] == '.' && e->name[1] == '.' && !e->name[2]) return 0;
    return (e->type == FS_TYPE_DIR) ? 1 : 2;
}

static int ent_less(const fs_entry_t *a, const fs_entry_t *b)
{
    int ra = ent_rank(a), rb = ent_rank(b);
    if (ra != rb) return ra < rb;
    return scmp(a->name, b->name) < 0;
}

static void pnl_load(panel_t *p)
{
    int n = api->fs_list(p->path, p->e, MAXENT);
    if (n < 0) { p->path[0] = '/'; p->path[1] = 0; n = api->fs_list(p->path, p->e, MAXENT); }
    if (n < 0) n = 0;

    int m = 0;
    for (int i = 0; i < n; i++) {
        if (p->e[i].name[0] == '.' && !p->e[i].name[1]) continue;
        if (m != i) p->e[m] = p->e[i];
        m++;
    }
    n = m;

    for (int i = 1; i < n; i++) {
        fs_entry_t t = p->e[i];
        int j = i - 1;
        while (j >= 0 && ent_less(&t, &p->e[j])) { p->e[j + 1] = p->e[j]; j--; }
        p->e[j + 1] = t;
    }

    p->count = n;
    if (p->sel >= n) p->sel = n ? n - 1 : 0;
    if (p->sel < 0) p->sel = 0;
    for (int i = 0; i < MAXENT; i++) p->mark[i] = 0;
    pnl_scroll(p);
}

static int marked_count(panel_t *p)
{ int c = 0; for (int i = 0; i < p->count; i++) if (p->mark[i]) c++; return c; }

/* ---------------- ассоциации ---------------- */
static void assoc_set(const char *ext, const char *prog)
{
    for (int i = 0; i < assoc_n; i++)
        if (seq(assoc[i].ext, ext)) { scpy(assoc[i].prog, prog, 128); return; }
    if (assoc_n >= ASSOC_MAX) return;
    scpy(assoc[assoc_n].ext, ext, 12);
    scpy(assoc[assoc_n].prog, prog, 128);
    assoc_n++;
}

static void assoc_defaults(void)
{
    assoc_n = 0;
    assoc_set("kex", "@exec");
    assoc_set("txt", "@edit");
    assoc_set("asm", "@edit");
    assoc_set("inc", "@edit");
    assoc_set("shl", "@edit");
    assoc_set("cfg", "@edit");
    assoc_set("log", "@edit");
    assoc_set("md",  "@edit");
    assoc_set("c",   "@edit");
    assoc_set("h",   "@edit");
    assoc_set("bmp", "@paint");
}

static void ext_of(const char *name, char *out)
{
    int n = slen(name), dot = -1;
    for (int i = 0; i < n; i++) if (name[i] == '.') dot = i;
    if (dot < 0 || dot == n - 1) { out[0] = 0; return; }
    int j = 0;
    for (int i = dot + 1; name[i] && j < 11; i++) {
        char c = name[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        out[j++] = c;
    }
    out[j] = 0;
}

static void assoc_load(void)
{
    assoc_defaults();
    uint32_t sz = 0;
    if (!api->fs_filesize || api->fs_filesize("/system/assoc.cfg", &sz)) return;
    if (!sz || sz > 16384) return;
    char *buf = api->alloc(sz + 1);
    if (!buf) return;
    uint32_t got = 0;
    if (api->fs_read("/system/assoc.cfg", buf, sz, &got) == 0) {
        buf[got] = 0;
        char *p = buf;
        while (*p) {
            char *s = p;
            while (*p && *p != '\n') p++;
            if (*p) *p++ = 0;
            while (*s == ' ' || *s == '\t' || *s == '\r') s++;
            if (!*s || *s == '#') continue;
            char *eq = s;
            while (*eq && *eq != '=') eq++;
            if (!*eq) continue;
            *eq = 0;
            char *e = s + slen(s);
            while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r')) *--e = 0;
            char *v = eq + 1;
            while (*v == ' ' || *v == '\t') v++;
            char *ve = v + slen(v);
            while (ve > v && (ve[-1] == ' ' || ve[-1] == '\t' || ve[-1] == '\r')) *--ve = 0;
            if (s[0] && v[0]) assoc_set(s, v);
        }
    }
    api->free(buf);
}

static const char *assoc_find(const char *name)
{
    char e[12];
    ext_of(name, e);
    for (int i = 0; i < assoc_n; i++)
        if (seq(assoc[i].ext, e)) return assoc[i].prog;
    return "@edit";
}

/* ---------------- отрисовка ---------------- */
static const char *bar_lbl[BAR_N] = {
    "Help", "Reload", "View", "Edit", "Copy", "Move", "MkDir", "Del", "Reboot", "Off"
};

static void draw_top(void)
{
    rect(0, 0, W, TOP_H, C_TOP);
    text(8, 2, "KerOS Commander", C_ACC, C_TOP);
    text(W - 200, 2, "Tab: panels  F1: help", C_DIM, C_TOP);
    rect(0, TOP_H - 1, W, 1, C_EDGE_I);
}

static void draw_panel(int i)
{
    panel_t *p = &P[i];
    int x = p->x, y = PNL_Y, w = PNL_W, h = PNL_H;
    int on = (i == act);

    rect(x, y, w, h, C_PNL);
    frame(x, y, w, h, on ? C_EDGE_A : C_EDGE_I);
    rect(x + 1, y + 1, w - 2, HEAD_H, on ? C_HEAD_A : C_HEAD_I);
    text_c(x + 1, y + 3, w - 2, p->path, C_TEXT, on ? C_HEAD_A : C_HEAD_I);

    int top = y + HEAD_H + 2;
    int v = rows_vis();

    for (int r = 0; r < v; r++) {
        int idx = p->top + r;
        if (idx >= p->count) break;
        int ry = top + r * ROW_H;
        fs_entry_t *e = &p->e[idx];
        int selected = (idx == p->sel);
        uint32_t bg = C_PNL, fg;

        if (selected && on) { bg = C_SEL; fg = C_SELTX; }
        else if (p->mark[idx]) fg = C_MARK;
        else if (e->type == FS_TYPE_DIR) fg = C_DIR;
        else {
            char ex[12]; ext_of(e->name, ex);
            fg = seq(ex, "bin") ? C_EXEC : C_TEXT;
        }

        if (selected && on) rect(x + 2, ry, w - 4, ROW_H, bg);
        else if (selected) rect(x + 2, ry, 2, ROW_H, C_ACC);

        if (p->mark[idx]) ch(x + 5, ry + 1, '*', selected && on ? C_SELTX : C_MARK, bg);
        text_clip(x + 14, ry + 1, e->name, fg, bg, w - 110);

        char sz[16];
        if (e->type == FS_TYPE_DIR) scpy(sz, "<DIR>", sizeof sz);
        else num_str(sz, e->size);
        int sw = slen(sz) * 8;
        text(x + w - 10 - sw, ry + 1, sz, fg, bg);
    }

    int fy = y + h - FOOT_H - 1;
    rect(x + 1, fy, w - 2, FOOT_H, C_HEAD_I);
    if (p->count > 0 && p->sel < p->count) {
        fs_entry_t *e = &p->e[p->sel];
        char info[96];
        scpy(info, e->name, sizeof info);
        scat(info, "  ", sizeof info);
        char sz[16];
        if (e->type == FS_TYPE_DIR) scpy(sz, "DIR", sizeof sz);
        else num_str(sz, e->size);
        scat(info, sz, sizeof info);
        int mc = marked_count(p);
        if (mc) { char m[16]; num_str(m, (uint32_t)mc); scat(info, "  marked:", sizeof info); scat(info, m, sizeof info); }
        text_clip(x + 8, fy + 1, info, C_TEXT, C_HEAD_I, w - 16);
    } else {
        text(x + 8, fy + 1, "empty", C_DIM, C_HEAD_I);
    }
}

static void draw_cmd(void)
{
    rect(0, CMD_Y, W, CMD_H, C_CMD);
    frame(0, CMD_Y, W, CMD_H, C_EDGE_I);
    text(6, CMD_Y + 4, "args>", C_ACC, C_CMD);
    text_clip(54, CMD_Y + 4, cmd, C_TEXT, C_CMD, W - 70);
    int cx = 54 + cmd_pos * 8;
    if (cx < W - 10) rect(cx, CMD_Y + 3, 2, 18, C_ACC);
}

static void draw_bar(void)
{
    rect(0, BAR_Y - 2, W, BAR_H + 4, C_BAR);
    for (int i = 0; i < BAR_N; i++) {
        int x = i * BAR_W;
        uint32_t bg = (i == bar_hot) ? C_ACC : C_BTN;
        rect(x + 1, BAR_Y, BAR_W - 2, BAR_H, bg);
        rect(x + 3, BAR_Y + 3, 20, BAR_H - 6, C_BTNUM);
        char n[4];
        num_str(n, (uint32_t)(i + 1));
        text_c(x + 3, BAR_Y + 5, 20, n, C_TEXT, C_BTNUM);
        text_clip(x + 27, BAR_Y + 5, bar_lbl[i], C_BTNTX, bg, BAR_W - 30);
    }
    text(8, HINT_Y, "Enter: open/run   Ins: mark", C_DIM, C_DESK);
}

static void draw_buttons(int ok, int cancel)
{
    if (ok) {
        rect(DLG_OK_X, DLG_BTN_Y, DLG_BTN_W, DLG_BTN_H, C_BTN);
        text_c(DLG_OK_X, DLG_BTN_Y + 4, DLG_BTN_W, "OK", C_BTNTX, C_BTN);
    }
    if (cancel) {
        rect(DLG_CA_X, DLG_BTN_Y, DLG_BTN_W, DLG_BTN_H, C_BTN);
        text_c(DLG_CA_X, DLG_BTN_Y + 4, DLG_BTN_W, "Cancel", C_BTNTX, C_BTN);
    }
}

static void draw_dialog(void)
{
    rect(DLG_X, DLG_Y, DLG_W, DLG_H, C_DLG);
    frame(DLG_X, DLG_Y, DLG_W, DLG_H, C_DLGEG);
    rect(DLG_X + 1, DLG_Y + 1, DLG_W - 2, HEAD_H, C_HEAD_A);
    text_c(DLG_X + 1, DLG_Y + 3, DLG_W - 2, dlg_title, C_TEXT, C_HEAD_A);

    if (dlg == DLG_INPUT) {
        text_clip(DLG_X + 16, DLG_Y + 36, dlg_text, C_TEXT, C_DLG, DLG_W - 32);
        int fx = DLG_X + 16, fy = DLG_Y + 66, fw = DLG_W - 32;
        rect(fx, fy, fw, 24, C_FIELD);
        frame(fx, fy, fw, 24, C_ACC);
        text_clip(fx + 6, fy + 4, dlg_buf, C_TEXT, C_FIELD, fw - 12);
        rect(fx + 6 + dlg_pos * 8, fy + 3, 2, 18, C_ACC);
        draw_buttons(1, 1);
    } else if (dlg == DLG_HELP) {
        text_ml(DLG_X + 16, DLG_Y + 34, dlg_text, C_TEXT, C_DLG, DLG_W - 32);
        draw_buttons(1, 0);
    } else {
        text_ml(DLG_X + 16, DLG_Y + 40, dlg_text, C_TEXT, C_DLG, DLG_W - 32);
        draw_buttons(1, dlg == DLG_YESNO);
    }
}

static void draw_view(void)
{
    rect(VW_X, VW_Y, VW_W, VW_H, C_DLG);
    frame(VW_X, VW_Y, VW_W, VW_H, C_DLGEG);
    rect(VW_X + 1, VW_Y + 1, VW_W - 2, HEAD_H, C_HEAD_A);
    text_clip(VW_X + 8, VW_Y + 3, view_title, C_TEXT, C_HEAD_A, VW_W - 16);

    uint32_t pos = 0;
    int line = 0;
    while (pos < view_len && line < view_top) { if (view_buf[pos] == '\n') line++; pos++; }

    int y = VW_Y + HEAD_H + 4;
    while (pos < view_len && y + 16 < VW_Y + VW_H - 22) {
        uint32_t s = pos;
        while (pos < view_len && view_buf[pos] != '\n') pos++;
        int len = (int)(pos - s);
        char tmp[128];
        int n = len > 86 ? 86 : len;
        for (int i = 0; i < n; i++) {
            char c = view_buf[s + (uint32_t)i];
            tmp[i] = (c >= 32 && c < 127) ? c : '.';
        }
        tmp[n] = 0;
        text(VW_X + 8, y, tmp, C_TEXT, C_DLG);
        y += 16;
        if (pos < view_len) pos++;
    }
    text(VW_X + 8, VW_Y + VW_H - 18, "Up/Down/PgUp/PgDn  Esc: close", C_DIM, C_DLG);
}

static void render_all(void)
{
    rect(0, 0, W, H, C_DESK);
    draw_top();
    draw_panel(0);
    draw_panel(1);
    draw_cmd();
    draw_bar();
    if (dlg == DLG_VIEW) draw_view();
    else if (dlg != DLG_NONE) draw_dialog();
    api->fb_blit(0, 0, W, H, back);
    curs_reset();
}

/* ---------------- диалоги: открытие ---------------- */
static void msg_show(const char *title, const char *body)
{
    scpy(dlg_title, title, sizeof dlg_title);
    scpy(dlg_text, body, sizeof dlg_text);
    dlg = DLG_MSG;
    need_redraw = 1;
}

static void input_show(const char *title, const char *prompt, const char *init, int pend)
{
    scpy(dlg_title, title, sizeof dlg_title);
    scpy(dlg_text, prompt, sizeof dlg_text);
    scpy(dlg_buf, init, sizeof dlg_buf);
    dlg_len = slen(dlg_buf);
    dlg_pos = dlg_len;
    pending = pend;
    dlg = DLG_INPUT;
    need_redraw = 1;
}

static void yesno_show(const char *title, const char *body, int pend)
{
    scpy(dlg_title, title, sizeof dlg_title);
    scpy(dlg_text, body, sizeof dlg_text);
    pending = pend;
    dlg = DLG_YESNO;
    need_redraw = 1;
}

/* ---------------- редактирование строки ---------------- */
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

/* ---------------- файловые операции ---------------- */
static int file_copy(const char *src, const char *dst)
{
    uint32_t sz = 0;
    if (api->fs_filesize(src, &sz)) return -1;
    if (sz > 8u * 1024u * 1024u) return -1;
    void *buf = api->alloc(sz ? sz : 1);
    if (!buf) return -1;
    uint32_t got = 0;
    int rc = -1;
    if (api->fs_read(src, buf, sz, &got) == 0 && got == sz)
        rc = api->fs_write_file(dst, buf, sz);
    api->free(buf);
    return rc;
}

static void report(const char *what, int ok, int bad)
{
    char t[160], n[16];
    scpy(t, what, sizeof t);
    scat(t, ": ", sizeof t);
    num_str(n, (uint32_t)ok); scat(t, n, sizeof t);
    scat(t, " ok", sizeof t);
    if (bad) { scat(t, ", ", sizeof t); num_str(n, (uint32_t)bad); scat(t, n, sizeof t); scat(t, " failed", sizeof t); }
    msg_show("Result", t);
}

static void do_copy(int move)
{
    panel_t *s = &P[act], *d = &P[act ^ 1];
    int ok = 0, bad = 0;
    int any = marked_count(s);

    for (int i = 0; i < s->count; i++) {
        if (any ? !s->mark[i] : (i != s->sel)) continue;
        if (s->e[i].type == FS_TYPE_DIR) { bad++; continue; }
        char src[256], dst[256];
        path_join(src, sizeof src, s->path, s->e[i].name);
        path_join(dst, sizeof dst, d->path, s->e[i].name);
        int rc;
        if (move) {
            rc = api->fs_rename(src, dst);
            if (rc) { rc = file_copy(src, dst); if (!rc) api->fs_unlink(src); }
        } else rc = file_copy(src, dst);
        if (rc) bad++; else ok++;
    }
    pnl_load(&P[0]); pnl_load(&P[1]);
    report(move ? "Move" : "Copy", ok, bad);
}

static void do_delete(void)
{
    panel_t *p = &P[act];
    int ok = 0, bad = 0, any = marked_count(p);
    for (int i = 0; i < p->count; i++) {
        if (any ? !p->mark[i] : (i != p->sel)) continue;
        if (seq(p->e[i].name, "..")) { bad++; continue; }
        char full[256];
        path_join(full, sizeof full, p->path, p->e[i].name);
        int rc = (p->e[i].type == FS_TYPE_DIR) ? api->fs_rmdir(full) : api->fs_unlink(full);
        if (rc) bad++; else ok++;
    }
    pnl_load(p);
    report("Delete", ok, bad);
}

static void do_mkdir(void)
{
    panel_t *p = &P[act];
    char full[256];
    path_join(full, sizeof full, p->path, dlg_buf);
    int rc = api->fs_mkdir(full);
    pnl_load(p);
    if (rc) msg_show("MkDir", "Failed to create directory");
    else need_redraw = 1;
}

static void open_viewer(const char *full, const char *name)
{
    uint32_t sz = 0;
    if (api->fs_filesize(full, &sz)) { msg_show("View", "Cannot stat file"); return; }
    if (sz > 65536) sz = 65536;
    view_buf = api->alloc(sz ? sz : 1);
    if (!view_buf) { msg_show("View", "Out of memory"); return; }
    uint32_t got = 0;
    uint32_t fullsz = 0;
    api->fs_filesize(full, &fullsz);
    if (fullsz > 65536) { api->free(view_buf); view_buf = 0; msg_show("View", "File too large (max 64K)"); return; }
    if (api->fs_read(full, view_buf, sz, &got)) {
        api->free(view_buf); view_buf = 0;
        msg_show("View", "Cannot read file"); return;
    }
    view_len = got;
    view_top = 0;
    scpy(view_title, name, sizeof view_title);
    dlg = DLG_VIEW;
    need_redraw = 1;
}

/* ---------------- запуск ---------------- */
static void run_text(const char *prog, const char *args)
{
    api->gfx_text_mode();
    int rc = api->exec(prog, (args && args[0]) ? args : 0);
    api->gfx_set_mode(W, H, 32);
    if (api->mouse_bounds) api->mouse_bounds(W, H);
    pnl_load(&P[0]);
    pnl_load(&P[1]);
    need_redraw = 1;
    if (rc) msg_show("Run failed", prog);
}

static void resolve_prog(char *out, int max, const char *name)
{
    for (const char *p = name; *p; p++)
        if (*p == '/') { scpy(out, name, max); return; }

    const char *dirs[2] = { "/apps", "/system" };
    char t[256];
    uint32_t sz;
    for (int i = 0; i < 2; i++) {
        path_join(t, sizeof t, dirs[i], name);
        if (api->fs_filesize && api->fs_filesize(t, &sz) == 0) { scpy(out, t, max); return; }
        char t2[256];
        scpy(t2, t, sizeof t2);
        scat(t2, ".bin", sizeof t2);
        if (api->fs_filesize && api->fs_filesize(t2, &sz) == 0) { scpy(out, t2, max); return; }
    }
    scpy(out, name, max);
}

static void launch(panel_t *p, int idx)
{
    const char *name = p->e[idx].name;
    char full[256];
    path_join(full, sizeof full, p->path, name);
    const char *a = assoc_find(name);

    if (seq(a, "@exec")) { run_text(full, cmd); return; }
    if (seq(a, "@edit")) { run_text("/apps/editor.kex", full); return; }
    if (seq(a, "@paint")) { run_text("/apps/paintbrush.kex", full); return; }

    char args[300];
    scpy(args, full, sizeof args);
    if (cmd_len) { scat(args, " ", sizeof args); scat(args, cmd, sizeof args); }
    run_text(a, args);
}

static void activate(void)
{
    panel_t *p = &P[act];
    if (p->count <= 0) return;
    fs_entry_t *e = &p->e[p->sel];
    if (e->type == FS_TYPE_DIR) {
        if (seq(e->name, "..")) path_parent(p->path);
        else path_join(p->path, sizeof p->path, p->path, e->name);
        pnl_load(p);
        need_redraw = 1;
        return;
    }
    launch(p, p->sel);
}

static void run_cmdline(void)
{
    char t[256];
    scpy(t, cmd, sizeof t);
    char *p = t;
    while (*p == ' ') p++;
    char *prog = p;
    while (*p && *p != ' ') p++;
    if (*p) { *p = 0; p++; while (*p == ' ') p++; }
    if (!prog[0]) return;
    char path[256];
    resolve_prog(path, sizeof path, prog);
    cmd[0] = 0; cmd_len = 0; cmd_pos = 0;
    run_text(path, p);
}

/* ---------------- действия ---------------- */
static void start_copy(int move)
{
    panel_t *s = &P[act], *d = &P[act ^ 1];
    if (s->count <= 0) return;
    if (!marked_count(s) && s->e[s->sel].type == FS_TYPE_DIR) {
        msg_show("Copy", "Directories are not supported yet");
        return;
    }
    char t[300];
    scpy(t, move ? "Move to " : "Copy to ", sizeof t);
    scat(t, d->path, sizeof t);
    char init[256];
    if (marked_count(s)) scpy(init, "", sizeof init);
    else scpy(init, s->e[s->sel].name, sizeof init);
    if (marked_count(s)) {
        yesno_show(move ? "Move" : "Copy", "Apply to marked files?", move ? PD_MOVE : PD_COPY);
    } else {
        scat(t, " as:", sizeof t);
        input_show(move ? "Move" : "Copy", t, init, move ? PD_MOVE : PD_COPY);
    }
}

static void system_power(int reboot)
{
    if (api->fs_sync) api->fs_sync();
    api->gfx_text_mode();

    if (reboot) {
        if (api->reboot) api->reboot();
    } else {
        if (api->poweroff) api->poweroff();
    }

    /* если не сработало — возвращаемся в графику и сообщаем */
    api->gfx_set_mode(W, H, 32);
    if (api->mouse_bounds) api->mouse_bounds(W, H);
    msg_show("Power", reboot ? "Reboot is not available" : "Power off is not available");
}

static void bar_action(int i)
{
    panel_t *p = &P[act];
    char full[256];

    switch (i) {
    case 0:
        scpy(dlg_title, "Help", sizeof dlg_title);
        scpy(dlg_text,
             "Tab      switch panel\n"
             "Up/Dn    move selection\n"
             "Enter    open dir / run by association\n"
             "Insert   mark file\n"
             "F2 Reload F3 View F4 Edit F5 Copy F6 Move\n"
             "F7 MkDir  F8 Delete\n"
             "F9 Reboot F10 Power off  Esc: power off\n"
             "Bottom line: arguments or command to run",
             sizeof dlg_text);
        dlg = DLG_HELP; need_redraw = 1;
        break;
    case 1:
        assoc_load();
        pnl_load(&P[0]);
        pnl_load(&P[1]);
        msg_show("Reload", "Associations and panels reloaded");
        break;
    case 2:
        if (p->count > 0 && p->e[p->sel].type != FS_TYPE_DIR) {
            path_join(full, sizeof full, p->path, p->e[p->sel].name);
            open_viewer(full, p->e[p->sel].name);
        }
        break;
    case 3:
        if (p->count > 0 && p->e[p->sel].type != FS_TYPE_DIR) {
            path_join(full, sizeof full, p->path, p->e[p->sel].name);
            run_text("/apps/editor.bin", full);
        }
        break;
    case 4: start_copy(0); break;
    case 5: start_copy(1); break;
    case 6: input_show("MkDir", "New directory name:", "", PD_MKDIR); break;
    case 7:
        if (p->count > 0)
            yesno_show("Delete", "Delete selected / marked entries?", PD_DEL);
        break;
    case 8:
        yesno_show("Reboot", "Reboot the system?", PD_REBOOT);
        break;
    case 9:
        yesno_show("Power off", "Power off the system?", PD_OFF);
        break;
    default: break;
    }
}

/* ---------------- клавиатура ---------------- */
static void dialog_key(int k)
{
    if (dlg == DLG_VIEW) {
        int page = (VW_H - HEAD_H - 30) / 16;
        if (k == KEY_ESC || k == '\n') {
            api->free(view_buf); view_buf = 0; view_len = 0;
            dlg = DLG_NONE; need_redraw = 1; return;
        }
        if (k == KEY_UP)   { if (view_top > 0) view_top--; need_redraw = 1; }
        if (k == KEY_DOWN) { view_top++; need_redraw = 1; }
        if (k == KEY_PGUP) { view_top -= page; if (view_top < 0) view_top = 0; need_redraw = 1; }
        if (k == KEY_PGDN) { view_top += page; need_redraw = 1; }
        if (k == KEY_HOME) { view_top = 0; need_redraw = 1; }
        return;
    }

    if (k == KEY_ESC) { dlg = DLG_NONE; pending = PD_NONE; need_redraw = 1; return; }

    if (dlg == DLG_INPUT) {
        if (k == '\n' || k == '\r') {
            int pd = pending;
            dlg = DLG_NONE; pending = PD_NONE;
            if (pd == PD_MKDIR) { if (dlg_buf[0]) do_mkdir(); }
            else if (pd == PD_COPY || pd == PD_MOVE) {
                if (dlg_buf[0]) {
                    panel_t *s = &P[act], *d = &P[act ^ 1];
                    char src[256], dst[256];
                    path_join(src, sizeof src, s->path, s->e[s->sel].name);
                    path_join(dst, sizeof dst, d->path, dlg_buf);
                    int rc;
                    if (pd == PD_MOVE) {
                        rc = api->fs_rename(src, dst);
                        if (rc) { rc = file_copy(src, dst); if (!rc) api->fs_unlink(src); }
                    } else rc = file_copy(src, dst);
                    pnl_load(&P[0]); pnl_load(&P[1]);
                    report(pd == PD_MOVE ? "Move" : "Copy", rc ? 0 : 1, rc ? 1 : 0);
                }
            }
            need_redraw = 1;
            return;
        }
        edit_line(dlg_buf, &dlg_len, &dlg_pos, 190, k);
        need_redraw = 1;
        return;
    }

    if (k == '\n' || k == '\r' || k == 'y' || k == 'Y') {
        int pd = pending;
        dlg = DLG_NONE; pending = PD_NONE;
        if (pd == PD_REBOOT) { system_power(1); return; }
        if (pd == PD_OFF)    { system_power(0); return; }
        if (pd == PD_DEL) do_delete();
        else if (pd == PD_COPY) do_copy(0);
        else if (pd == PD_MOVE) do_copy(1);
        need_redraw = 1;
    }
}

static void shell_key(int k)
{
    panel_t *p = &P[act];

    if (k == '\t') { act ^= 1; need_redraw = 1; return; }
    if (k == KEY_ESC) {
        if (cmd_len) {
            cmd[0] = 0; cmd_len = 0; cmd_pos = 0; need_redraw = 1;
        } else {
            yesno_show("Power off", "Power off the system?", PD_OFF);
        }
        return;
    }
    if (k == '\n' || k == '\r') {
        if (cmd_len) run_cmdline(); else activate();
        return;
    }
    if (k == KEY_UP)   { if (p->sel > 0) { p->sel--; pnl_scroll(p); need_redraw = 1; } return; }
    if (k == KEY_DOWN) { if (p->sel < p->count - 1) { p->sel++; pnl_scroll(p); need_redraw = 1; } return; }
    if (k == KEY_PGUP) { p->sel -= rows_vis(); if (p->sel < 0) p->sel = 0; pnl_scroll(p); need_redraw = 1; return; }
    if (k == KEY_PGDN) { p->sel += rows_vis(); if (p->sel >= p->count) p->sel = p->count ? p->count - 1 : 0; pnl_scroll(p); need_redraw = 1; return; }
    if (k == KEY_HOME) { p->sel = 0; pnl_scroll(p); need_redraw = 1; return; }
    if (k == KEY_END)  { p->sel = p->count ? p->count - 1 : 0; pnl_scroll(p); need_redraw = 1; return; }
    if (k == KEY_INSERT) {
        if (p->count > 0 && !seq(p->e[p->sel].name, "..")) {
            p->mark[p->sel] ^= 1;
            if (p->sel < p->count - 1) p->sel++;
            pnl_scroll(p); need_redraw = 1;
        }
        return;
    }
    if (k >= KEY_F1 && k <= KEY_F10) { bar_action(k - KEY_F1); return; }

    if (k == KEY_LEFT || k == KEY_RIGHT || k == '\b' || k == KEY_DELETE ||
        (k >= 32 && k < 127)) {
        edit_line(cmd, &cmd_len, &cmd_pos, CMD_MAX, k);
        need_redraw = 1;
    }
}

/* ---------------- мышь ---------------- */
static void on_click(int x, int y)
{
    if (dlg == DLG_VIEW) {
        if (!inside(x, y, VW_X, VW_Y, VW_W, VW_H)) {
            api->free(view_buf); view_buf = 0; dlg = DLG_NONE; need_redraw = 1;
        }
        return;
    }
    if (dlg != DLG_NONE) {
        if (inside(x, y, DLG_OK_X, DLG_BTN_Y, DLG_BTN_W, DLG_BTN_H)) { dialog_key('\n'); return; }
        if (dlg != DLG_MSG && dlg != DLG_HELP &&
            inside(x, y, DLG_CA_X, DLG_BTN_Y, DLG_BTN_W, DLG_BTN_H)) { dialog_key(KEY_ESC); return; }
        return;
    }

    if (inside(x, y, 0, BAR_Y, W, BAR_H)) { bar_action(x / BAR_W); return; }

    for (int i = 0; i < 2; i++) {
        panel_t *p = &P[i];
        if (!inside(x, y, p->x, PNL_Y, PNL_W, PNL_H)) continue;
        if (act != i) { act = i; need_redraw = 1; }
        int top = PNL_Y + HEAD_H + 2;
        if (y >= top && y < top + rows_vis() * ROW_H) {
            int idx = p->top + (y - top) / ROW_H;
            if (idx < p->count) {
                if (p->sel == idx) activate();
                else { p->sel = idx; need_redraw = 1; }
            }
        }
        return;
    }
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

        int32_t nx, ny;
        uint32_t nb;
        if (api->mouse_poll && api->mouse_poll(&nx, &ny, &nb)) {
            mx = nx; my = ny; mb = (int)nb;
            int hot = -1;
            if (dlg == DLG_NONE && inside(mx, my, 0, BAR_Y, W, BAR_H)) hot = mx / BAR_W;
            if (hot != bar_hot) { bar_hot = hot; need_redraw = 1; }
        }

        if ((mb & 1) && !(prev_mb & 1)) on_click(mx, my);
        prev_mb = mb;

        if (need_redraw) { render_all(); need_redraw = 0; }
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
        !api->fs_list || !api->alloc || !api->font8x16 || !api->exec) {
        if (api->printf) api->printf("commander: requires API v11\n");
        return;
    }

    font = api->font8x16();
    if (!font) { api->printf("commander: no font\n"); return; }

    back = api->alloc(W * H * 4);
    if (!back) { api->printf("commander: no backbuffer memory\n"); return; }

    P[0].e = api->alloc(sizeof(fs_entry_t) * MAXENT);
    P[1].e = api->alloc(sizeof(fs_entry_t) * MAXENT);
    if (!P[0].e || !P[1].e) {
        if (P[0].e) api->free(P[0].e);
        if (P[1].e) api->free(P[1].e);
        api->free(back);
        api->printf("commander: no panel memory\n");
        return;
    }

    if (api->gfx_set_mode(W, H, 32) != 0) {
        api->free(P[0].e); api->free(P[1].e); api->free(back);
        api->printf("commander: mode failed\n");
        return;
    }
    if (api->mouse_bounds) api->mouse_bounds(W, H);

    scpy(P[0].path, "/", sizeof P[0].path);
    scpy(P[1].path, "/apps", sizeof P[1].path);
    P[0].x = PNL_LX;
    P[1].x = PNL_RX;
    act = 0;
    mx = W / 2; my = H / 2;

    assoc_load();
    pnl_load(&P[0]);
    pnl_load(&P[1]);

    need_redraw = 1;
    main_loop();

    if (view_buf) api->free(view_buf);
    api->free(P[0].e);
    api->free(P[1].e);
    api->free(back);
    api->gfx_text_mode();
}