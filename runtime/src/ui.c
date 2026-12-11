/* The touch-screen panel: 320x240, drawn into g_ui_fb and shown by the host.
   What it shows follows the game: normally the host's options and the two
   shoulder buttons an old 3DS lacks; when the Shrine asks for a CD, a list of
   discs to search and pick from, in place of changing the disc in the drive.

   A disc is what the game reads from one: six bytes of its table of contents
   (see cdrom.c). The list is assets/discs.txt, built into the program, plus
   <data>/discs.txt if the player has one; a line is
       Artist - Album<TAB>12 hex digits
   Everything here runs on the game's thread. */
#include "rt.h"
#include <stdlib.h>
#include <math.h>

u16 g_ui_fb[UI_W * UI_H];

/* the list built into the program */
#ifdef _WIN32
#define DISCS_SECTION ".section .rdata,\"dr\"\n"
#else
#define DISCS_SECTION ".section .rodata\n"
#endif
__asm__(DISCS_SECTION
        ".balign 4\n"
        ".global ui_discs_txt\nui_discs_txt:\n"
        ".incbin \"assets/discs.txt\"\n"
        ".global ui_discs_end\nui_discs_end:\n"
        ".byte 0\n.balign 4\n"
        ".text\n");
extern const char ui_discs_txt[], ui_discs_end[];
/* the special monsters of the DX version (tools/mkdxmon.py): lines of the same
   list whose second part is '!', the Shrine's 40-byte record of a disc it
   knows in hex, and B when the monster has to be beaten in a battle first */
__asm__(DISCS_SECTION
        ".balign 4\n"
        ".global ui_dxmon_txt\nui_dxmon_txt:\n"
        ".incbin \"assets/dxmon.txt\"\n"
        ".global ui_dxmon_end\nui_dxmon_end:\n"
        ".byte 0\n.balign 4\n"
        ".text\n");
extern const char ui_dxmon_txt[], ui_dxmon_end[];

/* ---------------- drawing ---------------- */
#include "ui_font.inc"

#define RGB(r, g, b) ((u16)((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3)))
/* warm paper on dark wood, after the menus of the handheld Monster Rancher games */
#define C_INK     RGB(74, 40, 16)
#define C_EDGE    RGB(96, 54, 20)
#define C_PAPER   RGB(246, 206, 130)
#define C_PAPER_L RGB(255, 232, 172)
#define C_PAPER_D RGB(214, 162, 86)
#define C_PILL    RGB(176, 112, 48)
#define C_PILL_L  RGB(214, 150, 76)
#define C_PILL_ON RGB(236, 150, 50)
#define C_PILL_OL RGB(255, 206, 110)
#define C_CREAM   RGB(255, 240, 196)
#define C_CREAM_L RGB(255, 250, 226)
#define C_SLOT    RGB(70, 38, 16)
#define C_SLOT_L  RGB(98, 58, 28)
#define C_SLOT_ON RGB(120, 66, 22)
#define C_SLOT_OL RGB(150, 90, 36)
#define C_GOLD    RGB(255, 226, 140)
#define C_DIMINK  RGB(150, 104, 56)
#define NOCOL     (-1)

typedef struct { u8 h; const u8 *w; const u16 *o; const u8 *d; } Font;
static const Font F_SMALL = { font_small_h, font_small_w, font_small_o, font_small_d };

static void rect(int x, int y, int w, int h, u16 c)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > UI_W) w = UI_W - x;
    if (y + h > UI_H) h = UI_H - y;
    for (int j = 0; j < h; j++) {
        u16 *p = g_ui_fb + (y + j) * UI_W + x;
        for (int i = 0; i < w; i++) p[i] = c;
    }
}

static inline u16 mix(u16 p, u16 col, int a, int max)
{
    int r = p >> 11, g = (p >> 5) & 63, b = p & 31;
    r += (((col >> 11) - r) * a) / max; g += ((((col >> 5) & 63) - g) * a) / max; b += (((col & 31) - b) * a) / max;
    return (u16)((r << 11) | (g << 5) | b);
}

/* a rectangle of col at a/256 over what is there */
static void shade(int x, int y, int w, int h, u16 col, int a)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > UI_W) w = UI_W - x;
    if (y + h > UI_H) h = UI_H - y;
    for (int j = 0; j < h; j++) {
        u16 *p = g_ui_fb + (y + j) * UI_W + x;
        for (int i = 0; i < w; i++) p[i] = mix(p[i], col, a, 256);
    }
}

/* ---- the fallback font (before the game has loaded its own) ---- */
static int text(const Font *f, int x, int y, int x1, u16 col, const char *s, int n)
{
    for (int i = 0; (n < 0 ? s[i] != 0 : i < n) && s[i] != '\t' && s[i] != '\n'; i++) {
        u8 c = (u8)s[i];
        int g = c < 0x20 ? 0 : c - 0x20, w = f->w[g];
        if (x + w > x1) break;
        const u8 *d = f->d + f->o[g];
        for (int j = 0, k = 0; j < f->h; j++) {
            int yy = y + j;
            for (int q = 0; q < w; q++, k++) {
                int a = (d[k >> 1] >> ((k & 1) * 4)) & 15;
                if (!a || yy < 0 || yy >= UI_H || x + q < 0 || x + q >= UI_W) continue;
                u16 *p = g_ui_fb + yy * UI_W + x + q;
                *p = mix(*p, col, a, 15);
            }
        }
        x += w;
    }
    return x;
}

/* ---- the game's own font ----
   The game keeps its 12x16 font, 21 glyphs a row, as a 4-bit texture at
   (320,64) of VRAM. The panel copies it from there once it is loaded, so the
   text below looks like the game's and no game data is built into the port. */
#define GF_X 320
#define GF_Y 64
#define GF_BASE 105
#define GF_CELLS (GF_BASE + 9)      /* + a' e' i' o' u' n~ u" and the opening ? ! */
static u8 s_gbig[GF_CELLS][16 * 12], s_gx0[GF_CELLS], s_gw[GF_CELLS];
static u8 s_gsm[GF_CELLS][11 * 9], s_gsw[GF_CELLS];
static int s_gf_ok;
static u32 s_gf_sum;

static int gf_px(int cell, int x, int y)
{
    int px = (cell % 21) * 12 + x, py = GF_Y + (cell / 21) * 16 + y;
    return (g_vram[py * VRAM_W + GF_X + (px >> 2)] >> ((px & 3) * 4)) & 15;
}

static void gf_finish(int c)
{
    u8 *g = s_gbig[c];
    int x0 = 12, x1 = -1;
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 12; x++)
            if (g[y * 12 + x] > 3) { if (x < x0) x0 = x; if (x > x1) x1 = x; }
    if (x1 < 0) { x0 = 0; x1 = 3; }
    s_gx0[c] = (u8)x0; s_gw[c] = (u8)(x1 - x0 + 1);
    int w = s_gw[c], sw = (w * 72 + 50) / 100;
    if (sw < 1) sw = 1;
    if (sw > 9) sw = 9;
    s_gsw[c] = (u8)sw;
    for (int sy = 0; sy < 11; sy++)
        for (int sx = 0; sx < sw; sx++) {
            int sum = 0;
            for (int j = 0; j < 4; j++)
                for (int i = 0; i < 4; i++) {
                    int yy = ((sy * 4 + j) * 16 + 8) / 44, xx = x0 + ((sx * 4 + i) * w + w / 2) / (sw * 4);
                    if (yy > 15) yy = 15;
                    if (xx > x1) xx = x1;
                    sum += g[yy * 12 + xx];
                }
            sum = sum * 27 / (16 * 20);         /* a little heavier, it is thin */
            s_gsm[c][sy * 9 + sx] = (u8)(sum > 15 ? 15 : sum);
        }
}

static void gf_accent(int dst, int base, int kind)
{
    u8 *g = s_gbig[dst];
    memcpy(g, s_gbig[base], sizeof s_gbig[0]);
    int cx = s_gx0[base] + (s_gw[base] - 1) / 2;
    if (cx < 3) cx = 3;
    if (cx > 8) cx = 8;
    if (kind == 3) {                              /* upside down */
        for (int y = 0; y < 16; y++) memcpy(g + y * 12, s_gbig[base] + (15 - y) * 12, 12);
        for (int y = 15; y > 1; y--) memcpy(g + y * 12, g + (y - 2) * 12, 12);
        memset(g, 0, 24);
    } else {
        if (kind == 4) for (int y = 0; y < 5; y++) memset(g + y * 12, 0, 12);      /* the dot of the i */
        if (kind == 0 || kind == 4) { g[2 * 12 + cx + 1] = 15; g[3 * 12 + cx] = 15; g[1 * 12 + cx + 2] = 9; }
        else if (kind == 1) { g[2 * 12 + cx - 2] = g[2 * 12 + cx - 1] = g[2 * 12 + cx] = 15; g[1 * 12 + cx + 1] = 15; g[3 * 12 + cx - 3] = 12; }
        else if (kind == 2) { g[2 * 12 + cx - 2] = 15; g[2 * 12 + cx + 1] = 15; }
    }
    gf_finish(dst);
}

