// Dark Reign Advanced Renewal: rally point marker from the 0.x patch
// (tools/rally_marker): a dashed line flowing towards a fluttering yellow flag.
#include "adv_rally.h"

namespace dk::adv {
namespace {
#include "adv_rally_flag.inc"
} // namespace

/* rally_marker.c: see rally_marker.h */

#define LV 16                    /* shadow levels: 0 = none .. 15 = almost black */

namespace {
static unsigned char g_pal[256][3], g_skip[256];
static unsigned char g_col[32768];          /* 15-bit colour -> palette index + 1 (0 = not looked up yet) */
static unsigned char g_lut[LV][256];        /* [level][index] -> the same colour, darker */
static unsigned g_sum = 0xffffffff;
static int g_ok;

static int nearest(int r, int g, int b) {
    int i, best = 0, bd = 0x7fffffff;
    for (i = 1; i < 255; i++) {              /* 0 and 255 are often reserved (black / white or transparent) */
        int dr, dg, db, d;
        if (g_skip[i]) continue;
        dr = g_pal[i][0] - r; dg = g_pal[i][1] - g; db = g_pal[i][2] - b;
        d = 2 * dr * dr + 4 * dg * dg + 3 * db * db;   /* eye-weighted distance */
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}
static int colour(int r, int g, int b) {
    int k;
    r = r < 0 ? 0 : r > 255 ? 255 : r;
    g = g < 0 ? 0 : g > 255 ? 255 : g;
    b = b < 0 ? 0 : b > 255 ? 255 : b;
    k = (r >> 3) << 10 | (g >> 3) << 5 | (b >> 3);
    if (!g_col[k]) g_col[k] = (unsigned char)(nearest(r, g, b) + 1);
    return g_col[k] - 1;
}

} // namespace

void rm_set_palette(const unsigned char *pal, int stride, const unsigned char *skip) {
    unsigned sum = 0; int i, l;
    for (i = 0; i < 256; i++) sum = sum * 31 + pal[i * stride] + (pal[i * stride + 1] << 8) + (pal[i * stride + 2] << 16) + (skip && skip[i] ? 1u << 24 : 0);
    if (g_ok && sum == g_sum) return;
    g_sum = sum; g_ok = 1;
    for (i = 0; i < 256; i++) {
        g_pal[i][0] = pal[i * stride]; g_pal[i][1] = pal[i * stride + 1]; g_pal[i][2] = pal[i * stride + 2];
        g_skip[i] = (unsigned char)(skip && skip[i]);
    }
    for (i = 0; i < 32768; i++) g_col[i] = 0;
    for (i = 0; i < 256; i++) {
        g_lut[0][i] = (unsigned char)i;
        for (l = 1; l < LV; l++)
            g_lut[l][i] = (unsigned char)nearest(g_pal[i][0] * (LV - l) / LV, g_pal[i][1] * (LV - l) / LV, g_pal[i][2] * (LV - l) / LV);
    }
}

static void px(RmSurf *s, int x, int y, int c) {
    if (x >= s->x0 && x < s->x1 && y >= s->y0 && y < s->y1) s->pix[y * s->pitch + x] = (unsigned char)c;
}
static void shade(RmSurf *s, int x, int y, int lv) {
    if (lv <= 0) return;
    if (lv >= LV) lv = LV - 1;
    if (x >= s->x0 && x < s->x1 && y >= s->y0 && y < s->y1) { unsigned char *p = s->pix + y * s->pitch + x; *p = g_lut[lv][*p]; }
}

/* dashed line: dash 8 px, gap 8 px, one pixel step every 40 ms towards the flag; a shadow 1 px down-right;
   the last 6 px are left out so the line stops short of the flag */
void rm_line(RmSurf *s, int x0, int y0, int x1, int y1, unsigned ms) {
    int dx = x1 - x0, dy = y1 - y0, ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy, n = ax > ay ? ax : ay, i;
    int col = colour(255, 185, 40), off = (int)(ms / 40) & 15;
    if (!g_ok || n <= 0) return;
    for (i = 0; i < n - 6; i++) {
        int x, y;
        if (((i - off) & 15) >= 8) continue;
        x = x0 + (dx * i + (dx >= 0 ? n / 2 : -n / 2)) / n; y = y0 + (dy * i + (dy >= 0 ? n / 2 : -n / 2)) / n;
        shade(s, x + 1, y + 1, 8);
        px(s, x, y, col);
    }
}

/* flag: frames 0, 1, 2, 1, ... each 140 ms. Data rows: dx, dy, kind (0 colour, 1 shadow), r-128 / shadow level of 16, g-128, b-128 */
void rm_flag(RmSurf *s, int x, int y, unsigned ms) {
    static const int seq[4] = { 0, 1, 2, 1 };
    int f = seq[(ms / 140) & 3], i, n = g_flagn[f];
    const signed char (*d)[6] = g_flagf[f];
    if (!g_ok) return;
    for (i = 0; i < n; i++) {
        if (d[i][2]) shade(s, x + d[i][0], y + d[i][1], d[i][3] * LV / 16);
        else px(s, x + d[i][0], y + d[i][1], colour(d[i][3] + 128, d[i][4] + 128, d[i][5] + 128));
    }
}

void rm_draw(RmSurf *s, int bx, int by, int fx, int fy, unsigned ms) {
    rm_line(s, bx, by, fx, fy, ms);
    rm_flag(s, fx, fy + 4, ms);          /* the pole's foot a little below the line's end, as in the game */
}

} // namespace dk::adv