#define CELL(r, c) ((r) * 21 + (c))
#define LC(ch) (CELL(1, 16) + ((ch) - 'a'))

/* looks for the font in VRAM; it is taken when two looks find the same */
static int gf_capture(void)
{
    static const u8 alpha[4] = { 0, 15, 9, 4 };
    u32 sum = 0;
    int ink = 0;
    for (int c = 0; c < 63; c++)
        for (int y = 0; y < 16; y++)
            for (int x = 0; x < 12; x++) {
                int v = gf_px(c, x, y);
                if (v > 3 || (c == 0 && v)) { s_gf_sum = 0; return 0; }
                if (v) ink++;
                sum = sum * 31 + (u32)v;
            }
    if (ink < 1500 || ink > 7000 || sum == 0) { s_gf_sum = 0; return 0; }
    if (sum != s_gf_sum) { s_gf_sum = sum; return 0; }
    for (int c = 0; c < GF_BASE; c++) {
        for (int y = 0; y < 16; y++)
            for (int x = 0; x < 12; x++) s_gbig[c][y * 12 + x] = alpha[gf_px(c, x, y) & 3];
        gf_finish(c);
    }
    gf_accent(GF_BASE + 0, LC('a'), 0); gf_accent(GF_BASE + 1, LC('e'), 0); gf_accent(GF_BASE + 2, LC('i'), 4);
    gf_accent(GF_BASE + 3, LC('o'), 0); gf_accent(GF_BASE + 4, LC('u'), 0); gf_accent(GF_BASE + 5, LC('n'), 1);
    gf_accent(GF_BASE + 6, LC('u'), 2); gf_accent(GF_BASE + 7, CELL(3, 3), 3); gf_accent(GF_BASE + 8, CELL(3, 2), 3);
    s_gf_ok = 1;
    rt_log("[ui] the game's font is in VRAM: taken\n");
    return 1;
}

static int gf_cell(u8 c)
{
    static const char base[] = "AAAAAAACEEEEIIIIDNOOOOO*OUUUUY*saaaaaaaceeeeiiiidnooooo/ouuuuy*y";
    if (!s_gf_ok) return -1;
    if (c >= 0xC0) {
        switch (c) {
        case 0xE1: return GF_BASE + 0; case 0xE9: return GF_BASE + 1; case 0xED: return GF_BASE + 2;
        case 0xF3: return GF_BASE + 3; case 0xFA: return GF_BASE + 4; case 0xF1: return GF_BASE + 5; case 0xFC: return GF_BASE + 6;
        default: c = (u8)base[c - 0xC0]; break;
        }
    }
    if (c == 0xBF) return GF_BASE + 7;
    if (c == 0xA1) return GF_BASE + 8;
    if (c >= '0' && c <= '9') return 1 + (c - '0');
    if (c >= 'A' && c <= 'Z') return 11 + (c - 'A');
    if (c >= 'a' && c <= 'z') return LC(c);
    switch (c) {
    case '.': return CELL(3, 0); case '!': return CELL(3, 2); case '?': return CELL(3, 3); case '-': return CELL(3, 4);
    case ',': return CELL(3, 5); case '+': return CELL(3, 7); case '/': return CELL(3, 9); case '%': return CELL(3, 11);
    case '=': return CELL(3, 12); case '[': return CELL(3, 13); case ']': return CELL(3, 14); case '\'': return CELL(4, 0);
    case '"': return CELL(4, 1); case ':': return CELL(4, 2); case '~': return CELL(4, 3); case '(': return CELL(4, 6);
    case ')': return CELL(4, 7); case '_': return CELL(4, 8);
    default: return -1;
    }
}

static int g_adv(u8 c, int small)
{
    if (c == ' ') return small ? 4 : 6;
    int cell = gf_cell(c);
    if (cell < 0) return F_SMALL.w[c < 0x20 ? 0 : c - 0x20];
    return small ? s_gsw[cell] + 1 : s_gw[cell] + 2;
}

static int gtext_w(const char *s, int n, int small)
{
    int w = 0;
    for (int i = 0; (n < 0 ? s[i] != 0 : i < n) && s[i] != '\t' && s[i] != '\n'; i++) w += g_adv((u8)s[i], small);
    return w;
}

static void g_blit(const u8 *d, int stride, int w, int h, int x, int y, u16 col)
{
    for (int j = 0; j < h; j++) {
        int yy = y + j;
        if (yy < 0 || yy >= UI_H) continue;
        for (int i = 0; i < w; i++) {
            int a = d[j * stride + i], xx = x + i;
            if (!a || xx < 0 || xx >= UI_W) continue;
            u16 *p = g_ui_fb + yy * UI_W + xx;
            *p = mix(*p, col, a, 15);
        }
    }
}

/* text in the game's font: 16 rows high, or 11 when small; shadow NOCOL for none */
static int gtext(int x, int y, int x1, u16 col, int shadow, int small, const char *s, int n)
{
    for (int i = 0; (n < 0 ? s[i] != 0 : i < n) && s[i] != '\t' && s[i] != '\n'; i++) {
        u8 c = (u8)s[i];
        int adv = g_adv(c, small);
        if (x + adv > x1) break;
        int cell = gf_cell(c);
        if (c == ' ') { x += adv; continue; }
        if (cell < 0) {
            char one[2] = { (char)c, 0 };
            int yy = y + (small ? -2 : 1);
            if (shadow != NOCOL) text(&F_SMALL, x + 1, yy + 1, UI_W, (u16)shadow, one, 1);
            text(&F_SMALL, x, yy, UI_W, col, one, 1);
        } else if (small) {
            if (shadow != NOCOL) g_blit(s_gsm[cell], 9, s_gsw[cell], 11, x + 1, y + 1, (u16)shadow);
            g_blit(s_gsm[cell], 9, s_gsw[cell], 11, x, y, col);
        } else {
            if (shadow != NOCOL) g_blit(s_gbig[cell] + s_gx0[cell], 12, s_gw[cell], 16, x + 1, y + 1, (u16)shadow);
            g_blit(s_gbig[cell] + s_gx0[cell], 12, s_gw[cell], 16, x, y, col);
        }
        x += adv;
    }
    return x;
}

/* centred in a box, cut to it */
static void gtext_mid(int x, int y, int w, int h, u16 col, int shadow, int small, const char *s, int n)
{
    int tw = gtext_w(s, n, small);
    int tx = tw < w - 4 ? x + (w - tw) / 2 : x + 3;
    gtext(tx, y + (h - (small ? 11 : 16)) / 2 + (small ? 0 : -1), x + w - 2, col, shadow, small, s, n);
}

/* ---- the background: dark wood with the stains of an old map ---- */
static u16 s_bg[UI_W * UI_H];
static int s_bg_ok;

static void make_bg(void)
{
    static const u8 stain[3][3] = { { 104, 96, 44 }, { 70, 92, 70 }, { 112, 70, 34 } };
    u8 *t = malloc(UI_W * UI_H * 3);
    u32 r = 3141592653u;
    s_bg_ok = 1;
    if (!t) { for (int i = 0; i < UI_W * UI_H; i++) s_bg[i] = RGB(74, 44, 24); return; }
    for (int y = 0; y < UI_H; y++)
        for (int x = 0; x < UI_W; x++) {
            u8 *p = t + (y * UI_W + x) * 3;
            p[0] = (u8)(86 - 26 * y / UI_H); p[1] = (u8)(50 - 16 * y / UI_H); p[2] = (u8)(26 - 8 * y / UI_H);
        }
    for (int k = 0; k < 26; k++) {
        r = r * 1664525u + 1013904223u; int cx = (int)((r >> 8) % UI_W);
        r = r * 1664525u + 1013904223u; int cy = (int)((r >> 8) % UI_H);
        r = r * 1664525u + 1013904223u; int rad = 18 + (int)((r >> 8) % 43);
        r = r * 1664525u + 1013904223u; const u8 *col = stain[(r >> 8) % 3];
        for (int y = cy - rad; y < cy + rad; y++) {
            if (y < 0 || y >= UI_H) continue;
            int w = (int)(sqrtf((float)(rad * rad - (y - cy) * (y - cy))) * (0.8f + 0.2f * sinf((float)y * 0.7f)));
            for (int x = cx - w; x < cx + w; x++) {
                if (x < 0 || x >= UI_W) continue;
                u8 *p = t + (y * UI_W + x) * 3;
                for (int c = 0; c < 3; c++) p[c] = (u8)((p[c] * 72 + col[c] * 28) / 100);
            }
        }
    }
    for (int y = 0; y < UI_H; y++)
        for (int x = 0; x < UI_W; x++) {
            const u8 *p = t + (y * UI_W + x) * 3;
            int m = (y & 1) ? 100 : 94;
            s_bg[y * UI_W + x] = RGB(p[0] * m / 100, p[1] * m / 100, p[2] * m / 100);
        }
    free(t);
}

/* ---- the pieces ---- */
/* a box with pixel-rounded corners: an edge two wide, a light line inside */
static void rbox(int x, int y, int w, int h, u16 fill, u16 edge, int hi, int r)
{
    static const u8 cut[4][3] = { { 0, 0, 0 }, { 1, 0, 0 }, { 2, 1, 0 }, { 3, 1, 1 } };
    for (int i = 0; i < h; i++) {
        int d = i < 3 ? cut[r][i] : h - 1 - i < 3 ? cut[r][h - 1 - i] : 0;
        rect(x + d, y + i, w - 2 * d, 1, edge);
    }
    for (int i = 2; i < h - 2; i++) {
        int d = (i == 2 || i == h - 3) ? 1 : 0;
        rect(x + 2 + d, y + i, w - 4 - 2 * d, 1, fill);
    }
    if (hi != NOCOL) { rect(x + 3, y + 2, w - 6, 1, (u16)hi); rect(x + 2, y + 3, 1, h - 6, (u16)hi); }
}

static void panel(int x, int y, int w, int h)
{
    shade(x + 2, y + 2, w, h, 0, 90);
    rbox(x, y, w, h, C_PAPER, C_EDGE, C_PAPER_L, 3);
    rect(x + 3, y + h - 3, w - 6, 1, C_PAPER_D);
}

static void pill(int x, int y, int w, int h, const char *txt, int on)
{
    shade(x + 1, y + 2, w, h, 0, 90);
    rbox(x, y, w, h, on ? C_PILL_ON : C_PILL, C_EDGE, on ? C_PILL_OL : C_PILL_L, 3);
    if (txt) gtext_mid(x, y, w, h, C_CREAM, C_INK, 1, txt, -1);
}

static void field(int x, int y, int w, int h, const char *txt, int n)
{
    rbox(x, y, w, h, C_CREAM, C_EDGE, C_CREAM_L, 2);
    if (txt) gtext_mid(x, y, w, h, C_INK, NOCOL, 1, txt, n);
}

static void slot(int x, int y, int w, int h, int on)
{
    shade(x + 1, y + 2, w, h, 0, 90);
    rbox(x, y, w, h, on ? C_SLOT_ON : C_SLOT, on ? C_GOLD : C_EDGE, on ? C_SLOT_OL : C_SLOT_L, 3);
}

static void ico_ff(int x, int y, int k, u16 col)
{
    for (int d = 0; d < 2; d++)
        for (int i = 0; i < 6 * k; i++) rect(x + d * 8 * k + i, y + i, 1, 12 * k - 1 - 2 * i, col);
}

static void ico_disc(int cx, int cy, int r)
{
    static const u16 pal[5] = { RGB(236, 240, 248), RGB(170, 200, 240), RGB(150, 226, 206), RGB(250, 226, 150), RGB(244, 176, 196) };
    for (int y = -r; y <= r; y++)
        for (int x = -r; x <= r; x++) {
            float d = sqrtf((float)(x * x + y * y));
            u16 col;
            if (d > (float)r + 0.3f) continue;
            if (d > (float)(r - 1)) col = RGB(40, 24, 12);
            else if (d < (float)r * 0.17f) col = C_SLOT;
            else if (d < (float)r * 0.36f) col = RGB(120, 126, 140);
            else col = pal[(int)((atan2f((float)y, (float)x) + 3.14159265f) / 6.2831853f * 10.0f + d * 0.4f) % 5];
            if (cx + x >= 0 && cx + x < UI_W && cy + y >= 0 && cy + y < UI_H) g_ui_fb[(cy + y) * UI_W + cx + x] = col;
        }
}

/* a screen: narrow, or filled to its sides when the picture is wide */
static void ico_screen(int x, int y, int wide)
{
    rect(x, y + 2, 32, 22, RGB(220, 220, 200));
    rect(x + 2, y + 4, 28, 18, RGB(40, 60, 90));
    if (wide) rect(x + 3, y + 5, 26, 16, RGB(120, 200, 140));
    else rect(x + 7, y + 5, 18, 16, RGB(120, 200, 140));
    rect(x + 12, y + 24, 8, 2, RGB(220, 220, 200));
}

static void ico_back(int x, int y)
{
    for (int i = 0; i < 5; i++) rect(x + i, y + 4 - i, 1, 2 * i + 1, C_GOLD);
    rect(x + 4, y + 3, 6, 3, C_GOLD);
    rect(x + 8, y, 3, 4, C_GOLD);
}

/* ---------------- state ---------------- */
enum { SCR_MAIN, SCR_DISCS, SCR_KEYS, SCR_MON };
enum { CD_IDLE, CD_PROMPT, CD_GUEST };
enum {
    B_NONE, B_FF, B_SPEED, B_DRAW, B_FPS, B_L2, B_R2, B_DISCS,
    B_SEARCH, B_CLEAR, B_RANDOM, B_USE, B_CANCEL, B_BACK, B_UP, B_DOWN,
    B_KEY_DEL, B_KEY_SPACE, B_KEY_OK, B_MON, B_TAB0, B_TAB1, B_WIDE,
    B_ROW = 0x100,          /* + row on screen */
    B_KEY = 0x200           /* + character */
};

typedef struct { s16 x, y, w, h; int id; } Btn;
static Btn s_btn[80];
static int s_nbtn;

static int s_screen = SCR_MAIN, s_dirty = 1;
static int s_cd = CD_IDLE;
static int s_touching, s_tx, s_ty, s_tx0, s_ty0, s_pressed, s_moved, s_drag_top;
static u16 s_hold;                      /* PSX buttons held on the panel */
static u16 s_auto_mask;                 /* a press the panel makes for the player */
static int s_auto_t, s_auto_on;
static u32 s_actions;
static int s_gpu_hw = -1, s_show_fps, s_fps, s_game_fps;
static char s_last_disc[80];
static const char *s_note = "";
/* the panel speaks Spanish with the translation patch in place (lang.pat, see
   disc.c) and English without it, like the game above it */
#define ES (g_textrom != NULL)
#define T(en, es) (ES ? (es) : (en))

/* the discs */
#define MAX_DISCS 60000
static const char **s_disc;             /* start of each line */
static u16 *s_match;
static int s_ndisc, s_nmatch, s_top, s_sel = -1, s_loaded;
static char s_query[28];
static u8 s_fold[256];
#define ROWS 5
#define ROW_H 18
#define LIST_Y 57

static void add_lines(const char *p, const char *end)
{
    while (p < end && s_ndisc < MAX_DISCS) {
        const char *e = memchr(p, '\n', (size_t)(end - p));
        if (!e) e = end;
        const char *t = memchr(p, '\t', (size_t)(e - p));
        if (t && t > p && e - t >= 13 && *p != '#') s_disc[s_ndisc++] = p;
        p = e + 1;
    }
}

static void filter(void)
{
    u8 q[sizeof s_query];
    int qn = 0;
    for (; s_query[qn]; qn++) q[qn] = s_fold[(u8)s_query[qn]];
    s_nmatch = 0;
    for (int i = 0; i < s_ndisc; i++) {
        const u8 *p = (const u8 *)s_disc[i];
        int hit = qn == 0;
        for (; !hit && *p != '\t'; p++) {
            if (s_fold[*p] != q[0]) continue;
            int k = 1;
            while (k < qn && p[k] != '\t' && s_fold[p[k]] == q[k]) k++;
            hit = k == qn;
        }
        if (hit) s_match[s_nmatch++] = (u16)i;
    }
    s_top = 0;
    s_sel = -1;
}

static void load_discs(void)
{
    if (s_loaded) return;
    s_loaded = 1;
    for (int c = 0; c < 256; c++) {
        int f = c;
        if (c >= 'A' && c <= 'Z') f = c + 32;
        else if (c >= 0xC0) {
            static const char base[] = "aaaaaaaceeeeiiiidnooooo/ouuuuyts";
            f = base[(c - 0xC0) & 31];
            if (c == 0xD7 || c == 0xF7) f = c;
        }
        s_fold[c] = (u8)f;
    }
    s_disc = malloc(MAX_DISCS * sizeof *s_disc);
    s_match = malloc(MAX_DISCS * sizeof *s_match);
    if (!s_disc || !s_match) { s_ndisc = 0; return; }
    /* the player's own list first */
    char path[300];
    snprintf(path, sizeof path, "%s/discs.txt", host_data_dir());
    FILE *f = fopen(path, "rb");
    if (f) {
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        char *buf = n > 0 && n < (4 << 20) ? malloc((size_t)n + 1) : NULL;
        if (buf) {
            n = (long)fread(buf, 1, (size_t)n, f);
            /* UTF-8 accents to the font's Latin-1 */
            long o = 0;
            for (long i = 0; i < n; i++) {
                u8 c = (u8)buf[i];
                if ((c == 0xC2 || c == 0xC3) && i + 1 < n && ((u8)buf[i + 1] & 0xC0) == 0x80) { buf[o++] = (char)(((c & 3) << 6) | ((u8)buf[i + 1] & 0x3F)); i++; }
                else if (c != '\r') buf[o++] = (char)c;
            }
            buf[o] = '\n';
            add_lines(buf, buf + o);
            rt_log("[ui] %d discs from %s\n", s_ndisc, path);
        }
        fclose(f);
    }
    if (ES) add_lines(ui_dxmon_txt, ui_dxmon_end);
    else {
        /* the list is written in Spanish: a copy with the artist in English */
        static const char es[] = "Monstruo especial - ", en[] = "Special monster - ";
        size_t n = (size_t)(ui_dxmon_end - ui_dxmon_txt), o = 0;
        char *buf = malloc(n + 1);
        if (!buf) add_lines(ui_dxmon_txt, ui_dxmon_end);
        else {
            for (size_t i = 0; i < n; ) {
                if ((i == 0 || ui_dxmon_txt[i - 1] == '\n') && n - i >= sizeof es - 1 && !memcmp(ui_dxmon_txt + i, es, sizeof es - 1)) {
                    memcpy(buf + o, en, sizeof en - 1);
                    o += sizeof en - 1; i += sizeof es - 1;
                } else buf[o++] = ui_dxmon_txt[i++];
            }
            buf[o] = '\n';
            add_lines(buf, buf + o);
        }
    }
    add_lines(ui_discs_txt, ui_discs_end);
    rt_log("[ui] %d discs in the list\n", s_ndisc);
    filter();
}

static int hexv(char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : 0; }

static void auto_press(u16 mask, int delay)
{
    s_auto_mask = mask;
    s_auto_t = -delay;
    s_auto_on = 1;
}

/* ---- the special monsters ----
   The Shrine (US version, its code loaded at a fixed place) keeps a table of
   the discs it knows: a count at 0x800C8378, then 8 bytes a disc (three of
   the six bytes of its contents are compared: 0, 1 and 5; byte 6 is the
   number of its record), a table of pointers to the records at 0x800C877C
   and the 40-byte records. The last three entries are unused. A special
   monster is given as a disc of our own: entry 125 gets a signature no CD
   has and points at record 1, which no disc reaches (its entry is all
   zeros), and that record is lent to ours until the disc is taken out.
   After that the game does what it does for its own special discs: the main
   breed still has to be unlocked. */
extern u8 g_ram[0x200000];
#define SH_COUNT 0x0C8378
#define SH_ENTRY 0x0C837C
#define SH_PTRS  0x0C877C
#define SH_REC1  0x0C89A4
static const u8 k_dx_sig[6] = { 0x79, 0x59, 0x01, 0x00, 0x79, 0x57 };
static u8 s_dx_saved[40];
static int s_dx_lent;

static int shrine_table(void)
{
    static const u8 count[4] = { 128, 0, 0, 0 }, rec1[4] = { 0xA4, 0x89, 0x0C, 0x80 };
    return !memcmp(g_ram + SH_COUNT, count, 4) && !memcmp(g_ram + SH_PTRS + 4, rec1, 4) && g_ram[SH_ENTRY + 125 * 8 + 7] == 0xFF;
}

static void dx_return(void)
{
    if (!s_dx_lent) return;
    s_dx_lent = 0;
    u8 *e = g_ram + SH_ENTRY + 125 * 8;
    if (!shrine_table() || e[0] != k_dx_sig[0] || e[6] != 1) return;     /* the Shrine's code is gone */
    memcpy(g_ram + SH_REC1, s_dx_saved, 40);
    memset(e, 0, 6);
    e[6] = 0xFF;
}

static int dx_lend(const u8 *rec)
{
    u8 *e = g_ram + SH_ENTRY + 125 * 8;
    if (!shrine_table()) return 0;
    if (!s_dx_lent) memcpy(s_dx_saved, g_ram + SH_REC1, 40);
    s_dx_lent = 1;
    memcpy(g_ram + SH_REC1, rec, 40);
    e[0] = k_dx_sig[0]; e[1] = k_dx_sig[1]; e[2] = e[3] = e[4] = 0; e[5] = k_dx_sig[5];
    e[6] = 1;
    return 1;
}

/* The ones DX gives only after they were beaten, and only once one of the
   two champions of the Legend Cup (White Suezo, White Mocchi) was beaten too.
   The opponent of a battle is the second monster record (0x80097BE0: breed
   +4, sub-breed +8, life +0xC) and while the battle's code is loaded the two
   fighters' life is at 0x800EDC3C (the player's: now, then the most) and
   0x800EDC84 (the opponent's). The game decides a fight by a knock-out or,
   when the time is up, by who kept the larger share of its life, so that is
   what is looked at when the battle goes away. Which were beaten is kept in
   <data>/dxseen.bin, a byte a monster. */
static u8 s_seen[38 * 8];
static int s_seen_loaded;

static void seen_path(char *path, size_t n) { snprintf(path, n, "%s/dxseen.bin", host_data_dir()); }

static void seen_load(void)
{
    if (s_seen_loaded) return;
    s_seen_loaded = 1;
    char path[300];
    seen_path(path, sizeof path);
    FILE *f = fopen(path, "rb");
    if (f) { if (fread(s_seen, 1, sizeof s_seen, f) != sizeof s_seen) memset(s_seen, 0, sizeof s_seen); fclose(f); }
    const char *e = getenv("RT_DXSEEN");        /* tests: all of them met */
    if (e) memset(s_seen, 1, sizeof s_seen);
}

static int dx_gated(int m, int sb)
{
    /* the list itself says which: its lines end in B */
    for (const char *p = ui_dxmon_txt; p < ui_dxmon_end; ) {
        const char *e = memchr(p, '\n', (size_t)(ui_dxmon_end - p));
        if (!e) e = ui_dxmon_end;
        const char *t = memchr(p, '\t', (size_t)(e - p));
        if (t && e - t >= 83 && t[1] == '!' && e[-1] == 'B'
            && ((hexv(t[2]) << 4) | hexv(t[3])) == m && ((hexv(t[4]) << 4) | hexv(t[5])) == sb) return 1;
        p = e + 1;
    }
    return 0;
}

static void seen_beaten(int m, int sb)
{
    seen_load();
    if (s_seen[m * 8 + sb - 38] || !dx_gated(m, sb)) return;
    s_seen[m * 8 + sb - 38] = 1;
    rt_log("[ui] beat the special monster %d/%d\n", m, sb);
    char path[300];
    seen_path(path, sizeof path);
    FILE *f = fopen(path, "wb");
    if (f) { fwrite(s_seen, 1, sizeof s_seen, f); fclose(f); }
}

static void seen_watch(void)
{
    static int live, km, ks, ph, pm, oh, om;
    const u8 *o = g_ram + 0x097BE0, *b = g_ram + 0x0EDC3C;
    int m = o[4], sb = o[8], life = o[0xC] | o[0xD] << 8;
    int p_hp = b[0] | b[1] << 8, p_max = b[2] | b[3] << 8, o_hp = b[0x48] | b[0x49] << 8, o_max = b[0x4A] | b[0x4B] << 8;
    int ok = m < 38 && sb >= 38 && sb < 46 && !(o[5] | o[6] | o[7] | o[9] | o[10] | o[11])
             && life >= 1 && life <= 999 && o_max == life && o_hp <= o_max && p_max >= 1 && p_max <= 999 && p_hp <= p_max;
    if (ok && (!live || (m == km && sb == ks))) {
        live = 1; km = m; ks = sb; ph = p_hp; pm = p_max; oh = o_hp; om = o_max;
        /* the fanfare of a won fight is playing (2 at 0x8006CF88; 3 is the lost one's):
           no need to wait for the battle's code to go */
        if (g_ram[0x06CF88] == 2 && ph * om > oh * pm) seen_beaten(km, ks);
        return;
    }
    if (!live) return;
    live = 0;                                   /* that battle is over */
    if (ph * om > oh * pm) seen_beaten(km, ks);
}

/* 1 it can be made, 0 it was not beaten yet, -1 beaten but the Legend Cup was not won,
   -2 the disc has no files for it and dxmon.pat is not there */
static int dx_parse(const char *t, u8 *rec)
{
    for (int i = 0; i < 40; i++) rec[i] = (u8)(hexv(t[2 + i * 2]) << 4 | hexv(t[3 + i * 2]));
    if (!dxpat_can(rec[0], rec[1])) return -2;
    if (t[82] != 'B') return 1;
    seen_load();
    if (!s_seen[rec[0] * 8 + rec[1] - 38]) return 0;
    return s_seen[23 * 8 + 42 - 38] || s_seen[25 * 8 + 40 - 38] ? 1 : -1;
}

static void use_disc(int m)
{
    if (m < 0 || m >= s_nmatch) return;
    const char *p = s_disc[s_match[m]], *t = strchr(p, '\t');
    u8 sig[6], rec[40];
    int special = t[1] == '!';
    if (special) {
        if (dx_parse(t, rec) <= 0) { s_dirty = 1; return; }
        memcpy(sig, k_dx_sig, 6);
    } else
    for (int i = 0; i < 6; i++) sig[i] = (u8)(hexv(t[1 + i * 2]) << 4 | hexv(t[2 + i * 2]));
    int n = (int)(t - p);
    if (n > (int)sizeof s_last_disc - 1) n = sizeof s_last_disc - 1;
    memcpy(s_last_disc, p, (size_t)n);
    s_last_disc[n] = 0;
    rt_log("[ui] disc: %s (%02X %02X %02X %02X %02X %02X)\n", s_last_disc, sig[0], sig[1], sig[2], sig[3], sig[4], sig[5]);
    s_screen = SCR_MAIN;
    s_dirty = 1;
    if (s_cd != CD_PROMPT) return;          /* only browsing */
    if (special && !dx_lend(rec)) { s_note = T("The Shrine can't do that right now.", "El Templo no puede hacerlo ahora."); return; }
    cdrom_guest_disc(sig);
    s_cd = CD_GUEST;
    s_note = T("Reading the disc...", "Leyendo el disco...");
    auto_press(0x4000, 2);                  /* cross: the disc is in */
}

/* ---------------- the game's side ---------------- */
void ui_cd_stopped(void)
{
    rt_log("[ui] the drive stopped at frame %u (state %d)\n", g_frame_count, s_cd);
    if (s_cd == CD_GUEST && !cdrom_guest_present()) { s_cd = CD_IDLE; s_note = ""; dx_return(); }   /* it left on its own (see cdrom.c) */
    if (s_cd == CD_GUEST) {
        /* the disc was read and the game wants its own back */
        dx_return();
        cdrom_guest_disc(NULL);
        s_cd = CD_IDLE;
        s_note = "";
        auto_press(0x4000, 45);
    } else {
        const char *e = getenv("RT_GUEST");     /* tests: this disc, without the panel */
        s_cd = CD_PROMPT;
        if (e && e[0] == '!' && strlen(e) >= 81) {       /* a special monster: !<its record> */
            u8 rec[40];
            for (int i = 0; i < 40; i++) rec[i] = (u8)(hexv(e[1 + i * 2]) << 4 | hexv(e[2 + i * 2]));
            if (dx_lend(rec)) { cdrom_guest_disc(k_dx_sig); s_cd = CD_GUEST; return; }
        } else
        if (e && strlen(e) >= 12) {
            u8 sig[6];
            for (int i = 0; i < 6; i++) sig[i] = (u8)(hexv(e[i * 2]) << 4 | hexv(e[i * 2 + 1]));
            cdrom_guest_disc(sig);
            s_cd = CD_GUEST;
            return;
        }
        load_discs();
        s_screen = SCR_DISCS;
    }
    s_dirty = 1;
}

void ui_cd_busy(void)
{
    s_auto_on = 0;
}

u16 ui_pad(u16 phys)
{
    u16 m = s_hold;
    seen_watch();
    dxpat_tick();
    if (s_auto_on) {
        if (s_auto_t >= 0 && s_auto_t % 60 < 6) m |= s_auto_mask;
        if (++s_auto_t > 600) s_auto_on = 0;
    }
    /* the player answered the game's question on the buttons: cross with the
       game's own disc, or triangle to leave */
    if (s_cd == CD_PROMPT && (phys & 0x5000)) {
        s_cd = CD_IDLE;
        if (s_screen != SCR_MAIN) { s_screen = SCR_MAIN; s_dirty = 1; }
    }
    return m;
}

u32 ui_actions(void)
{
    u32 a = s_actions;
    s_actions = 0;
    return a;
}

void ui_host_state(int gpu_hw, int show_fps, int fps, int game_fps)
{
    if (gpu_hw != s_gpu_hw || show_fps != s_show_fps || (show_fps && (fps != s_fps || game_fps != s_game_fps))) s_dirty = 1;
    s_gpu_hw = gpu_hw; s_show_fps = show_fps; s_fps = fps; s_game_fps = game_fps;
}

/* ---------------- screens ---------------- */
static void ico_monster(int x, int y);
static int s_focus;                     /* what the box at the bottom explains */

static int hit(int id, int x, int y, int w, int h)
{
    if (s_nbtn < (int)(sizeof s_btn / sizeof s_btn[0])) { Btn *b = &s_btn[s_nbtn++]; b->x = (s16)x; b->y = (s16)y; b->w = (s16)w; b->h = (s16)h; b->id = id; }
    return s_pressed == id && s_touching && !s_moved;
}

static void header(const char *name, const char *label, const char *value)
{
    pill(6, 5, 84, 20, name, 0);
    pill(150, 5, 60, 20, label, 0);
    field(208, 5, 106, 20, value, -1);
}

static void back_button(int id)
{
    int down = hit(id, 288, 210, 30, 28);
    slot(292, 214, 22, 20, down);
    ico_back(297, 220);
}

static void lines(int x, int y, int x1, const char *const *t, int n)
{
    for (int i = 0; i < n; i++)
        if (t[i]) gtext(x, y + i * 13, x1, i == 0 ? C_INK : C_INK, NOCOL, 1, t[i], -1);
}

static void row(int id, int i, const char *name, const char *value, int on)
{
    int y = 31 + i * 24;
    int down = hit(id, 6, y - 1, 180, 24);
    pill(6, y, 62, 21, name, on || down || s_focus == id);
    field(72, y + 1, 112, 19, value, -1);
}

static void draw_main(void)
{
    static const char *const e_ff[] = { "Fast-forward", "The game runs faster,", "music included.", "Also with SELECT + R." };
    static const char *const e_speed[] = { "Speed", "How fast fast-forward runs.", "Tap to change it.", "Also with SELECT + L." };
    static const char *const e_fps[] = { "Counter", "Shows frames per second at the", "top right of this panel.", NULL };
    static const char *const e_wide[] = { "Screen", "Wide: the picture fills the whole", "top screen and 3D shows more at", "the sides. The game's menus and", "text come out wider." };
    static const char *const d_ff[] = { "Avance r\341pido", "El juego corre m\341s deprisa,", "con su m\372sica.", "Tambi\351n con SELECT + R." };
    static const char *const d_speed[] = { "Velocidad", "Cu\341nto corre el avance r\341pido.", "Toca para cambiarla.", "Tambi\351n con SELECT + L." };
    static const char *const d_fps[] = { "Contador", "Muestra arriba a la derecha de", "este panel las im\341genes por", "segundo." };
    static const char *const d_wide[] = { "Pantalla", "Ancha: la imagen ocupa toda la", "pantalla de arriba y el 3D muestra", "m\341s a los lados. Los men\372s y los", "textos del juego salen m\341s anchos." };
    char t[48], v[24];
    if (!s_show_fps) t[0] = 0;
    else if (s_fps > 0) snprintf(t, sizeof t, "%d fps", s_fps);
    else snprintf(t, sizeof t, "- fps");
    header(T("Options", "Opciones"), T("Rate", "Ritmo"), t);

    row(B_FF, 0, T("Fast", "Avance"), g_fast_forward ? T("on", "activo") : T("off", "no"), g_fast_forward);
    snprintf(v, sizeof v, "x%d", g_ff_draw_every);
    row(B_SPEED, 1, T("Speed", "Veloc."), v, 0);
    row(B_FPS, 2, "Fps", s_show_fps ? T("shown", "visible") : T("hidden", "oculto"), s_show_fps);
    row(B_WIDE, 3, T("Screen", "Pant."), g_wide ? T("wide", "ancha") : "4:3", g_wide);

    panel(192, 30, 122, 122);
    {
        int d;
        d = hit(B_FF, 198, 36, 54, 54); slot(200, 38, 52, 50, d || g_fast_forward); ico_ff(210, 51, 2, C_GOLD);
        d = hit(B_DISCS, 254, 36, 54, 54); slot(256, 38, 52, 50, d || s_cd == CD_GUEST); ico_disc(282, 63, 17);
        d = hit(B_WIDE, 198, 92, 54, 54); slot(200, 94, 52, 50, d || g_wide); ico_screen(210, 105, g_wide);
        d = hit(B_MON, 254, 92, 54, 54); slot(256, 94, 52, 50, d); ico_monster(266, 105);
    }

    panel(6, 158, 308, 76);
    switch (s_focus) {
    case B_FF: lines(14, 164, 306, ES ? d_ff : e_ff, 4); break;
    case B_SPEED: lines(14, 164, 306, ES ? d_speed : e_speed, 4); break;
    case B_FPS: lines(14, 164, 306, ES ? d_fps : e_fps, 4); break;
    case B_WIDE: lines(14, 164, 306, ES ? d_wide : e_wide, 5); break;
    default:
        gtext(14, 164, 306, C_INK, NOCOL, 1, "Monster Rancher 2", -1);
        if (s_note[0]) gtext(14, 177, 306, C_INK, NOCOL, 1, s_note, -1);
        else if (s_last_disc[0]) {
            gtext(14, 177, 306, C_DIMINK, NOCOL, 1, T("Last disc at the Shrine:", "\332ltimo disco del Templo:"), -1);
            gtext(14, 190, 306, C_INK, NOCOL, 1, s_last_disc, -1);
        } else {
            gtext(14, 177, 306, C_INK, NOCOL, 1, T("At the Shrine, the list of discs", "En el Templo, la lista de discos"), -1);
            gtext(14, 190, 306, C_INK, NOCOL, 1, T("shows up here by itself.", "aparece aqu\355 sola."), -1);
        }
        gtext(14, 216, 306, C_DIMINK, NOCOL, 1, T("Tap an icon to use it.", "Toca un icono para usarlo."), -1);
        break;
    }
}

/* the parts of a line of the list: "Artist - Album<TAB>hex" */
static void disc_parts(const char *p, const char **album, int *nalbum, int *nartist, const char **hex)
{
    int n = 0, cut = -1;
    while (p[n] && p[n] != '\t' && p[n] != '\n') { if (cut < 0 && p[n] == ' ' && p[n + 1] == '-' && p[n + 2] == ' ') cut = n; n++; }
    if (cut < 0) { *album = p; *nalbum = n; *nartist = 0; }
    else { *album = p + cut + 3; *nalbum = n - cut - 3; *nartist = cut; }
    *hex = p[n] == '\t' ? p + n + 1 : NULL;
}

static void draw_rows(int x, int y0, int w, int rows, int base_id, int whole)
{
    for (int r = 0; r < rows; r++) {
        int m = s_top + r, y = y0 + r * ROW_H, sel = m == s_sel && m < s_nmatch;
        hit(base_id + r, x, y, w, ROW_H);
        if (m >= s_nmatch) { rbox(x, y, w, ROW_H - 1, C_PAPER, C_PAPER_D, NOCOL, 2); continue; }
        rbox(x, y, w, ROW_H - 1, sel ? C_SLOT_ON : C_CREAM, sel ? C_GOLD : C_PAPER_D, NOCOL, 2);
        const char *p = s_disc[s_match[m]], *album, *hex;
        int na, nart;
        disc_parts(p, &album, &na, &nart, &hex);
        ico_disc(x + 10, y + 8, 5);
        if (whole) gtext(x + 20, y + 3, x + w - 4, sel ? C_CREAM : C_INK, sel ? C_INK : NOCOL, 1, p, -1);
        else gtext(x + 20, y + 3, x + w - 4, sel ? C_CREAM : C_INK, sel ? C_INK : NOCOL, 1, album, na);
    }
}

static void draw_discs(void)
{
    static const char *const e_pick[] = { "Pick the disc you want to", "put in the Shrine. Each", "disc gives a different", "monster.", "Drag the list to scroll it." };
    static const char *const e_look[] = { "These discs are used at the", "Shrine in town: the list", "shows up by itself when", "the game asks for a CD." };
    static const char *const d_pick[] = { "Elige el disco que quieres", "poner en el Templo. De", "cada disco nace un monstruo", "distinto.", "Arrastra la lista para verla." };
    static const char *const d_look[] = { "Estos discos se usan en el", "Templo del pueblo: all\355", "la lista aparece sola cuando", "el juego pide un CD." };
    char t[48];
    snprintf(t, sizeof t, "%d", s_nmatch);
    header(T("Discs", "Discos"), T("List", "Lista"), t);

    /* the disc looked at: the chosen one, or the first on screen */
    int m = s_sel >= 0 && s_sel < s_nmatch ? s_sel : s_top;
    panel(6, 54, 118, 98);
    if (m < s_nmatch) {
        const char *p = s_disc[s_match[m]], *album, *hex;
        int na, nart;
        disc_parts(p, &album, &na, &nart, &hex);
        field(6, 30, 118, 20, album, na);
        gtext_mid(6, 60, 118, 11, C_DIMINK, NOCOL, 1, T("( ARTIST )", "( ARTISTA )"), -1);
        if (gtext_w(p, nart, 1) <= 108) gtext_mid(6, 75, 118, 11, C_INK, NOCOL, 1, p, nart);
        else {
            /* two lines, cut at a space */
            int k = nart;
            while (k > 0 && (p[k] != ' ' || gtext_w(p, k, 1) > 108)) k--;
            if (k == 0) gtext(11, 75, 120, C_INK, NOCOL, 1, p, nart);
            else { gtext_mid(6, 75, 118, 11, C_INK, NOCOL, 1, p, k); gtext_mid(6, 88, 118, 11, C_INK, NOCOL, 1, p + k + 1, nart - k - 1); }
        }
        if (hex && hex[0] == '!') {
            u8 rec[40];
            gtext_mid(6, 108, 118, 11, C_DIMINK, NOCOL, 1, T("( SHRINE )", "( TEMPLO )"), -1);
            gtext_mid(6, 123, 118, 11, C_INK, NOCOL, 1, dx_parse(hex - 1, rec) > 0 ? T("Available", "Disponible") : dx_parse(hex - 1, rec) == -2 ? T("Needs dxmon.pat", "Falta dxmon.pat") : dx_parse(hex - 1, rec) ? T("Needs Legend Cup", "Falta Legend Cup") : T("Not beaten yet", "Sin vencer"), -1);
        } else if (hex && hex[0] && hex[1] && hex[2] && hex[3]) {
            gtext_mid(6, 108, 118, 11, C_DIMINK, NOCOL, 1, T("( LENGTH )", "( DURACI\323N )"), -1);
            snprintf(t, sizeof t, "%c%c:%c%c", hex[0], hex[1], hex[2], hex[3]);
            gtext_mid(6, 123, 118, 11, C_INK, NOCOL, 1, t, -1);
        }
    } else {
        field(6, 30, 118, 20, "-", -1);
        gtext_mid(6, 90, 118, 11, C_DIMINK, NOCOL, 1, T("No disc", "Ning\372n disco"), -1);
    }

    panel(130, 30, 184, 122);
    {
        int d = hit(B_SEARCH, 134, 33, 100, 22);
        pill(136, 35, 96, 18, s_query[0] ? s_query : T("Search...", "Buscar..."), d || s_query[0]);
        d = hit(B_RANDOM, 234, 33, 76, 22);
        pill(236, 35, 72, 18, T("Random", "Al azar"), d);
    }
    draw_rows(136, LIST_Y, 162, ROWS, B_ROW, 0);
    rect(302, LIST_Y, 6, ROWS * ROW_H - 1, C_EDGE);
    rect(303, LIST_Y + 1, 4, ROWS * ROW_H - 3, C_PAPER_D);
    if (s_nmatch > ROWS) {
        int span = ROWS * ROW_H - 3, h = span * ROWS / s_nmatch, y;
        if (h < 12) h = 12;
        y = LIST_Y + 1 + (int)((long long)(span - h) * s_top / (s_nmatch - ROWS));
        rect(303, y, 4, h, C_PILL);
    }

    panel(6, 158, 198, 76);
    int told = 0;
    if (s_sel >= 0 && s_sel < s_nmatch) {
        /* the whole name of the chosen one: the rows cut it */
        const char *p = s_disc[s_match[s_sel]], *album, *hex;
        int na, nart, y = 164;
        disc_parts(p, &album, &na, &nart, &hex);
        for (int ln = 0; ln < 3 && na > 0; ln++, y += 13) {
            int k = na;
            while (k > 1 && gtext_w(album, k, 1) > 182) k--;
            if (k < na) { int q = k; while (q > 0 && album[q] != ' ') q--; if (q > 0) k = q; }
            gtext(14, y, 198, C_INK, NOCOL, 1, album, k);
            album += k; na -= k;
            while (na > 0 && *album == ' ') { album++; na--; }
        }
        gtext(14, y + 3, 198, C_DIMINK, NOCOL, 1, p, nart);
        told = 1;
    }
    if (s_cd == CD_PROMPT) {
        if (!told) lines(14, 164, 198, ES ? d_pick : e_pick, 5);
        int d = hit(B_USE, 208, 158, 108, 38);
        int shut = 0;
        if (s_sel >= 0 && s_sel < s_nmatch) {
            const char *t = strchr(s_disc[s_match[s_sel]], 9);
            u8 rec[40];
            shut = t && t[1] == '!' ? 1 - dx_parse(t, rec) : 0;
        }
        pill(210, 160, 104, 34, shut == 3 ? T("Patch missing", "Falta parche") : shut == 2 ? T("Needs L. Cup", "Falta L. Cup") : shut ? T("Not beaten", "Sin vencer") : s_sel >= 0 ? T("Use disc", "Usar disco") : T("Tap a disc", "Toca un disco"), (s_sel >= 0 && !shut) || d);
        d = hit(B_CANCEL, 208, 198, 80, 36);
        pill(210, 200, 76, 30, T("Cancel", "Cancelar"), d);
        back_button(B_CANCEL);
    } else {
        if (!told) lines(14, 164, 198, ES ? d_look : e_look, 4);
        int d = hit(B_CLEAR, 208, 158, 108, 38);
        pill(210, 160, 104, 34, T("Show all", "Ver todos"), d);
        d = hit(B_BACK, 208, 198, 80, 36);
        pill(210, 200, 76, 30, T("Back", "Volver"), d);
        back_button(B_BACK);
    }
}

/* ---- the monster at the ranch ----
   Read from the game's memory (US version). Its record is at 0x80097A14:
   breed +0x04, fatigue +0x23, stress +0x27, name at 0x80097B78 (a byte a
   letter, 0xFF ends), 24 pairs [learned, times used] at 0x80097B9A in the
   order of the technique grid (4 ranges of 6), and at 0x80097BCC a pointer to
   the breed's techniques: 24 offsets, then entries of 32 bytes that start with
   the name and have the range in byte 17. */
extern u8 g_ram[0x200000];
#define MON 0x97A14u
#define MON_NAME 0x97B78u
#define MON_TECH 0x97B9Au
#define MON_TABLE 0x97BCCu
static int s_mon_tab;
static u32 s_mon_sum;

static void mon_text(const u8 *p, int max, char *out)
{
    int n = 0;
    for (int i = 0; i < max && p[i] != 0xFF; i++) {
        u8 c = p[i];
        out[n++] = c >= 0x0B && c <= 0x24 ? (char)('A' + c - 0x0B) : c >= 0x25 && c <= 0x3E ? (char)('a' + c - 0x25) :
                   c >= 1 && c <= 10 ? (char)('0' + c - 1) : c == 0x43 ? '-' : c == 0x54 ? '\'' : ' ';
    }
    while (n > 0 && out[n - 1] == ' ') n--;
    out[n] = 0;
}

/* the breed's technique table, or -1 when what is there is not one */
static int mon_table(void)
{
    u32 t = (u32)g_ram[MON_TABLE] | ((u32)g_ram[MON_TABLE + 1] << 8) | ((u32)g_ram[MON_TABLE + 2] << 16) | ((u32)g_ram[MON_TABLE + 3] << 24);
    if ((t >> 24) != 0x80 || (t & 3)) return -1;
    t &= 0x1FFFFF;
    if (t < 0x10000 || t > 0x200000 - 96 - 24 * 32) return -1;
    return (int)t;
}

static int mon_entry(int table, int slot)
{
    const u8 *p = g_ram + table + slot * 4;
    u32 off = (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
    if (off < 96 || off > 96 + 32 * 23 || ((off - 96) & 31)) return -1;
    return table + (int)off;
}

static int mon_present(void)
{
    int any = 0;
    if (g_ram[MON + 4] >= 38 || g_ram[MON_NAME] == 0xFF) return 0;
    for (int i = 0; i < 24; i++) {
        if (g_ram[MON_TECH + i * 2] > 1) return 0;
        any |= g_ram[MON_TECH + i * 2];
    }
    return any;
}

static u32 mon_sum(void)
{
    u32 s = g_ram[MON + 0x23] * 131u + (u32)g_ram[MON + 0x27] * 7u + g_ram[MON + 4];
    for (int i = 0; i < 48; i++) s = s * 31 + g_ram[MON_TECH + i];
    for (int i = 0; i < 12; i++) s = s * 31 + g_ram[MON_NAME + i];
    return s;
}

static void ico_monster(int x, int y)
{
    /* a head with two horns and two eyes */
    rect(x + 4, y, 4, 8, C_GOLD); rect(x + 24, y, 4, 8, C_GOLD);
    rect(x + 4, y + 8, 24, 18, C_GOLD); rect(x + 2, y + 10, 28, 14, C_GOLD); rect(x + 8, y + 26, 16, 2, C_GOLD);
    rect(x + 8, y + 12, 5, 6, C_SLOT); rect(x + 19, y + 12, 5, 6, C_SLOT);
    rect(x + 10, y + 13, 2, 2, C_CREAM); rect(x + 21, y + 13, 2, 2, C_CREAM);
    rect(x + 11, y + 21, 10, 2, C_SLOT); rect(x + 12, y + 23, 2, 2, C_CREAM); rect(x + 18, y + 23, 2, 2, C_CREAM);
}

static void bar(int x, int y, int w, int v, int max, u16 col)
{
    rbox(x, y, w, 12, C_PAPER_D, C_EDGE, NOCOL, 1);
    if (v > max) v = max;
    if (v > 0) rect(x + 2, y + 2, (w - 4) * v / max, 8, col);
}

static void draw_monster(void)
{
    static const char *const range[4] = { "Cerca", "Corta", "Media", "Larga" };
    static const char *const e_none[] = { "There is no monster at the", "ranch right now." };
    static const char *const d_none[] = { "No hay ning\372n monstruo en el", "rancho ahora mismo." };
    char t[48], name[16];
    int d;
    d = hit(B_TAB0, 98, 3, 104, 24); pill(100, 5, 100, 20, T("Status", "Estado"), d || s_mon_tab == 0);
    d = hit(B_TAB1, 202, 3, 114, 24); pill(204, 5, 110, 20, T("Techniques", "T\351cnicas"), d || s_mon_tab == 1);
    if (!mon_present()) {
        field(6, 5, 90, 20, "-", -1);
        panel(6, 30, 308, 204);
        lines(14, 38, 306, ES ? d_none : e_none, 2);
        back_button(B_BACK);
        return;
    }
    mon_text(g_ram + MON_NAME, 12, name);
    field(6, 5, 90, 20, name, -1);
    if (s_mon_tab == 0) {
        int fat = g_ram[MON + 0x23], str = (s8)g_ram[MON + 0x27];
        int idx = fat + str * 2, lose = idx >= 280 ? 7 : idx > 70 ? (idx - 70 + 34) / 35 : 0;
        pill(6, 34, 70, 24, T("Stress", "Estr\351s"), 0);
        snprintf(t, sizeof t, "%d", str); field(80, 35, 44, 22, t, -1);
        bar(130, 40, 184, str < 0 ? 0 : str, 100, str >= 35 ? RGB(214, 70, 50) : RGB(96, 160, 84));
        pill(6, 64, 70, 24, T("Fatigue", "Fatiga"), 0);
        snprintf(t, sizeof t, "%d", fat); field(80, 65, 44, 22, t, -1);
        bar(130, 70, 184, fat, 100, fat >= 70 ? RGB(214, 70, 50) : RGB(96, 160, 84));
        pill(6, 94, 70, 24, T("Life", "Vida"), lose > 0);
        if (lose) snprintf(t, sizeof t, T("loses %d extra weeks every week", "pierde %d sem. extra por semana"), lose);
        else snprintf(t, sizeof t, T("no extra wear", "sin desgaste extra"));
        field(80, 95, 234, 22, t, -1);
        panel(6, 126, 282, 108);
        gtext(14, 132, 282, C_INK, NOCOL, 1, T("The wear comes from fatigue plus", "El desgaste sale de la fatiga m\341s"), -1);
        gtext(14, 145, 282, C_INK, NOCOL, 1, T("twice the stress.", "dos veces el estr\351s."), -1);
        snprintf(t, sizeof t, T("Now: %d + 2 x %d = %d", "Ahora: %d + 2 x %d = %d"), fat, str, idx);
        gtext(14, 162, 282, C_INK, NOCOL, 1, t, -1);
        gtext(14, 179, 282, C_DIMINK, NOCOL, 1, T("Above 70, each week that goes by", "Por encima de 70, cada semana que"), -1);
        gtext(14, 192, 282, C_DIMINK, NOCOL, 1, T("takes extra weeks off its life", "pasa le quita semanas de vida de"), -1);
        gtext(14, 205, 282, C_DIMINK, NOCOL, 1, T("(up to 7).", "m\341s (hasta 7)."), -1);
    } else {
        int table = mon_table(), n = 0;
        panel(6, 30, 308, 180);
        gtext(14, 35, 150, C_DIMINK, NOCOL, 1, T("Technique", "T\351cnica"), -1);
        gtext(128, 35, 160, C_DIMINK, NOCOL, 1, T("Uses", "Usos"), -1);
        for (int slot = 0; slot < 24; slot++) {
            if (!g_ram[MON_TECH + slot * 2]) continue;
            int col = n / 11, y = 49 + (n % 11) * 14, x = 12 + col * 150;
            if (col > 1) break;
            int e = table >= 0 ? mon_entry(table, slot) : -1;
            if (e >= 0) mon_text(g_ram + e, 16, t); else snprintf(t, sizeof t, T("Slot %d", "Casilla %d"), slot + 1);
            if (n & 1) shade(x, y - 1, 146, 14, C_PAPER_D, 90);
            gtext(x + 2, y, x + 112, C_INK, NOCOL, 1, t, -1);
            snprintf(t, sizeof t, "%d", g_ram[MON_TECH + slot * 2 + 1]);
            gtext(x + 142 - gtext_w(t, -1, 1), y, x + 146, C_INK, NOCOL, 1, t, -1);
            (void)range;
            n++;
        }
        panel(6, 212, 282, 24);
        gtext(14, 218, 282, C_DIMINK, NOCOL, 1, T("Uses: times it was used in battle.", "Usos: veces que la us\363 en combate."), -1);
    }
    back_button(B_BACK);
}

static const char *const KEY_ROWS[4] = { "1234567890", "qwertyuiop", "asdfghjkl\361", "zxcvbnm&'-" };

static void draw_keys(void)
{
    char t[40];
    pill(6, 5, 60, 20, T("Search", "Buscar"), 0);
    field(64, 5, 196, 20, NULL, 0);
    {
        int x = gtext(70, 10, 254, C_INK, NOCOL, 1, s_query, -1);
        rect(x + 1, 9, 2, 12, C_PILL_ON);
    }
    snprintf(t, sizeof t, "%d", s_nmatch);
    field(264, 5, 50, 20, t, -1);
    draw_rows(6, 29, 308, 3, B_ROW, 1);
    for (int r = 0; r < 4; r++)
        for (int k = 0; k < 10; k++) {
            char lab[2] = { KEY_ROWS[r][k], 0 };
            if (lab[0] >= 'a' && lab[0] <= 'z') lab[0] -= 32;
            int id = B_KEY + (u8)KEY_ROWS[r][k], x = 1 + k * 32, y = 86 + r * 30;
            int d = hit(id, x, y, 32, 30);
            rbox(x + 1, y + 1, 30, 28, d ? C_PILL_ON : C_PAPER, C_EDGE, d ? C_PILL_OL : C_PAPER_L, 2);
            gtext_mid(x + 1, y + 1, 30, 28, C_INK, NOCOL, 0, lab, -1);
        }
    {
        int d = hit(B_KEY_DEL, 0, 206, 84, 34); pill(4, 209, 78, 28, T("Delete", "Borrar"), d);
        d = hit(B_KEY_SPACE, 84, 206, 146, 34); pill(86, 209, 142, 28, T("space", "espacio"), d);
        d = hit(B_KEY_OK, 230, 206, 90, 34); pill(232, 209, 84, 28, T("Done", "Listo"), 1);
    }
}

int ui_render(void)
{
    static int ff = -1, every = -1;
    if (ff != g_fast_forward || every != g_ff_draw_every) { ff = g_fast_forward; every = g_ff_draw_every; s_dirty = 1; }   /* the buttons change them too */
    if (!s_gf_ok && (g_frame_count % 20) == 0 && gf_capture()) s_dirty = 1;
    if (s_screen == SCR_MON && (g_frame_count % 30) == 0) { u32 m = mon_sum(); if (m != s_mon_sum) { s_mon_sum = m; s_dirty = 1; } }
    if (!s_dirty) return 0;
    s_dirty = 0;
    s_nbtn = 0;
    if (!s_bg_ok) make_bg();
    memcpy(g_ui_fb, s_bg, sizeof s_bg);
    if (s_screen == SCR_MON) draw_monster();
    else if (s_screen == SCR_DISCS) draw_discs();
    else if (s_screen == SCR_KEYS) draw_keys();
    else draw_main();
    return 1;
}

/* ---------------- touch ---------------- */
static u32 s_rng = 2463534242u;

static void clamp_top(int rows)
{
    if (s_top > s_nmatch - rows) s_top = s_nmatch - rows;
    if (s_top < 0) s_top = 0;
}

static void action(int id)
{
    s_dirty = 1;
    if (id < B_ROW && s_screen == SCR_MAIN && id != B_MON) s_focus = id;
    if (id >= B_KEY) {
        size_t n = strlen(s_query);
        if (n + 1 < sizeof s_query) { s_query[n] = (char)(id - B_KEY); s_query[n + 1] = 0; filter(); }
        return;
    }
    if (id >= B_ROW) {
        int m = s_top + (id - B_ROW);
        if (m >= s_nmatch) return;
        if (s_screen == SCR_KEYS) {
            /* back to the list, on that disc */
            s_screen = SCR_DISCS;
            s_sel = m;
            s_top = m - 2;
            clamp_top(ROWS);
        } else if (m == s_sel && s_cd == CD_PROMPT) use_disc(m);
        else s_sel = m;
        return;
    }
    switch (id) {
    case B_FF:
        /* the music goes fast with the game */
        g_fast_forward = !g_fast_forward;
        g_ff_music = 0;
        break;
    case B_SPEED: g_ff_draw_every = g_ff_draw_every >= 8 ? 2 : g_ff_draw_every * 2; break;
    case B_FPS: s_actions |= UI_ACT_FPS; break;
    case B_DISCS: load_discs(); s_screen = SCR_DISCS; break;
    case B_SEARCH: s_screen = SCR_KEYS; s_top = 0; break;
    case B_CLEAR: s_query[0] = 0; filter(); break;
    case B_RANDOM:
        if (s_nmatch) {
            s_rng ^= (u32)host_ticks_us() + g_frame_count;
            s_rng ^= s_rng << 13; s_rng ^= s_rng >> 17; s_rng ^= s_rng << 5;
            s_sel = (int)(s_rng % (u32)s_nmatch);
            s_top = s_sel - 2;
            clamp_top(ROWS);
        }
        break;
    case B_USE: if (s_sel >= 0) use_disc(s_sel); break;
    case B_CANCEL:
        s_cd = CD_IDLE;
        s_screen = SCR_MAIN;
        s_hold |= 0x1000;           /* triangle for a moment: no disc */
        break;
    case B_BACK: s_screen = SCR_MAIN; break;
    case B_MON: s_screen = SCR_MON; break;
    case B_WIDE: {
        /* remembered for the next time in <data>/wide.txt */
        char p[300];
        g_wide = !g_wide;
        snprintf(p, sizeof p, "%s/wide.txt", host_data_dir());
        if (g_wide) { FILE *f = fopen(p, "w"); if (f) { fputs("1\n", f); fclose(f); } }
        else remove(p);
        rt_log("[ui] wide picture %s\n", g_wide ? "on" : "off");
        break;
    }
    case B_TAB0: s_mon_tab = 0; break;
    case B_TAB1: s_mon_tab = 1; break;
    case B_KEY_DEL: { size_t n = strlen(s_query); if (n) { s_query[n - 1] = 0; filter(); } break; }
    case B_KEY_SPACE: action(B_KEY + ' '); break;
    case B_KEY_OK: s_screen = SCR_DISCS; s_top = 0; break;
    default: break;
    }
}

static int button_at(int x, int y)
{
    for (int i = s_nbtn - 1; i >= 0; i--) {
        const Btn *b = &s_btn[i];
        if (x >= b->x && x < b->x + b->w && y >= b->y && y < b->y + b->h) return b->id;
    }
    return B_NONE;
}

void ui_touch(int touching, int x, int y)
{
    static int cancel_frames;
    if (s_hold & 0x1000) { if (++cancel_frames > 6) { s_hold &= (u16)~0x1000; cancel_frames = 0; } }
    if (touching && !s_touching) {
        s_tx0 = x; s_ty0 = y;
        s_moved = 0;
        s_drag_top = s_top;
        s_pressed = button_at(x, y);
        s_dirty = 1;
    } else if (touching) {
        if (abs(x - s_tx0) > 10 || abs(y - s_ty0) > 10) { if (!s_moved) s_dirty = 1; s_moved = 1; }
        if (s_screen == SCR_DISCS && s_moved && s_ty0 >= LIST_Y && s_ty0 < LIST_Y + ROWS * ROW_H) {
            int top;
            if (s_tx0 >= 299 && s_nmatch > ROWS)            /* the bar: straight to that place */
                top = (int)((long long)(y - LIST_Y) * (s_nmatch - ROWS) / (ROWS * ROW_H - 1));
            else top = s_drag_top + (s_ty0 - y) / ROW_H;
            int old = s_top;
            s_top = top;
            clamp_top(ROWS);
            if (s_top != old) s_dirty = 1;
        }
    } else if (s_touching) {
        if (s_hold & 0x300) s_hold &= (u16)~0x300;
        else if (!s_moved && s_pressed != B_NONE && button_at(s_tx, s_ty) == s_pressed) action(s_pressed);
        s_pressed = B_NONE;
        s_dirty = 1;
    }
    s_touching = touching;
    if (touching) { s_tx = x; s_ty = y; }
}
