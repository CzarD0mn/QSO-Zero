/* QSO-Zero - screens. Compact layout targets the 320x170 ST7789; the large
 * layout is drawn on a 640x360 canvas and integer-scaled to HDMI. */
#include "views.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "core/clock.h"
#include "dsp/js8.h"
#include "dsp/wspr.h"
#include "audio/audio.h"
#include "core/log.h"
#include "gps/gps.h"
#include "rig/rigctl.h"
#include "theme.h"
#include "net/uplink.h"

float audio_rx_level(void);

/* ------------------------------------------------------------------ */
/* helpers                                                              */
/* ------------------------------------------------------------------ */

static void fmt_freq(int64_t hz, char *out)
{
    long long mhz = hz / 1000000, khz = (hz / 1000) % 1000, h = hz % 1000;
    sprintf(out, "%lld.%03lld.%03lld", mhz, khz, h);
}

static void fmt_utc(double t, char *out, int secs)
{
    time_t tt = (time_t)t;
    struct tm tm;
    gmtime_r(&tt, &tm);
    if (secs) sprintf(out, "%02d:%02d:%02d", tm.tm_hour, tm.tm_min, tm.tm_sec);
    else sprintf(out, "%02d%02d%02d", tm.tm_hour, tm.tm_min, tm.tm_sec);
}

static uint16_t line_color(const rxline_t *l)
{
    if (l->flags & LINE_TX) return C_MAGENTA;
    if (l->flags & LINE_TOME) return C_SUN;
    if (l->flags & LINE_SYS) return C_ORANGE;
    if (l->flags & LINE_CQ) return C_CYAN;
    if (l->flags & LINE_HB) return C_PURPLE;
    if (l->flags & LINE_PARTIAL) return C_DIM;
    return C_TEXT;
}

static int band_bw(const app_t *a)
{
    if (a->mode == MODE_FT8) return 50;
    if (a->mode == MODE_FT4) return 83;
    if (a->mode == MODE_WSPR) return 6;
    if (a->mode == MODE_BCN) return 50;
    return (int)js8_submode_info((js8_submode_t)a->js8_sub)->bandwidth;
}

static const char *sub_short(int s)
{
    static const char *n[] = {"NORM", "FAST", "TURBO", "SLOW"};
    return s >= 0 && s < 4 ? n[s] : "?";
}

/* striped synthwave sun, radius r, centred at (cx, cy), top half only */
static void draw_sun(surface_t *s, int cx, int cy, int r)
{
    for (int y = -r; y <= 0; ++y) {
        int d = y + r;                       /* 0 at top .. r at horizon */
        if (d > r * 2 / 5) {                 /* stripes on the lower part */
            int k = (d - r * 2 / 5) * 4 / (r - r * 2 / 5 + 1);   /* 0..3 */
            if ((d % 4) < 1 + k / 2 && d % 4 != 3) continue;
        }
        int half = (int)sqrt((double)(r * r - y * y));
        gfx_hline(s, cx - half, cy + y, 2 * half + 1, gfx_lerp(C_SUN, C_MAGENTA, d * 255 / (r + 1)));
    }
}

static void draw_waterfall(app_t *a, surface_t *s, int x, int y, int w, int h)
{
    const uint16_t *pal = theme_wf_palette();
    for (int r = 0; r < h; ++r) {
        int src = (a->wf_head - r + WF_ROWS) % WF_ROWS;
        uint16_t *dst = s->px + (size_t)(y + r) * s->w + x;
        for (int i = 0; i < w; ++i) dst[i] = pal[a->wf[src][i * WF_BINS / w]];
    }
    /* 500 Hz grid ticks */
    for (int f = 500; f < 3000; f += 500) {
        int px = x + (int)(f / WF_FMAX * w);
        for (int r = 0; r < h; r += 3) gfx_pixel(s, px, y + r, C_GRID);
    }
    /* RX (cyan, top) and TX (magenta, bottom) passband markers */
    int bw = band_bw(a);
    int rx0 = x + (int)(a->rx_off / WF_FMAX * w), rx1 = x + (int)((a->rx_off + bw) / WF_FMAX * w);
    int tx0 = x + (int)(a->tx_off / WF_FMAX * w), tx1 = x + (int)((a->tx_off + bw) / WF_FMAX * w);
    if (rx1 <= rx0) rx1 = rx0 + 1;
    if (tx1 <= tx0) tx1 = tx0 + 1;
    gfx_fill(s, rx0, y, rx1 - rx0 + 1, 2, C_CYAN);
    gfx_vline(s, rx0, y, 5, C_CYAN);
    gfx_vline(s, rx1, y, 5, C_CYAN);
    gfx_fill(s, tx0, y + h - 2, tx1 - tx0 + 1, 2, C_MAGENTA);
    gfx_vline(s, tx0, y + h - 5, 5, C_MAGENTA);
    gfx_vline(s, tx1, y + h - 5, 5, C_MAGENTA);
}

static void draw_period_bar(app_t *a, surface_t *s, int x, int y, int w, int h)
{
    double P = mode_period(a);
    double pos = clk_period_pos(P, NULL);
    int fill = (int)(pos / P * w);
    gfx_fill(s, x, y, w, h, C_PANEL);
    if (a->tx_active) gfx_hgrad(s, x, y, fill, h, C_RED, C_MAGENTA);
    else gfx_hgrad(s, x, y, fill, h, C_PURPLE, C_ORANGE);
}

/* word-wrap helper: returns length of the next row (<= room) */
static int wrap_len(const char *t, int room)
{
    int len = (int)strlen(t);
    if (len <= room) return len;
    int cut = room;
    while (cut > room / 2 && t[cut] != ' ') --cut;
    return cut > room / 2 ? cut : room;
}

static int wrap_rows(const char *t, int room, int maxrows)
{
    int rows = 0;
    while (*t && rows < maxrows) {
        int n = wrap_len(t, room);
        t += n;
        while (*t == ' ') ++t;
        ++rows;
    }
    return rows ? rows : 1;
}

/* hl: our callsign, drawn as a yellow tag wherever it appears (NULL = none) */
static int draw_wrapped(surface_t *s, int x, int y, const char *t, int room, int maxrows, uint16_t c, const char *hl)
{
    const char *t0 = t;
    int rows = 0, hp[8], nh = 0, hlen = hl ? (int)strlen(hl) : 0;
    for (int p = hl ? call_find(t0, hl, 0) : -1; p >= 0 && nh < 8; p = call_find(t0, hl, p + 1)) hp[nh++] = p;
    while (*t && rows < maxrows) {
        int n = wrap_len(t, room), off = (int)(t - t0), yy = y + rows * FONT_H;
        gfx_text_n(s, x, yy, t, n, c, 1);
        for (int k = 0; k < nh; ++k) {                    /* the part of each callsign on this row */
            int a0 = hp[k] > off ? hp[k] : off, a1 = hp[k] + hlen < off + n ? hp[k] + hlen : off + n;
            if (a1 <= a0) continue;
            gfx_fill(s, x + (a0 - off) * FONT_W - 1, yy - 1, (a1 - a0) * FONT_W + 2, FONT_H, C_SUN);
            gfx_text_n(s, x + (a0 - off) * FONT_W, yy, t0 + a0, a1 - a0, C_BG, 1);
        }
        t += n;
        while (*t == ' ') ++t;
        ++rows;
    }
    return rows;
}

/* where each decode line was last drawn, for mouse clicks (uConsole) */
static struct { int line, x0, y0, x1, y1; } g_hits[64];
static int g_nhits;

int ui_line_at(int x, int y)
{
    for (int k = 0; k < g_nhits; ++k)
        if (x >= g_hits[k].x0 && x < g_hits[k].x1 && y >= g_hits[k].y0 && y < g_hits[k].y1) return g_hits[k].line;
    return -1;
}

/* one decode line at x, yy, w wide, nr rows (selection, "to us" bar, our call tagged) */
static void draw_row(app_t *a, surface_t *s, int i, int x, int yy, int w, int nr, int wide)
{
    int prew = wide ? 21 : 9, room = w / FONT_W - prew - 1;
    const rxline_t *l = &a->lines[i];
    if (g_nhits < 64) g_hits[g_nhits++] = (typeof(g_hits[0])){i, x, yy - 1, x + w, yy - 1 + FONT_H * nr};
    int tome = (l->flags & LINE_TOME) && !(l->flags & (LINE_TX | LINE_SYS));
    if (tome) {                                           /* addressed to us: a solid yellow bar */
        gfx_fill(s, x, yy - 1, w, FONT_H * nr, i == a->sel ? C_ORANGE : C_SUN);
        if (i == a->sel) { gfx_vline(s, x, yy - 1, FONT_H * nr, C_CYAN); gfx_vline(s, x + 1, yy - 1, FONT_H * nr, C_CYAN); }
    } else if (i == a->sel) {
        gfx_fill(s, x, yy - 1, w, FONT_H * nr, C_PANEL2);
        gfx_vline(s, x, yy - 1, FONT_H * nr, C_CYAN);
    }
    char pre[40];
    if (wide) {
        char t[12];
        fmt_utc(l->utc, t, 0);
        if (l->flags & LINE_TX) snprintf(pre, sizeof pre, "%s  TX      %4.0f ", t, l->freq);
        else if (l->flags & LINE_SYS) snprintf(pre, sizeof pre, "%s  **           ", t);
        else snprintf(pre, sizeof pre, "%s %+3d %+4.1f %4.0f ", t, l->snr, l->dt, l->freq);
    } else {
        if (l->flags & LINE_TX) snprintf(pre, sizeof pre, " TX %4.0f ", l->freq);
        else if (l->flags & LINE_SYS) snprintf(pre, sizeof pre, " **      ");
        else snprintf(pre, sizeof pre, "%+3d %4.0f ", l->snr, l->freq);
    }
    gfx_text(s, x + 2, yy, pre, tome ? C_BG : (l->flags & LINE_TX) ? C_MAGENTA : C_FAINT, 1);
    draw_wrapped(s, x + 2 + prew * FONT_W, yy, l->text, room, nr, tome ? C_BG : line_color(l),
                 (l->flags & LINE_MENTION) && !tome ? a->cfg.callsign : NULL);
}

static void list_empty_msg(app_t *a, surface_t *s, int x, int y)
{
    gfx_text(s, x + 4, y + FONT_H, a->mode == MODE_WSPR ? (a->cfg.wspr_rx ? "WSPR: spots every 2 min   ^W beacon" : "WSPR RX off   ^W beacon")
                                   : a->nlines ? "no CQ calls yet   (/cqonly to show all)" : "listening...", C_FAINT, 1);
}

/* Large layout, FT8 / FT4 / WSPR: two columns. The newest decode is at the
 * bottom of the left column; older ones rise to the top left, then carry on
 * from the bottom of the right column up to the top right. Up / down work as
 * in the single list (up = older). If the selected line is older than what
 * fits, the view moves to keep it on screen. */

/* which decode sits in each cell of the two-column view (for left / right);
 * g_cells_ok is 0 when the last frame used a single list */
static int g_cell[2][32], g_cell_rows, g_cells_ok;

static void draw_list_2col(app_t *a, surface_t *s, int x, int y, int w, int rows)
{
    g_nhits = 0;
    g_cells_ok = 1;
    g_cell_rows = rows < 32 ? rows : 32;
    for (int c = 0; c < 2; ++c) for (int r = 0; r < 32; ++r) g_cell[c][r] = -1;
    int gap = 10, cw = (w - gap) / 2;
    int vis[MAX_LINES], nv = 0, selp = -1;
    for (int i = a->nlines - 1; i >= 0; --i)                /* newest first */
        if (line_shown(a, &a->lines[i])) { if (i == a->sel) selp = nv; vis[nv++] = i; }
    if (a->sel >= 0 && selp < 0) a->sel = -1;
    if (nv == 0) { list_empty_msg(a, s, x, y); return; }
    int cap = 2 * rows, start = selp >= cap ? selp - cap + 1 : 0;
    gfx_vline(s, x + cw + gap / 2, y - 1, rows * FONT_H, C_GRID);   /* the column divider */
    for (int k = 0; k < cap && start + k < nv; ++k) {
        int col = k / rows, row = rows - 1 - k % rows;    /* bottom up, left column first */
        if (row < 32) g_cell[col][row] = vis[start + k];
        draw_row(a, s, vis[start + k], x + col * (cw + gap), y + row * FONT_H, cw, 1, 1);
    }
}

static void draw_list(app_t *a, surface_t *s, int x, int y, int w, int rows, int wide)
{
    g_nhits = 0;
    g_cells_ok = 0;
    int cols = w / FONT_W;
    int prew = wide ? 21 : 9;               /* prefix columns */
    int room = cols - prew - 1;
    /* the lines the CQ-only filter lets through, oldest first */
    int vis[MAX_LINES], nv = 0, selp = -1;
    for (int i = 0; i < a->nlines; ++i)
        if (line_shown(a, &a->lines[i])) { if (i == a->sel) selp = nv; vis[nv++] = i; }
    if (a->sel >= 0 && selp < 0) a->sel = -1;   /* the selected line was filtered out */
    int last = nv - 1;
    if (selp >= 0 && selp < last - rows + 1) last = selp + rows - 1;
    if (selp > last) last = selp;
    if (last > nv - 1) last = nv - 1;
    /* walk back from 'last' until the rows are used (lines wrap up to 4 rows) */
    int first = last, used = 0;
    while (first >= 0) {
        int need = wrap_rows(a->lines[vis[first]].text, room, 4);
        if (used + need > rows) { if (first == last) { used = rows; } break; }
        used += need;
        --first;
    }
    ++first;
    int yy = y + (rows - used) * FONT_H;    /* newest line sits on the bottom row */
    if (nv == 0) { list_empty_msg(a, s, x, y); return; }
    for (int p = first; p <= last; ++p) {
        int i = vis[p];
        int nr = wrap_rows(a->lines[i].text, room, 4);
        if (yy + nr * FONT_H > y + rows * FONT_H) nr = (y + rows * FONT_H - yy) / FONT_H;
        if (nr <= 0) break;
        draw_row(a, s, i, x, yy, w, nr, wide);
        yy += nr * FONT_H;
    }
}

static void draw_input(app_t *a, surface_t *s, int x, int y, int w)
{
    gfx_fill(s, x, y, w, FONT_H + 2, C_PANEL);
    int cols = w / FONT_W - 3;
    if (a->input_len || a->status_until < clk_mono()) {
        int xx = gfx_text(s, x + 2, y + 2, ">", C_MAGENTA, 1) + 2;
        const char *t = a->input;
        if (a->input_len > cols) t += a->input_len - cols;
        xx = gfx_text_n(s, xx, y + 2, t, cols, C_TEXT, 1);
        if (((int)(clk_mono() * 2)) & 1) gfx_fill(s, xx, y + 1, 5, 8, C_CYAN);
        if (!a->input_len) {
            const char *hint = mode_is_ft(a->mode) ? "ENT reply  ^Q CQ  TAB mode  ESC setup"
                             : a->mode == MODE_JS8 ? "type msg  ^E HB  ^Q CQ  ESC setup"
                             : a->mode == MODE_BCN ? "</> map band  PgUp/Dn hold a band  ESC setup"
                                                   : "^W beacon  ^U tune  ESC setup";
            gfx_text_n(s, xx + 8, y + 2, hint, cols - 3, C_FAINT, 1);
        }
    } else {
        /* too long for the line: scroll it like a news ticker - hold the start,
         * move along one character at a time, hold the end, then start over */
        int fit = cols + 2, len = (int)strlen(a->status), off = 0;
        if (len > fit) {
            int over = len - fit;
            double cycle = 2 * STATUS_PAUSE_S + over / STATUS_SCROLL_CPS;
            double t = fmod(clk_mono() - a->status_t0, cycle);
            off = t < STATUS_PAUSE_S ? 0 : (int)((t - STATUS_PAUSE_S) * STATUS_SCROLL_CPS);
            if (off > over) off = over;
            a->dirty = 1;                                    /* keep redrawing while it moves */
        }
        gfx_text_n(s, x + 2, y + 2, a->status + off, fit, C_SUN, 1);
    }
}

/* ------------------------------------------------------------------ */
/* compact 320x170                                                      */
/* ------------------------------------------------------------------ */

static int draw_battery(app_t *a, surface_t *s, int x_right, int y, int sc);

static void render_compact_main(app_t *a, surface_t *s)
{
    char buf[64];
    int nb;
    const band_t *bt = band_table(&nb);
    gfx_clear(s, C_BG);
    /* header */
    int x = gfx_chip(s, 0, 1, mode_name(a->mode), C_MAGENTA, C_BG, 1);
    if (a->mode == MODE_JS8) x = gfx_chip(s, x + 2, 1, sub_short(a->js8_sub), C_PURPLE, C_BG, 1);
    if (a->mode == MODE_JS8 && a->cfg.ghostnet) x = gfx_chip(s, x + 2, 1, "GN", C_MAGENTA, C_BG, 1);
    if (a->mode == MODE_JS8 && a->cfg.js8_autoreply) x = gfx_chip(s, x + 2, 1, "A", C_MINT, C_BG, 1);
    if (mode_is_ft(a->mode) && a->cfg.cq_only) x = gfx_chip(s, x + 2, 1, "CQ", C_SUN, C_BG, 1);
    x = gfx_text(s, x + 4, 2, bt[a->band].name, C_CYAN, 1);
    fmt_freq(a->dial_hz, buf);
    gfx_text(s, x + 6, 2, buf, C_SUN, 1);
    fmt_utc(clk_now(), buf, 1);
    gfx_text(s, s->w - gfx_text_w(buf, 1) - 1, 2, buf, C_TEXT, 1);
    int gx = s->w - gfx_text_w(buf, 1) - 26;
    gfx_chip(s, gx, 1, clk_source() == CLK_GPS ? "GPS" : "SYS", clk_locked() ? C_MINT : C_ORANGE, C_BG, 1);
    int bl = draw_battery(a, s, gx - 1, 1, 1);
    if (a->tx_active) gfx_chip(s, bl - 18, 1, "TX", C_RED, C_BG, 1);
    gfx_hgrad(s, 0, 11, s->w, 1, C_MAGENTA, C_CYAN);

    draw_waterfall(a, s, 0, 12, s->w, 42);
    draw_period_bar(a, s, 0, 55, s->w, 2);
    draw_list(a, s, 0, 59, s->w, 11, 0);
    draw_input(a, s, 0, s->h - FONT_H - 2, s->w);
}

/* Battery: "87%" + a small cell, right-aligned so it ends at x_right.
 * Returns the left edge, or x_right if there's no battery. */
static int draw_battery(app_t *a, surface_t *s, int x_right, int y, int sc)
{
    const batt_t *b = &a->batt.now;
    if (!b->present || b->percent < 0) return x_right;
    uint16_t c = b->charging ? C_MINT : b->percent > 50 ? C_MINT : b->percent > 20 ? C_SUN : C_RED;
    int bw = 11 * sc, bh = 7 * sc, by = y + sc;
    int bx = x_right - bw - sc;
    gfx_rect(s, bx, by, bw, bh, c);
    gfx_fill(s, bx + bw, by + 2 * sc, sc, 3 * sc, c);                    /* + terminal */
    int fw = (bw - 2 * sc) * b->percent / 100;
    if (fw > 0) gfx_fill(s, bx + sc, by + sc, fw, bh - 2 * sc, c);
    if (b->charging) {                                                   /* bolt-ish mark */
        gfx_fill(s, bx + bw / 2 - sc, by + sc, sc, bh - 2 * sc, C_BG);
        gfx_fill(s, bx + bw / 2, by + sc, sc, bh - 2 * sc, C_BG);
    }
    char t[8];
    snprintf(t, sizeof t, "%d%%", b->percent);
    int tx = bx - gfx_text_w(t, sc) - 2 * sc;
    gfx_text(s, tx, y + sc, t, b->percent <= 20 && !b->charging ? C_RED : C_TEXT, sc);
    return tx;
}

/* ------------------------------------------------------------------ */
/* large 640x360                                                        */
/* ------------------------------------------------------------------ */

static void meter(surface_t *s, int x, int y, int w, const char *label, float v, uint16_t c, const char *val)
{
    gfx_text(s, x, y, label, C_DIM, 1);
    int bx = x + 30, bw = w - 30 - 40;
    gfx_fill(s, bx, y + 1, bw, 6, C_PANEL2);
    int f = (int)(fmax(0, fmin(1, v)) * bw);
    gfx_hgrad(s, bx, y + 1, f, 6, C_PURPLE, c);
    gfx_text(s, bx + bw + 4, y, val, C_TEXT, 1);
}

static void render_large_main(app_t *a, surface_t *s)
{
    char buf[96];
    gfx_clear(s, C_BG);

    /* header with sun logo */
    gfx_fill(s, 0, 0, s->w, 28, C_PANEL);
    draw_sun(s, 20, 24, 14);
    gfx_text(s, 40, 4, "QSO", C_MAGENTA, 2);
    gfx_text(s, 40 + 3 * 12, 4, "ZERO", C_CYAN, 2);
    /* the mode, what's switched on (CQ ONLY, JS8 speed, GHOSTNET, AUTO) and
     * the frequency are in the station panel, beside / under the callsign */
    fmt_utc(clk_now(), buf, 1);
    gfx_text(s, s->w - gfx_text_w(buf, 2) - 6, 7, buf, C_TEXT, 2);
    gfx_text(s, s->w - gfx_text_w(buf, 2) - 30, 11, "UTC", C_DIM, 1);
    draw_battery(a, s, s->w - gfx_text_w(buf, 2) - 36, 6, 2);
    gfx_hgrad(s, 0, 28, s->w, 2, C_MAGENTA, C_CYAN);

    /* waterfall */
    int wx = 8, wy = 36, ww = 320, wh = 112;
    gfx_rect(s, wx - 1, wy - 1, ww + 2, wh + 2, C_GRID);
    draw_waterfall(a, s, wx, wy, ww, wh);
    for (int f = 500; f < 3000; f += 500) {
        int px = wx + f * ww / 3000;
        snprintf(buf, sizeof buf, "%d", f);
        gfx_text(s, px - gfx_text_w(buf, 1) / 2, wy + wh + 3, buf, C_FAINT, 1);
    }
    draw_period_bar(a, s, wx, wy + wh + 13, ww, 3);

    /* station panel */
    int px = 340, py = 36, pw = 292;
    gfx_fill(s, px, py - 1, pw, 132, C_PANEL);
    gfx_text(s, px + 6, py + 4, a->cfg.callsign, C_CYAN, 2);
    gfx_text(s, px + 6 + gfx_text_w(a->cfg.callsign, 2) + 10, py + 8, a->cfg.grid, C_SUN, 1);
    fmt_freq(a->dial_hz, buf);                           /* the dial frequency, under the callsign */
    gfx_text(s, px + 6, py + 24, buf, C_SUN, 2);
    gfx_text(s, px + 6 + gfx_text_w(buf, 2) + 6, py + 28, "MHz", C_DIM, 1);
    {   /* right side, across from the callsign: the mode, then what's on */
        const char *mn = mode_name(a->mode);
        gfx_text(s, px + pw - 6 - gfx_text_w(mn, 2), py + 4, mn, C_MAGENTA, 2);
        const char *on[4];
        uint16_t oc[4];
        int n = 0;
        if (a->mode == MODE_JS8) { on[n] = sub_short(a->js8_sub); oc[n++] = C_PURPLE; }
        if (a->mode == MODE_JS8 && a->cfg.ghostnet) { on[n] = "GHOSTNET"; oc[n++] = C_MAGENTA; }
        if (a->mode == MODE_JS8 && a->cfg.js8_autoreply) { on[n] = "AUTO"; oc[n++] = C_MINT; }
        if (mode_is_ft(a->mode) && a->cfg.cq_only) { on[n] = "CQ ONLY"; oc[n++] = C_SUN; }
        int rx = px + pw - 6;
        for (int k = n - 1; k >= 0; --k) {               /* right-aligned, two spaces apart */
            rx -= gfx_text_w(on[k], 1);
            gfx_text(s, rx, py + 28, on[k], oc[k], 1);
            rx -= gfx_text_w("  ", 1);
        }
    }
    snprintf(buf, sizeof buf, "RIG %s  PTT %s", a->rig_ok ? "ONLINE" : "OFFLINE", ptt_name(a->radio->ptt));
    gfx_text(s, px + 6, py + 43, buf, a->rig_ok ? C_MINT : C_ORANGE, 1);
    gps_state_t g;
    gps_get(&g);
    if (clk_source() == CLK_GPS)
        snprintf(buf, sizeof buf, "GPS %s %d sats  clk %+.3fs", g.fix ? "FIX" : "NOFIX", g.sats, clk_offset());
    else
        snprintf(buf, sizeof buf, "CLOCK: system (%s)", !a->gps_ok ? "no GPS time" : gps_data() == GPS_DATA_NONE ? "no GPS data"
                                                        : gps_data() == GPS_DATA_BAD ? "GPS baud?" : "GPS: no fix yet");
    gfx_text(s, px + 6, py + 52, buf, clk_locked() ? C_MINT : C_ORANGE, 1);

    float lvl = audio_rx_level();
    snprintf(buf, sizeof buf, "%3.0f%%", lvl * 100);
    meter(s, px + 6, py + 63, pw - 12, "RX", lvl / 0.7f, lvl > 0.7f ? C_RED : C_MINT, buf);
    snprintf(buf, sizeof buf, "%3.0f%%", a->cfg.tx_level * 100);
    meter(s, px + 6, py + 73, pw - 12, "TXL", a->cfg.tx_level, C_MAGENTA, buf);
    snprintf(buf, sizeof buf, "%.1f", a->swr);
    meter(s, px + 6, py + 83, pw - 12, "SWR", a->tx_active ? (a->swr - 1) / 2 : 0, a->swr > 2 ? C_RED : C_CYAN, a->tx_active ? buf : "--");

    const char *seqn[] = {"idle", "calling CQ", "calling", "sent report", "sent R-report", "sent RR73", "sent 73"};
    if (mode_is_ft(a->mode) && a->seq.st != SEQ_IDLE)
        snprintf(buf, sizeof buf, "QSO %s: %s (try %d)", a->seq.dx[0] ? a->seq.dx : "-", seqn[a->seq.st], a->seq.tries);
    else if (a->mode == MODE_WSPR)
        snprintf(buf, sizeof buf, "WSPR beacon %s  %d dBm  %d%%", a->wspr_beacon ? "ON" : "off", wspr_valid_dbm(a->cfg.wspr_dbm), a->cfg.wspr_tx_pct);
    else if (a->mode == MODE_JS8 && a->cfg.js8_autoreply)
        snprintf(buf, sizeof buf, "AUTO-REPLY on%s  sent %d  queue %d", a->cfg.js8_hb_ack ? " +HB ACK" : "", a->autoreplies, a->ntxq);
    else
        snprintf(buf, sizeof buf, "TX queue: %d", a->ntxq);
    gfx_text(s, px + 6, py + 98, buf, a->ntxq ? C_PINK : C_DIM, 1);
    snprintf(buf, sizeof buf, "RX %4d Hz   TX %4d Hz   decode %.0f ms", a->rx_off, a->tx_off, a->last_decode_ms);
    gfx_text(s, px + 6, py + 110, buf, C_DIM, 1);
    if (a->mode == MODE_WSPR && a->cfg.wsprnet_upload) {
        uplink_stats_t u;
        uplink_get(&u);
        snprintf(buf, sizeof buf, "wsprnet: %s  sent %d%s  dropped %d", u.last_check == 0 ? "checking" : u.online ? "ONLINE" : "offline",
                 u.sent_https + u.sent_http, u.sent_http ? " (http)" : u.sent_https ? " (https)" : "", u.dropped);
        gfx_text(s, px + 6, py + 121, buf, u.online ? C_MINT : C_DIM, 1);
    }
    {   /* TX / DEC, just left of the mode name */
        const char *ind = a->tx_active ? "TX" : a->decoding ? "DEC" : NULL;
        if (ind) {
            int cx = px + pw - 6 - gfx_text_w(mode_name(a->mode), 2) - 8 - (gfx_text_w(ind, 2) + 6);
            gfx_chip(s, cx, py + 3, ind, a->tx_active ? C_RED : C_PURPLE, C_BG, 2);
        }
    }

    /* decode table */
    int ty = 176;
    gfx_hgrad(s, 8, ty - 4, s->w - 16, 1, C_GRID, C_BG);
    if (a->mode != MODE_JS8) {                           /* JS8's long messages keep one wide column */
        int cw = (s->w - 16 - 10) / 2;
        gfx_text(s, 10, ty, "UTC    SNR  DT  FREQ MESSAGE", C_FAINT, 1);
        gfx_text(s, 8 + cw + 10 + 2, ty, "UTC    SNR  DT  FREQ MESSAGE", C_FAINT, 1);
        draw_list_2col(a, s, 8, ty + 11, s->w - 16, 16);
    } else {
        gfx_text(s, 10, ty, "UTC    SNR  DT  FREQ MESSAGE", C_FAINT, 1);
        draw_list(a, s, 8, ty + 11, s->w - 16, 16, 1);
    }
    draw_input(a, s, 0, s->h - FONT_H - 3, s->w);
}

/* ------------------------------------------------------------------ */
/* BCN: NCDXF / IARU beacons - short waterfall, the beacon now, a map   */
/* ------------------------------------------------------------------ */

/* crude continents, (lon, lat) in degrees, one polygon after another */
static const int16_t k_land[][2] = {
    {-168,65}, {-165,70}, {-150,71}, {-130,70}, {-115,73}, {-95,72}, {-85,70}, {-80,73}, {-65,68}, {-62,60}, {-55,52},
    {-66,45}, {-70,42}, {-76,38}, {-80,32}, {-81,25}, {-84,30}, {-90,29}, {-97,27}, {-97,21}, {-92,18}, {-88,21},
    {-87,16}, {-83,10}, {-78,8}, {-80,7}, {-85,10}, {-92,14}, {-105,20}, {-110,24}, {-115,30}, {-118,34}, {-124,40},
    {-124,48}, {-130,55}, {-140,60}, {-150,60}, {-158,57}, {-165,60}, {-55,60}, {-45,60}, {-20,70}, {-20,80},
    {-60,82}, {-70,77}, {-55,70}, {-78,8}, {-72,12}, {-62,11}, {-52,5}, {-35,-5}, {-38,-13}, {-41,-22}, {-48,-26},
    {-58,-34}, {-62,-40}, {-66,-46}, {-68,-55}, {-74,-50}, {-73,-40}, {-71,-30}, {-70,-18}, {-76,-14}, {-81,-5},
    {-80,0}, {-10,36}, {-9,43}, {-2,44}, {-5,48}, {0,50}, {5,53}, {8,57}, {5,62}, {12,66}, {20,70}, {30,71}, {40,67},
    {60,70}, {80,73}, {100,77}, {120,73}, {140,72}, {160,70}, {180,68}, {180,65}, {170,60}, {160,58}, {156,51},
    {140,53}, {142,47}, {135,43}, {129,35}, {122,40}, {120,30}, {110,20}, {108,11}, {104,9}, {101,14}, {100,3},
    {104,1}, {98,8}, {92,20}, {88,22}, {80,15}, {77,8}, {73,20}, {67,25}, {57,25}, {52,30}, {48,30}, {56,23}, {59,22},
    {52,16}, {43,13}, {39,21}, {34,28}, {35,33}, {33,36}, {27,36}, {26,40}, {23,38}, {22,36}, {19,40}, {16,38},
    {12,44}, {8,44}, {3,42}, {0,39}, {-5,36}, {-17,21}, {-17,14}, {-12,7}, {-4,5}, {8,4}, {10,-2}, {13,-12}, {12,-18},
    {15,-27}, {18,-34}, {25,-34}, {32,-28}, {35,-22}, {40,-15}, {40,-5}, {51,11}, {43,12}, {37,20}, {33,31}, {20,32},
    {10,37}, {-2,35}, {-10,33}, {-13,27}, {114,-22}, {122,-17}, {130,-12}, {137,-12}, {142,-11}, {146,-19}, {153,-26},
    {150,-37}, {141,-38}, {135,-34}, {129,-32}, {115,-34}, {130,31}, {134,34}, {140,36}, {142,40}, {141,45}, {145,44},
    {140,42}, {140,38}, {136,34}, {-5,50}, {1,51}, {0,54}, {-3,58}, {-6,57}, {-4,54}, {172,-34}, {178,-38}, {175,-42},
    {170,-46}, {167,-46}, {172,-41}, {109,1}, {117,7}, {119,1}, {116,-4}, {110,-3}, {95,5}, {106,-6}, {102,-4},
    {44,-25}, {50,-15}, {49,-12}, {44,-17}, {-25,64}, {-14,64}, {-14,66}, {-22,66},
};
static const int k_land_start[] = {0, 39, 46, 65, 129, 153, 165, 174, 180, 186, 191, 194, 198, 202};

/* colour of a result: 1 = only 100 W heard (orange) .. 4 = down to 100 mW (mint) */
static uint16_t bcn_color(int dashes)
{
    switch (dashes) {
    case 1: return C_ORANGE;
    case 2: return C_SUN;
    case 3: return C_CYAN;
    case 4: return C_MINT;
    default: return C_FAINT;
    }
}

static const char *k_step_name[4] = {"100W", "10W", "1W", "100mW"};

/* Maidenhead -> centre of the square, degrees */
static void grid_ll(const char *g, float *lat, float *lon)
{
    *lat = 0;
    *lon = 0;
    if (strlen(g) < 4) return;
    *lon = (toupper((unsigned char)g[0]) - 'A') * 20 - 180 + (g[2] - '0') * 2 + 1;
    *lat = (toupper((unsigned char)g[1]) - 'A') * 10 - 90 + (g[3] - '0') + 0.5f;
    if (strlen(g) >= 6 && isalpha((unsigned char)g[4]) && isalpha((unsigned char)g[5])) {
        *lon += -1 + (tolower((unsigned char)g[4]) - 'a') * (2.0f / 24) + 1.0f / 24;
        *lat += -0.5f + (tolower((unsigned char)g[5]) - 'a') * (1.0f / 24) + 0.5f / 24;
    }
}

static void draw_line(surface_t *s, int x0, int y0, int x1, int y1, uint16_t c)
{
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, e = dx + dy;
    for (;;) {
        gfx_pixel(s, x0, y0, c);
        if (x0 == x1 && y0 == y1) return;
        int e2 = 2 * e;
        if (e2 >= dy) { e += dy; x0 += sx; }
        if (e2 <= dx) { e += dx; y0 += sy; }
    }
}

static void draw_ring(surface_t *s, int cx, int cy, int r, uint16_t c)
{
    for (int a = 0; a < 64; ++a) {
        double t = a * 2 * M_PI / 64;
        gfx_pixel(s, cx + (int)lround(r * cos(t)), cy + (int)lround(r * sin(t)), c);
    }
}

/* equirectangular, 80 N to 58 S (no beacons further south) */
#define MAP_LAT0 80.0f
#define MAP_LAT1 -58.0f
static void map_xy(int x0, int y0, int w, int h, float lat, float lon, int *px, int *py)
{
    *px = x0 + (int)lroundf((lon + 180) / 360 * (w - 1));
    *py = y0 + (int)lroundf((MAP_LAT0 - lat) / (MAP_LAT0 - MAP_LAT1) * (h - 1));
}

/* scanline fill of one polygon (even-odd), then its outline */
static void fill_poly(surface_t *s, const int (*p)[2], int n, uint16_t fill, uint16_t edge)
{
    int ymin = 1 << 30, ymax = -(1 << 30);
    for (int i = 0; i < n; ++i) { if (p[i][1] < ymin) ymin = p[i][1]; if (p[i][1] > ymax) ymax = p[i][1]; }
    int xs[64];
    for (int y = ymin; y <= ymax; ++y) {
        int m = 0;
        for (int i = 0, j = n - 1; i < n && m < 64; j = i++) {
            int ya = p[j][1], yb = p[i][1];
            if ((ya <= y && yb > y) || (yb <= y && ya > y))
                xs[m++] = p[j][0] + (int)lround((double)(y - ya) * (p[i][0] - p[j][0]) / (yb - ya));
        }
        for (int i = 1; i < m; ++i) { int v = xs[i], k = i; while (k && xs[k - 1] > v) { xs[k] = xs[k - 1]; --k; } xs[k] = v; }
        for (int i = 0; i + 1 < m; i += 2) gfx_hline(s, xs[i], y, xs[i + 1] - xs[i] + 1, fill);
    }
    for (int i = 0, j = n - 1; i < n; j = i++) draw_line(s, p[j][0], p[j][1], p[i][0], p[i][1], edge);
}

/* a result fades towards "not heard" over an hour: the band moves on */
static uint16_t bcn_aged(uint16_t c, double utc, double now)
{
    double age = now - utc;
    if (age < 1800) return c;
    int t = age > 5400 ? 160 : (int)((age - 1800) / 3600 * 160);
    return gfx_lerp(c, C_FAINT, t);
}

static void draw_bcn_map(app_t *a, surface_t *s, int x0, int y0, int w, int h, int k, int labels, int now_beacon)
{
    double now = clk_now();
    gfx_fill(s, x0, y0, w, h, C_BG);
    int px, py, qx, qy;
    for (int lon = -150; lon < 180; lon += 30) { map_xy(x0, y0, w, h, 0, (float)lon, &px, &py); gfx_vline(s, px, y0, h, C_PANEL); }
    for (int lat = 60; lat >= -30; lat -= 30) { map_xy(x0, y0, w, h, (float)lat, 0, &px, &py); gfx_hline(s, x0, py, w, C_PANEL); }
    int npoly = (int)(sizeof k_land_start / sizeof *k_land_start) - 1;
    for (int q = 0; q < npoly; ++q) {
        int pts[64][2], n = 0;
        for (int i = k_land_start[q]; i < k_land_start[q + 1] && n < 64; ++i, ++n)
            map_xy(x0, y0, w, h, k_land[i][1], k_land[i][0], &pts[n][0], &pts[n][1]);
        fill_poly(s, (const int (*)[2])pts, n, C_PANEL2, C_GRID);
    }
    float hl, hn;
    grid_ll(a->cfg.grid, &hl, &hn);
    int hx, hy;
    map_xy(x0, y0, w, h, hl, hn, &hx, &hy);
    if (a->cfg.bcn_lines)
        for (int i = 0; i < BCN_COUNT; ++i)
            if (a->bcn[k][i].dashes > 0) {
                const bcn_station_t *b = bcn_station(i);
                map_xy(x0, y0, w, h, b->lat, b->lon, &qx, &qy);
                draw_line(s, hx, hy, qx, qy, bcn_aged(C_GRID, a->bcn[k][i].utc, now));
            }
    for (int i = 0; i < BCN_COUNT; ++i) {
        const bcn_station_t *b = bcn_station(i);
        map_xy(x0, y0, w, h, b->lat, b->lon, &qx, &qy);
        int d = a->bcn[k][i].dashes;
        if (d > 0) gfx_fill(s, qx - 1, qy - 1, 3, 3, bcn_aged(bcn_color(d), a->bcn[k][i].utc, now));
        else gfx_rect(s, qx - 1, qy - 1, 3, 3, C_FAINT);
        if (i == now_beacon) draw_ring(s, qx, qy, 4, C_MAGENTA);
        if (labels && (d > 0 || i == now_beacon)) {
            int lx = qx + 4;
            if (lx + gfx_text_w(b->call, 1) > x0 + w) lx = qx - 4 - gfx_text_w(b->call, 1);
            gfx_text(s, lx, qy - 3, b->call, d > 0 ? bcn_color(d) : C_FAINT, 1);
        }
    }
    gfx_hline(s, hx - 3, hy, 7, C_PINK);
    gfx_vline(s, hx, hy - 3, 7, C_PINK);
}

/* the waterfall around the listening pitch (+-500 Hz), the pitch marked */
static void draw_bcn_waterfall(app_t *a, surface_t *s, int x, int y, int w, int h, float *f0_out, float *f1_out)
{
    const uint16_t *pal = theme_wf_palette();
    float pitch = (float)a->cfg.bcn_pitch;
    int k = a->band - BCN_BAND0;
    if (a->bcn_in_cw) pitch = a->bcn_cw_pitch;
    else if (k >= 0 && k < BCN_NBANDS && a->dial_hz > 0) pitch = (float)(bcn_freq(k) - a->dial_hz);
    if (pitch < 300 || pitch > 2600) pitch = (float)a->cfg.bcn_pitch;
    float f0 = pitch - 500, f1 = pitch + 500;
    if (f0 < 0) { f1 -= f0; f0 = 0; }
    for (int r = 0; r < h; ++r) {
        int src = (a->wf_head - r + WF_ROWS) % WF_ROWS;
        uint16_t *dst = s->px + (size_t)(y + r) * s->w + x;
        for (int i = 0; i < w; ++i) {
            int b = (int)((f0 + (f1 - f0) * i / w) / WF_FMAX * WF_BINS);
            dst[i] = pal[a->wf[src][b < WF_BINS ? b : WF_BINS - 1]];
        }
    }
    int px = x + (int)((pitch - f0) / (f1 - f0) * w);
    gfx_vline(s, px, y, 3, C_CYAN);
    gfx_vline(s, px, y + h - 3, 3, C_CYAN);
    if (f0_out) *f0_out = f0;
    if (f1_out) *f1_out = f1;
}

/* how one band went: beacons heard, and the farthest */
static int bcn_band_stats(app_t *a, int k, int *far_i, int *far_km)
{
    int n = 0;
    *far_i = -1;
    *far_km = 0;
    for (int i = 0; i < BCN_COUNT; ++i)
        if (a->bcn[k][i].dashes > 0) {
            ++n;
            int km = grid_distance_km(a->cfg.grid, bcn_station(i)->grid);
            if (km > *far_km) { *far_km = km; *far_i = i; }
        }
    return n;
}

/* the map's band (left / right), kept on a band this radio covers */
static int bcn_view_band(app_t *a)
{
    unsigned bb = app_bcn_bands(a);
    if (!bb) return 0;
    if (a->bcn_view < 0 || a->bcn_view >= BCN_NBANDS || !(bb & (1u << a->bcn_view))) {
        int k = a->band - BCN_BAND0;
        a->bcn_view = k >= 0 && k < BCN_NBANDS && (bb & (1u << k)) ? k : __builtin_ctz(bb);
    }
    return a->bcn_view;
}

/* band tabs (only the bands the radio covers); returns the x after them */
static int draw_bcn_tabs(app_t *a, surface_t *s, int x, int y, int big)
{
    unsigned bb = app_bcn_bands(a);
    int v = bcn_view_band(a), lk = a->band - BCN_BAND0, nb;
    const band_t *bt = band_table(&nb);
    for (int k = 0; k < BCN_NBANDS; ++k) {
        if (!(bb & (1u << k))) continue;
        char t[8];
        const char *nm = bt[BCN_BAND0 + k].name;           /* "20m"; the Cardputer has room for "20" */
        snprintf(t, sizeof t, "%.*s", big ? (int)strlen(nm) : (int)strlen(nm) - 1, nm);
        int tw = gfx_text_w(t, 1);
        if (k == v) { gfx_fill(s, x, y, tw + 4, 9, C_CYAN); gfx_text(s, x + 2, y + 1, t, C_BG, 1); }
        else gfx_text(s, x + 2, y + 1, t, C_DIM, 1);
        if (k == lk) gfx_hline(s, x, y + 9, tw + 4, C_MAGENTA);   /* listening there now */
        x += tw + (big ? 10 : 6);
    }
    return x;
}

static void render_compact_bcn(app_t *a, surface_t *s)
{
    char buf[64];
    int nb;
    const band_t *bt = band_table(&nb);
    double now = clk_now();
    int k = a->band - BCN_BAND0;
    int ok = k >= 0 && k < BCN_NBANDS;
    gfx_clear(s, C_BG);
    /* header: mode, band, the beacon frequency, battery, clock */
    int x = gfx_chip(s, 0, 1, "BCN", C_MAGENTA, C_BG, 1);
    x = gfx_text(s, x + 4, 2, bt[a->band].name, C_CYAN, 1);
    fmt_freq(ok ? bcn_freq(k) : a->dial_hz, buf);
    x = gfx_text(s, x + 6, 2, buf, C_SUN, 1);
    gfx_chip(s, x + 4, 1, a->bcn_in_cw ? "CW" : "USB", a->bcn_in_cw ? C_MINT : C_DIM, C_BG, 1);   /* the radio's mode */
    fmt_utc(now, buf, 1);
    gfx_text(s, s->w - gfx_text_w(buf, 1) - 1, 2, buf, C_TEXT, 1);
    int gx = s->w - gfx_text_w(buf, 1) - 26;
    gfx_chip(s, gx, 1, clk_source() == CLK_GPS ? "GPS" : "SYS", clk_locked() ? C_MINT : C_ORANGE, C_BG, 1);
    draw_battery(a, s, gx - 1, 1, 1);
    gfx_hgrad(s, 0, 11, s->w, 1, C_MAGENTA, C_CYAN);

    /* short waterfall + the 10 s slot */
    int ww = 196;
    draw_bcn_waterfall(a, s, 0, 12, ww, 34, NULL, NULL);
    double pos = fmod(now, BCN_SLOT_S);
    gfx_fill(s, 0, 47, ww, 2, C_PANEL2);
    gfx_hgrad(s, 0, 47, (int)(pos / BCN_SLOT_S * ww), 2, C_PURPLE, C_ORANGE);

    /* beside it: the beacon sending now, then the last slot heard */
    int X = 200, cols = (s->w - X) / FONT_W;
    if (ok) {
        int cur = bcn_on_air(k, now);
        const bcn_station_t *b = bcn_station(cur);
        int tx = gfx_text(s, X, 13, b->call, C_MAGENTA, 1);
        gfx_text_n(s, tx + 6, 13, b->where, cols - (int)strlen(b->call) - 1, C_DIM, 1);
        snprintf(buf, sizeof buf, "%dkm", grid_distance_km(a->cfg.grid, b->grid));
        tx = gfx_text(s, X, 22, buf, C_TEXT, 1);
        gfx_text(s, tx + 6, 22, b->grid, C_DIM, 1);
    }
    static const char *k_short[4] = {"100", "10", "1", ".1"};
    int last = a->bcn_last;
    for (int d = 0; d < 4; ++d) {
        int xx = X + d * 30, heard = last >= 0 && d < a->bcn_last_res.dashes;
        if (heard) gfx_fill(s, xx, 32, 5, 5, bcn_color(d + 1));
        else gfx_rect(s, xx, 32, 5, 5, C_FAINT);
        gfx_text(s, xx + 7, 31, k_short[d], heard ? C_TEXT : C_FAINT, 1);
    }
    if (ok) {
        int nx = bcn_on_air(k, now + BCN_SLOT_S);
        snprintf(buf, sizeof buf, "next %s %ds", bcn_station(nx)->call, (int)(BCN_SLOT_S - pos + 0.99));
    } else buf[0] = 0;
    char lb[24] = "";
    int cw_ok = last >= 0 && a->bcn_last_res.cw[0] && !strcmp(a->bcn_last_res.cw, bcn_station(last)->call);
    if (last >= 0)
        snprintf(lb, sizeof lb, a->bcn_last_res.dashes ? "%s %+.0f" : "%s --", bcn_station(last)->call, a->bcn_last_res.snr[0]);
    /* mint: the callsign was also read from the audio */
    int lx = gfx_text(s, X, 40, lb, cw_ok ? C_MINT : last >= 0 && a->bcn_last_res.dashes ? C_CYAN : C_FAINT, 1);
    if (ok && gfx_text_w(buf, 1) > s->w - lx - 8) snprintf(buf, sizeof buf, ">%s", bcn_station(bcn_on_air(k, now + BCN_SLOT_S))->call);
    if (gfx_text_w(buf, 1) <= s->w - lx - 8 || !lb[0]) gfx_text(s, s->w - gfx_text_w(buf, 1) - 2, 40, buf, C_DIM, 1);

    /* band tabs, how the shown band went, and the map */
    int v = bcn_view_band(a);
    int tx = draw_bcn_tabs(a, s, 0, 50, 0);
    int fi, fkm, n = bcn_band_stats(a, v, &fi, &fkm);
    snprintf(buf, sizeof buf, "%d/18 heard", n);
    tx = gfx_text(s, tx + 4, 51, buf, C_TEXT, 1);
    if (fi >= 0) {
        snprintf(buf, sizeof buf, "%s %dkm", bcn_station(fi)->call, fkm);
        gfx_text(s, s->w - gfx_text_w(buf, 1) - 2, 51, buf, C_MINT, 1);
        gfx_text(s, s->w - gfx_text_w(buf, 1) - 2 - gfx_text_w("far ", 1), 51, "far", C_DIM, 1);
    }
    draw_bcn_map(a, s, 0, 61, s->w, s->h - FONT_H - 2 - 62, v, 0, v == k ? bcn_on_air(k, now) : -1);
    draw_input(a, s, 0, s->h - FONT_H - 2, s->w);
}

static void render_large_bcn(app_t *a, surface_t *s)
{
    char buf[96];
    int nb;
    const band_t *bt = band_table(&nb);
    double now = clk_now();
    int k = a->band - BCN_BAND0;
    int ok = k >= 0 && k < BCN_NBANDS;
    gfx_clear(s, C_BG);

    /* header */
    gfx_fill(s, 0, 0, s->w, 28, C_PANEL);
    draw_sun(s, 20, 24, 14);
    gfx_text(s, 40, 4, "QSO", C_MAGENTA, 2);
    int x = gfx_text(s, 40 + 3 * 12, 4, "ZERO", C_CYAN, 2);
    x = gfx_chip(s, x + 10, 4, "BCN", C_MAGENTA, C_BG, 2);
    x = gfx_text(s, x + 10, 6, bt[a->band].name, C_CYAN, 2);
    fmt_freq(ok ? bcn_freq(k) : a->dial_hz, buf);
    x = gfx_text(s, x + 12, 6, buf, C_SUN, 2);
    gfx_chip(s, x + 10, 6, a->bcn_in_cw ? "CW" : "USB-D", a->bcn_in_cw ? C_MINT : C_DIM, C_BG, 1);
    fmt_utc(now, buf, 1);
    gfx_text(s, s->w - gfx_text_w(buf, 2) - 6, 7, buf, C_TEXT, 2);
    gfx_text(s, s->w - gfx_text_w(buf, 2) - 30, 11, "UTC", C_DIM, 1);
    /* the clock BCN times its slots by, as on the Cardputer: GPS / SYS, mint when locked */
    const char *ck = clk_source() == CLK_GPS ? "GPS" : "SYS";
    int cx = s->w - gfx_text_w(buf, 2) - 36 - gfx_text_w(ck, 1) - 3;
    gfx_chip(s, cx, 10, ck, clk_locked() ? C_MINT : C_ORANGE, C_BG, 1);
    draw_battery(a, s, cx - 4, 6, 2);
    gfx_hgrad(s, 0, 28, s->w, 2, C_MAGENTA, C_CYAN);

    /* short waterfall */
    gfx_fill(s, 4, 33, 330, 80, C_PANEL);
    float f0, f1;
    draw_bcn_waterfall(a, s, 8, 36, 322, 54, &f0, &f1);
    double pos = fmod(now, BCN_SLOT_S);
    gfx_fill(s, 8, 92, 322, 3, C_PANEL2);
    gfx_hgrad(s, 8, 92, (int)(pos / BCN_SLOT_S * 322), 3, C_PURPLE, C_ORANGE);
    for (int f = ((int)f0 / 250 + 1) * 250; f < f1; f += 250) {
        snprintf(buf, sizeof buf, "%d", f);
        int px = 8 + (int)((f - f0) / (f1 - f0) * 322);
        gfx_text(s, px - gfx_text_w(buf, 1) / 2, 99, buf, C_FAINT, 1);
    }

    /* the beacon now, and the last slot heard */
    int px = 338, pw = s->w - px - 4;
    gfx_fill(s, px, 33, pw, 80, C_PANEL);
    if (ok) {
        int cur = bcn_on_air(k, now);
        const bcn_station_t *b = bcn_station(cur);
        int tx = gfx_text(s, px + 6, 37, b->call, C_MAGENTA, 2);
        snprintf(buf, sizeof buf, "%s  %s", b->where, b->grid);
        gfx_text(s, tx + 8, 43, buf, C_DIM, 1);
        snprintf(buf, sizeof buf, "%d km from %s %s", grid_distance_km(a->cfg.grid, b->grid), a->cfg.callsign, a->cfg.grid);
        gfx_text_n(s, px + 6, 56, buf, pw / FONT_W - 2, C_TEXT, 1);
        snprintf(buf, sizeof buf, "slot %d/18   %d s left   next %s", bcn_slot(now) + 1, (int)(BCN_SLOT_S - pos + 0.99),
                 bcn_station(bcn_on_air(k, now + BCN_SLOT_S))->call);
        gfx_text_n(s, px + 6, 66, buf, pw / FONT_W - 2, C_DIM, 1);
    }
    int last = a->bcn_last;
    if (last >= 0) {
        snprintf(buf, sizeof buf, "last: %s on %s", bcn_station(last)->call, bt[BCN_BAND0 + a->bcn_last_k].name);
        int lx = gfx_text(s, px + 6, 77, buf, a->bcn_last_res.dashes ? C_CYAN : C_FAINT, 1);
        if (a->bcn_last_res.cw[0]) {
            snprintf(buf, sizeof buf, "CW read: %s", a->bcn_last_res.cw);
            gfx_text(s, lx + 12, 77, buf, !strcmp(a->bcn_last_res.cw, bcn_station(last)->call) ? C_MINT : C_SUN, 1);
        }
    } else gfx_text(s, px + 6, 77, "listening... (each slot is 10 s)", C_FAINT, 1);
    int bwid = (pw - 12 - 3 * 8) / 4;
    for (int d = 0; d < 4; ++d) {
        int xx = px + 6 + d * (bwid + 8), heard = last >= 0 && d < a->bcn_last_res.dashes;
        gfx_fill(s, xx, 88, bwid, 7, C_PANEL2);
        if (heard) {
            float f = fmaxf(0.08f, fminf(1, a->bcn_last_res.snr[d] / 30));
            gfx_fill(s, xx, 88, (int)(bwid * f), 7, bcn_color(d + 1));
        }
        gfx_text(s, xx, 99, k_step_name[d], heard ? C_TEXT : C_FAINT, 1);
        if (heard) snprintf(buf, sizeof buf, "%+.0f", a->bcn_last_res.snr[d]);
        else snprintf(buf, sizeof buf, "--");
        gfx_text(s, xx + bwid - gfx_text_w(buf, 1), 99, buf, heard ? bcn_color(d + 1) : C_FAINT, 1);
    }

    /* map with band tabs */
    int v = bcn_view_band(a);
    gfx_fill(s, 4, 117, 452, s->h - 117 - 14, C_PANEL);
    int tx = draw_bcn_tabs(a, s, 8, 120, 1);
    int fi, fkm, n = bcn_band_stats(a, v, &fi, &fkm);
    snprintf(buf, sizeof buf, "%d of 18 heard", n);
    tx = gfx_text(s, tx + 8, 121, buf, C_TEXT, 1);
    if (fi >= 0) {
        tx = gfx_text(s, tx + 12, 121, "farthest", C_DIM, 1);
        snprintf(buf, sizeof buf, "%s  %d km", bcn_station(fi)->call, fkm);
        gfx_text(s, tx + 6, 121, buf, C_MINT, 1);
    }
    int my = 133, mh = s->h - 14 - 14 - my;
    draw_bcn_map(a, s, 8, my, 444, mh, v, 1, v == k ? bcn_on_air(k, now) : -1);
    int ly = my + mh + 3;
    for (int d = 1; d <= 4; ++d) {
        int xx = 10 + (d - 1) * 80;
        gfx_fill(s, xx, ly + 1, 5, 5, bcn_color(d));
        snprintf(buf, sizeof buf, "heard %s", k_step_name[d - 1]);
        gfx_text(s, xx + 8, ly, buf, C_DIM, 1);
    }
    gfx_rect(s, 332, ly + 1, 5, 5, C_FAINT);
    gfx_text(s, 340, ly, "not heard", C_DIM, 1);
    gfx_hline(s, 403, ly + 3, 7, C_PINK);
    gfx_vline(s, 406, ly, 7, C_PINK);
    gfx_text(s, 414, ly, "you", C_DIM, 1);

    /* every beacon, on each band the radio covers */
    int bx = 460, bw2 = s->w - bx - 4;
    gfx_fill(s, bx, 117, bw2, s->h - 117 - 14, C_PANEL);
    gfx_text(s, bx + 5, 121, "BEACON", C_DIM, 1);
    unsigned bb = app_bcn_bands(a);
    int col[BCN_NBANDS], nc = 0;
    for (int j = 0; j < BCN_NBANDS; ++j) if (bb & (1u << j)) col[nc++] = j;
    int cw = nc ? (bw2 - 50) / nc : 0;
    for (int c = 0; c < nc; ++c) {
        snprintf(buf, sizeof buf, "%.*s", (int)strlen(bt[BCN_BAND0 + col[c]].name) - 1, bt[BCN_BAND0 + col[c]].name);
        gfx_text(s, bx + 48 + c * cw + (cw - gfx_text_w(buf, 1)) / 2, 121, buf, col[c] == v ? C_CYAN : C_DIM, 1);
    }
    int cur = ok ? bcn_on_air(k, now) : -1;
    int rh = (s->h - 14 - 133 - 2) / BCN_COUNT;
    if (rh > 12) rh = 12;
    for (int i = 0; i < BCN_COUNT; ++i) {
        int y = 133 + i * rh;
        if (i == cur) gfx_fill(s, bx + 2, y - 2, bw2 - 4, rh, C_PANEL2);
        gfx_text(s, bx + 5, y, bcn_station(i)->call, i == cur ? C_MAGENTA : C_TEXT, 1);
        for (int c = 0; c < nc; ++c) {
            int xx = bx + 48 + c * cw + cw / 2 - 3, d = a->bcn[col[c]][i].dashes;
            if (d > 0) gfx_fill(s, xx, y + 1, 6, 6, bcn_aged(bcn_color(d), a->bcn[col[c]][i].utc, now));
            else if (a->bcn[col[c]][i].utc > 0) gfx_fill(s, xx + 2, y + 3, 2, 2, C_FAINT);   /* listened: nothing */
        }
    }
    draw_input(a, s, 0, s->h - FONT_H - 3, s->w);
}

/* ------------------------------------------------------------------ */
/* menu / tools / help                                                  */
/* ------------------------------------------------------------------ */

static const char *dev_root(void);
static void open_picker(app_t *a, int menu_item);
static void render_picker(app_t *a, surface_t *s, int big);

/* Setup items. The current mode's own options come right after Mode;
 * options for the other modes are hidden (menu_visible). */
enum { MI_MODE,
       MI_CQMOD,                                                                              /* FT8 */
       MI_SUB, MI_AUTO, MI_HBACK, MI_INFO, MI_STATUS, MI_GHOST, MI_GN80, MI_GN40, MI_GN20,   /* JS8 */
       MI_APRS, MI_APOS, MI_AMSG, MI_ASMS, MI_AMAIL,                                          /* JS8 APRS */
       MI_WRX, MI_WPWR, MI_WPCT,                                                              /* WSPR */
       MI_BBANDS, MI_BDWELL, MI_BRMODE, MI_BPITCH, MI_BSNR, MI_BCLOCK, MI_BLINES, MI_BLOG, MI_BCLEAR, MI_BTX, /* BCN */
       MI_BAND, MI_QSY, MI_CALL, MI_GRID, MI_RADIO, MI_PORT, MI_BAUD, MI_AIN, MI_AINLVL, MI_AINMETER, MI_AOUT, MI_AOUTLVL, MI_ARESCAN, MI_TXL,
       MI_GPS, MI_GPSBAUD, MI_AGRID, MI_PSK, MI_TUNE, MI_SAVE, MI_QUIT, MI_COUNT };

static int menu_visible(const app_t *a, int i)
{
    if (i == MI_CQMOD) return mode_is_ft(a->mode);
    if (i >= MI_SUB && i <= MI_AMAIL) return a->mode == MODE_JS8;
    if (i >= MI_WRX && i <= MI_WPCT) return a->mode == MODE_WSPR;
    if (i == MI_BDWELL) return a->mode == MODE_BCN && a->cfg.bcn_scan;
    if (i >= MI_BBANDS && i <= MI_BTX) return a->mode == MODE_BCN;
    /* BCN only listens: no audio out, TX level or tune; it always tunes to
     * the beacons and has its own band setting; nothing goes to PSKReporter */
    if (a->mode == MODE_BCN && (i == MI_BAND || i == MI_QSY || i == MI_AOUT || i == MI_AOUTLVL || i == MI_TXL || i == MI_TUNE || i == MI_PSK))
        return 0;
#ifndef QSOZERO_UCONSOLE
    if (i == MI_GPS || i == MI_GPSBAUD) return 0;      /* Cardputer: the Cap's GPS, set in the config file */
#endif
    return 1;
}

/* rows that only show something (the cursor skips them) */
static int menu_display_only(int i) { return i == MI_AINMETER || i == MI_BCLOCK || i == MI_BTX; }

/* rows changed with left / right: their value is shown as < value > */
static int menu_adjustable(int i)
{
    switch (i) {
    case MI_MODE: case MI_CQMOD: case MI_SUB: case MI_AUTO: case MI_HBACK: case MI_GHOST: case MI_WRX: case MI_WPWR: case MI_WPCT:
    case MI_BAND: case MI_QSY: case MI_AINLVL: case MI_AOUTLVL: case MI_TXL: case MI_AGRID: case MI_PSK:
    case MI_BBANDS: case MI_BDWELL: case MI_BRMODE: case MI_BPITCH: case MI_BSNR: case MI_BLINES: case MI_BLOG: return 1;
    default: return 0;
    }
}

/* next visible item from `from` in direction dir (wraps) */
static int menu_step(const app_t *a, int from, int dir)
{
    int i = from;
    for (int n = 0; n < MI_COUNT; ++n) {
        i = (i + dir + MI_COUNT) % MI_COUNT;
        if (menu_visible(a, i) && !menu_display_only(i)) return i;
    }
    return MI_MODE;
}

static void menu_value(app_t *a, int i, char *out)
{
    int nb, nr;
    const band_t *bt = band_table(&nb);
    const radio_profile_t *rl = radio_list(&nr);
    (void)rl;
    switch (i) {
    case MI_MODE: strcpy(out, mode_name(a->mode)); break;
    case MI_SUB: strcpy(out, js8_submode_info((js8_submode_t)a->js8_sub)->name); break;
    case MI_BAND: strcpy(out, bt[a->band].name); break;
    case MI_CALL: strcpy(out, a->cfg.callsign); break;
    case MI_GRID: strcpy(out, a->cfg.grid); break;
    case MI_RADIO: strcpy(out, a->radio->name); break;
    case MI_PORT: {
        char n[48];
        dev_short_name(dev_root(), a->cfg.rig_device, n, sizeof n);
        if (a->cfg.rig_device[0]) snprintf(out, 64, "%s", n);
        else {
            char port[160], sn[48];
            app_rig_port(a, port, sizeof port);
            dev_short_name(dev_root(), port, sn, sizeof sn);
            snprintf(out, 64, "auto (%s)", sn);
        }
        break;
    }
    case MI_BAUD:
        if (a->cfg.rig_baud) snprintf(out, 64, "%d", a->cfg.rig_baud);
        else snprintf(out, 64, "auto (%d)", a->radio->baud);
        break;
    case MI_AIN: case MI_AOUT: {
        const char *v = i == MI_AIN ? a->cfg.audio_in : a->cfg.audio_out;
        char n[48];
        dev_short_name(dev_root(), v, n, sizeof n);
        const char *cur = i == MI_AIN ? a->audio_in_dev : a->audio_out_dev;
        const char *dir = i == MI_AIN ? "in" : "out";
        if (v[0]) snprintf(out, 64, "%s %s", n, dir);
        else if (cur[0]) { dev_short_name(dev_root(), cur, n, sizeof n); snprintf(out, 64, "auto (%s %s)", n, dir); }
        else snprintf(out, 64, "auto (none found)");
        break;
    }
    case MI_TXL: sprintf(out, "%.0f%%", a->cfg.tx_level * 100); break;
    case MI_WPWR: { int d = wspr_valid_dbm(a->cfg.wspr_dbm); double mw = pow(10, d / 10.0);
                    if (mw >= 1000) sprintf(out, "%d dBm (%.0f W)", d, mw / 1000); else sprintf(out, "%d dBm (%.0f mW)", d, mw); } break;
    case MI_WPCT: sprintf(out, "%d%%", a->cfg.wspr_tx_pct); break;
    case MI_AGRID: strcpy(out, a->cfg.auto_grid ? "ON" : "off"); break;
    case MI_PSK: strcpy(out, a->cfg.pskreporter ? "ON" : "off"); break;
    case MI_GPS:
        if (!a->cfg.gps_device[0]) strcpy(out, "none");
        else {
            char n[48];
            gps_state_t g;
            gps_get(&g);
            if (!strncmp(a->cfg.gps_device, "gpsd:/", 6)) {
                char sn[40];
                dev_short_name(dev_root(), a->cfg.gps_device + 5, sn, sizeof sn);
                snprintf(n, sizeof n, "gpsd %s", sn);
            } else if (!strncmp(a->cfg.gps_device, "gpsd", 4)) snprintf(n, sizeof n, "gpsd");
            else dev_short_name(dev_root(), a->cfg.gps_device, n, sizeof n);
            const char *why = gps_error();
            snprintf(out, 64, "%s  %s", n, !a->gps_ok ? (strstr(why, "in use") ? "busy" : strstr(why, "permission") ? "no permission"
                                                       : strstr(why, "not there") ? "unplugged" : strstr(why, "gpsd") ? "no gpsd" : "not open")
                                           : gps_data() == GPS_DATA_NONE ? "no data" : gps_data() == GPS_DATA_BAD ? "wrong baud?"
                                           : g.fix ? "fix" : g.time_valid ? "time, no fix" : "waiting");
        }
        break;
    case MI_GPSBAUD:
        if (!strncmp(a->cfg.gps_device, "gpsd", 4)) snprintf(out, 64, "set in gpsd");
        else snprintf(out, 64, "%d", a->cfg.gps_baud);
        break;
    case MI_ARESCAN: strcpy(out, a->audio_ok ? "ENTER" : "ENTER  (no audio)"); break;
    case MI_AINLVL: case MI_AOUTLVL: {
        const mixer_level_t *m = i == MI_AINLVL ? &a->mix_in : &a->mix_out;
        if (!m->ok) strcpy(out, "n/a");
        else snprintf(out, 64, "%d%%%s", m->percent, m->muted ? " MUTED" : "");
        break;
    }
    case MI_QSY: strcpy(out, a->cfg.auto_qsy ? "ON" : "off"); break;
    case MI_CQMOD: snprintf(out, 64, "%s", a->cfg.cq_mod[0] ? a->cfg.cq_mod : "none"); break;
    case MI_APOS: snprintf(out, 64, "GRID %s", a->cfg.grid); break;
    case MI_AMSG: case MI_ASMS: case MI_AMAIL: strcpy(out, "ENTER"); break;
    case MI_GHOST: strcpy(out, a->cfg.ghostnet ? (a->mode == MODE_JS8 ? "ON" : "ON (in JS8)") : "off"); break;
    case MI_GN80: case MI_GN40: case MI_GN20: {
        int b = i == MI_GN80 ? 1 : i == MI_GN40 ? 3 : 5;
        int here = a->cfg.ghostnet && a->mode == MODE_JS8 && a->band == b;
        if (!(a->band_mask & (1u << b))) strcpy(out, "not on this radio");
        else if (here && a->dial_hz != ghostnet_freq(b)) sprintf(out, "now %.3f  < tuned", a->dial_hz / 1e6);
        else strcpy(out, here ? "USB-D  < tuned" : "USB-D");
        break;
    }
    case MI_AUTO: strcpy(out, a->cfg.js8_autoreply ? "ON" : "off"); break;
    case MI_HBACK: strcpy(out, !a->cfg.js8_autoreply ? "(needs auto)" : a->cfg.js8_hb_ack ? "ON" : "off"); break;
    case MI_INFO: snprintf(out, 64, "%.20s", a->cfg.js8_info[0] ? a->cfg.js8_info : "(none)"); break;
    case MI_STATUS: snprintf(out, 64, "%.20s", a->cfg.js8_status[0] ? a->cfg.js8_status : "(none)"); break;
    case MI_WRX: strcpy(out, a->cfg.wspr_rx ? "ON" : "off"); break;
    case MI_BBANDS:
        if (a->cfg.bcn_scan) {
            unsigned bb = app_bcn_bands(a);
            int n = snprintf(out, 64, "scan"), first = 1;
            for (int k = 0; k < BCN_NBANDS; ++k)
                if (bb & (1u << k)) { n += snprintf(out + n, 64 - n, "%s%.*s", first ? " " : "/", (int)strlen(bt[BCN_BAND0 + k].name) - 1, bt[BCN_BAND0 + k].name); first = 0; }
            snprintf(out + n, 64 - n, " m");
        } else snprintf(out, 64, "hold %s", bt[a->band].name);
        break;
    case MI_BDWELL: snprintf(out, 64, "%d min%s", a->cfg.bcn_dwell, a->cfg.bcn_dwell == 3 ? " (1 cycle)" : ""); break;
    case MI_BRMODE:
        if (!a->cfg.bcn_cw) strcpy(out, "USB-D");
        else if (a->rig_ok && !a->bcn_in_cw) strcpy(out, "CW (radio: USB-D)");
        else strcpy(out, "CW, narrow");
        break;
    case MI_BPITCH:
        if (a->bcn_in_cw && fabsf(a->bcn_cw_pitch - a->cfg.bcn_pitch) > 1) snprintf(out, 64, "%d Hz (radio %.0f)", a->cfg.bcn_pitch, a->bcn_cw_pitch);
        else snprintf(out, 64, "%d Hz", a->cfg.bcn_pitch);
        break;
    case MI_BSNR: snprintf(out, 64, "SNR >= %d dB", a->cfg.bcn_min_snr); break;
    case MI_BCLOCK: snprintf(out, 64, "%s%s", clk_source() == CLK_GPS ? "GPS" : "system", clk_locked() ? " (locked)" : clk_source() == CLK_GPS ? " (not locked)" : ""); break;
    case MI_BLINES: strcpy(out, a->cfg.bcn_lines ? "ON" : "off"); break;
    case MI_BLOG: strcpy(out, a->cfg.bcn_log ? "beacons.csv" : "off"); break;
    case MI_BCLEAR: strcpy(out, "ENTER"); break;
    case MI_BTX: strcpy(out, "never (RX only)"); break;
    default: out[0] = 0;
    }
}

static const char *k_menu_names[MI_COUNT] = {
    [MI_MODE] = "Mode", [MI_CQMOD] = "CQ modifier",
    [MI_SUB] = "JS8 speed", [MI_AUTO] = "JS8 auto-reply", [MI_HBACK] = "JS8 heartbeat ACK",
    [MI_INFO] = "JS8 INFO text", [MI_STATUS] = "JS8 STATUS text",
    [MI_GHOST] = "GHOSTNET", [MI_GN80] = "  80m  3.575", [MI_GN40] = "  40m  7.107", [MI_GN20] = "  20m 14.107",
    [MI_APRS] = "APRS (via JS8)", [MI_APOS] = "  Send position", [MI_AMSG] = "  Message a station",
    [MI_ASMS] = "  Text a phone (SMS)", [MI_AMAIL] = "  Email",
    [MI_WRX] = "WSPR receive", [MI_WPWR] = "WSPR power", [MI_WPCT] = "WSPR TX %",
    [MI_BBANDS] = "Beacon bands", [MI_BDWELL] = "  Time per band", [MI_BRMODE] = "Radio mode", [MI_BPITCH] = "Listen pitch", [MI_BSNR] = "Heard when",
    [MI_BCLOCK] = "  Clock", [MI_BLINES] = "Map lines", [MI_BLOG] = "Log heard", [MI_BCLEAR] = "Clear results", [MI_BTX] = "  Transmit",
    [MI_BAND] = "Band", [MI_QSY] = "Auto frequency", [MI_CALL] = "Callsign", [MI_GRID] = "Grid",
    [MI_RADIO] = "Radio", [MI_PORT] = "CAT port", [MI_BAUD] = "  CAT baud", [MI_AIN] = "Audio in", [MI_AINLVL] = "  In level", [MI_AINMETER] = "  In signal", [MI_AOUT] = "Audio out", [MI_AOUTLVL] = "  Out level", [MI_ARESCAN] = "Rescan audio",
    [MI_TXL] = "TX audio level", [MI_GPS] = "GPS port", [MI_GPSBAUD] = "  GPS baud", [MI_AGRID] = "Grid from GPS", [MI_PSK] = "Spots to PSKReporter", [MI_TUNE] = "Tune 10 s",
    [MI_SAVE] = "Save settings", [MI_QUIT] = "Quit"};

/* Live receive-audio peak under "In level": green up to 70 %, yellow to
 * 90 %, red above (clipping). The two ticks mark the 50-70 % sweet spot. */
static void in_signal_bar(surface_t *s, int y, int rowh, int sc)
{
    float lvl = audio_rx_level();
    if (lvl < 0) lvl = 0;
    if (lvl > 1) lvl = 1;
    char pct[8];
    snprintf(pct, sizeof pct, "%3.0f%%", lvl * 100);
    int tw = gfx_text_w("100%", sc);
    int bx = 8 * sc + gfx_text_w("  In signal", sc) + 6 * sc;
    int bw = s->w - bx - tw - 12 * sc, bh = rowh - 4 * sc - 1;
    if (bh < 4) bh = 4;
    int by = y + (rowh - 1 - bh) / 2 - 1;
    if (bw < 20) return;
    gfx_fill(s, bx, by, bw, bh, C_PANEL2);
    int f = (int)(lvl * bw), g = (int)(0.7f * bw), yl = (int)(0.9f * bw);
    gfx_fill(s, bx, by, f < g ? f : g, bh, C_MINT);
    if (f > g) gfx_fill(s, bx + g, by, (f < yl ? f : yl) - g, bh, C_SUN);
    if (f > yl) gfx_fill(s, bx + yl, by, f - yl, bh, C_RED);
    gfx_fill(s, bx + (int)(0.5f * bw), by - 1, 1, bh + 2, C_TEXT);
    gfx_fill(s, bx + (int)(0.7f * bw), by - 1, 1, bh + 2, C_TEXT);
    gfx_rect(s, bx - 1, by - 1, bw + 2, bh + 2, C_FAINT);
    gfx_text(s, s->w - tw - 6 * sc, y, pct, lvl > 0.9f ? C_RED : lvl > 0.7f ? C_SUN : C_MINT, sc);
}

static void render_menu(app_t *a, surface_t *s, int sc_large)
{
    gfx_clear(s, C_BG);
    int big = sc_large;
    gfx_fill(s, 0, 0, s->w, big ? 26 : 12, C_PANEL);
    if (big) draw_sun(s, 20, 22, 12);
    gfx_text(s, big ? 40 : 2, big ? 5 : 2, "SETUP", C_MAGENTA, big ? 2 : 1);
    gfx_text(s, s->w - gfx_text_w("ESC back", 1) - 4, big ? 9 : 2, "ESC back", C_DIM, 1);
    gfx_hgrad(s, 0, big ? 26 : 12, s->w, 1, C_MAGENTA, C_CYAN);
    int y0 = big ? 36 : 15, rowh = big ? 20 : 11, sc = big ? 2 : 1;
    int vis = (s->h - y0 - 12) / rowh;
    if (!menu_visible(a, a->menu_sel)) a->menu_sel = MI_MODE;   /* mode changed under it */
    int rows[MI_COUNT], nrows = 0, selrow = 0;
    for (int i = 0; i < MI_COUNT; ++i)
        if (menu_visible(a, i)) { if (i == a->menu_sel) selrow = nrows; rows[nrows++] = i; }
    /* keep the cursor in the middle, so the rows above and below it show too */
    int first = selrow - vis / 2;
    if (first > nrows - vis) first = nrows - vis;
    if (first < 0) first = 0;
    char v[64];
    for (int r = first; r < nrows && r < first + vis; ++r) {
        int i = rows[r];
        int y = y0 + (r - first) * rowh;
        if (i == a->menu_sel) { gfx_fill(s, 0, y - 1, s->w, rowh - 1, C_PANEL2); gfx_fill(s, 0, y - 1, 3 * sc, rowh - 1, C_MAGENTA); }
        uint16_t nc = i == a->menu_sel ? C_TEXT : (i == MI_GHOST || i == MI_APRS) ? C_MAGENTA : C_DIM;
        gfx_text(s, 8 * sc, y, k_menu_names[i], nc, sc);
        if (i == MI_AINMETER) { in_signal_bar(s, y, rowh, sc); continue; }
        menu_value(a, i, v);
        if (i == a->menu_sel && menu_adjustable(i) && v[0]) {   /* < value >: left / right changes it */
            char w[72];
            snprintf(w, sizeof w, "< %s >", v);
            snprintf(v, sizeof v, "%.63s", w);
        }
        int vx = s->w - gfx_text_w(v, sc) - 6 * sc;
        if (v[0]) gfx_text(s, vx, y, v, i == a->menu_sel ? C_SUN : menu_display_only(i) ? C_DIM : C_CYAN, sc);
    }
    /* more above / below: ^ v at the end of the help line */
    if (first > 0) gfx_text(s, s->w - 14, s->h - 10, "^", C_DIM, 1);
    if (first + vis < nrows) gfx_text(s, s->w - 7, s->h - 10, "v", C_DIM, 1);
    const char *hint = (a->menu_sel == MI_RADIO || a->menu_sel == MI_PORT || a->menu_sel == MI_AIN || a->menu_sel == MI_AOUT)
                         ? "ENTER: choose from what's connected"
                     : a->menu_sel == MI_BAUD ? "ENTER: pick; must match the radio's CAT baud menu"
                     : a->menu_sel == MI_GPS ? "ENTER: gpsd (shared) or a USB / serial GPS port"
                     : a->menu_sel == MI_GPSBAUD ? "ENTER: pick; most GPS receivers use 9600"
                     : a->menu_sel == MI_ARESCAN ? "look for sound devices again and reconnect"
                     : a->menu_sel == MI_AINLVL ? (a->mix_in.ok ? "</> aim for 50-70% on the In signal bar" : a->mix_in.error)
                     : a->menu_sel == MI_AOUTLVL ? (a->mix_out.ok ? "</> transmit audio level to the radio" : a->mix_out.error)
                     : a->menu_sel == MI_TXL ? "QSO-Zero's own TX drive (on top of Out level)"
                     : (a->menu_sel == MI_CALL || a->menu_sel == MI_GRID || a->menu_sel == MI_INFO || a->menu_sel == MI_STATUS) ? "ENTER to edit"
                     : a->menu_sel == MI_QSY ? "tune the radio to each mode's frequency"
                     : a->menu_sel == MI_PSK ? "stations you hear, every 5 min (not GHOSTNET)"
                     : a->menu_sel == MI_GHOST ? "JS8 on the GHOSTNET frequencies"
                     : a->menu_sel == MI_CQMOD ? "</> DX POTA SOTA QRP  ENTER: type your own"
                     : a->menu_sel == MI_APRS ? "relayed to APRS by JS8Call stations"
                     : a->menu_sel == MI_APOS ? "ENTER: @APRSIS GRID (your position)"
                     : a->menu_sel == MI_AMSG ? "ENTER, then: CALL-SSID message"
                     : a->menu_sel == MI_ASMS ? "ENTER, then: number message (opt-in needed)"
                     : a->menu_sel == MI_AMAIL ? "ENTER, then: name@domain message"
                     : (a->menu_sel >= MI_GN80 && a->menu_sel <= MI_GN20) ? "ENTER: tune here, then the VFO is yours"
                     : a->menu_sel == MI_AUTO ? "answers SNR? GRID? INFO? STATUS? HEARING? AGN? MSG"
                     : a->menu_sel == MI_HBACK ? "ACK heartbeats, max 1 per station / 15 min"
                     : a->menu_sel == MI_MODE ? "</> FT8 FT4 JS8 WSPR BCN (beacons)"
                     : a->menu_sel == MI_BBANDS ? "</> scan the beacon bands, or hold one"
                     : a->menu_sel == MI_BDWELL ? "</> 3 min = every beacon heard once per band"
                     : a->menu_sel == MI_BRMODE ? (a->cfg.bcn_cw && a->rig_ok && !a->bcn_in_cw ? "the radio refused CW: listening in USB-D"
                                                                                            : "</> CW: narrow filter in the radio; or USB-D")
                     : a->menu_sel == MI_BPITCH ? "</> the CW tone (in CW mode: if the radio allows)"
                     : a->menu_sel == MI_BSNR ? "</> dB over the noise, narrow CW filter"
                     : a->menu_sel == MI_BLINES ? "</> lines from you to each beacon heard"
                     : a->menu_sel == MI_BLOG ? "</> every slot to ~/qso-zero/beacons.csv"
                     : a->menu_sel == MI_BCLEAR ? "ENTER: forget what was heard (map + table)"
                                                                          : "</> change  ENTER select";
    gfx_text(s, 4, s->h - 10, hint, C_FAINT, 1);
}

static void render_tools(app_t *a, surface_t *s, int big)
{
    char b[96];
    gfx_clear(s, C_BG);
    gfx_fill(s, 0, 0, s->w, 12, C_PANEL);
    gfx_text(s, 2, 2, "TOOLS", C_CYAN, 1);
    gfx_text(s, s->w - gfx_text_w("ESC back", 1) - 4, 2, "ESC back", C_DIM, 1);
    gfx_hgrad(s, 0, 12, s->w, 1, C_CYAN, C_MAGENTA);
    int y = 16, sc = big ? 2 : 1, lh = 10 * sc;
    gps_state_t g;
    gps_get(&g);
    gfx_text(s, 4, y, "TIME / GPS", C_MAGENTA, sc); y += lh;
    snprintf(b, sizeof b, "source %s  %s  offset %+.3f s", clk_source() == CLK_GPS ? "GPS" : "system",
             clk_locked() ? "LOCKED" : "unlocked", clk_offset());
    gfx_text(s, 4, y, b, clk_locked() ? C_MINT : C_ORANGE, 1); y += 10;
    if (a->gps_ok && gps_data() != GPS_DATA_OK)
        snprintf(b, sizeof b, "GPS: %s", gps_data() == GPS_DATA_NONE ? "no data from the port" : "unreadable data, check GPS baud");
    else snprintf(b, sizeof b, "fix %s  sats %d  %.4f %.4f  %s", g.fix ? "yes" : "no", g.sats, g.lat, g.lon, g.grid[0] ? g.grid : "------");
    gfx_text(s, 4, y, b, C_TEXT, 1); y += 12;
    gfx_text(s, 4, y, "RADIO", C_MAGENTA, sc); y += lh;
    snprintf(b, sizeof b, "%s  hamlib %d  %s", a->radio->name, a->radio->hamlib_model, a->rig_ok ? "online" : rig_error());
    gfx_text_n(s, 4, y, b, s->w / FONT_W - 1, a->rig_ok ? C_MINT : C_ORANGE, 1); y += 10;
    {
        int nb, n = 0;
        const band_t *bt = band_table(&nb);
        n = snprintf(b, sizeof b, "bands:");
        for (int i = 0; i < nb && n < (int)sizeof b - 6; ++i)
            if (app_bands(a) & (1u << i)) n += snprintf(b + n, sizeof b - n, " %.*s", (int)strlen(bt[i].name) - 1, bt[i].name);
        snprintf(b + n, sizeof b - n, "   auto QSY %s", a->cfg.auto_qsy ? "on" : "off");
        gfx_text_n(s, 4, y, b, s->w / FONT_W - 1, C_TEXT, 1); y += 10;
    }
    {
        char p[48];
        char port[160];
        app_rig_port(a, port, sizeof port);
        dev_short_name(dev_root(), port, p, sizeof p);
        snprintf(b, sizeof b, "CAT %s   audio in %s  out %s", p, a->audio_in_dev[0] ? a->audio_in_dev : "-", a->audio_out_dev[0] ? a->audio_out_dev : "-");
        gfx_text_n(s, 4, y, b, s->w / FONT_W - 1, C_TEXT, 1); y += 10;
    }
    if (s->h > 200) y += draw_wrapped(s, 4, y, a->radio->notes, s->w / FONT_W - 1, 3, C_DIM, NULL) * FONT_H + 4;   /* room on HDMI only */
    {
        const batt_t *bt = &a->batt.now;
        if (bt->present) {
            int n = snprintf(b, sizeof b, "BATTERY %d%%%s", bt->percent,
                             bt->charging ? " charging" : bt->full ? " full" : "");
            if (bt->volts > 0) n += snprintf(b + n, sizeof b - n, "  %.2f V", bt->volts);
            if (bt->amps > 0) n += snprintf(b + n, sizeof b - n, " %.2f A", bt->amps);
            else if (bt->watts > 0) n += snprintf(b + n, sizeof b - n, " %.1f W", bt->watts);
            if (bt->pct_per_hour > 0) n += snprintf(b + n, sizeof b - n, " -%.0f%%/h", bt->pct_per_hour);
            if (bt->hours_left > 0)
                snprintf(b + n, sizeof b - n, " %dh%02d %s", (int)bt->hours_left, (int)(bt->hours_left * 60) % 60,
                         bt->charging ? "to full" : "left");
            else if (!bt->charging && !bt->full) snprintf(b + n, sizeof b - n, "  (estimating)");
            gfx_text_n(s, 4, y, b, s->w / FONT_W - 1, bt->percent > 20 || bt->charging ? C_MINT : C_RED, 1);
            y += 12;
        }
    }
    gfx_text(s, 4, y, "AUDIO / DSP", C_MAGENTA, sc); y += lh;
    snprintf(b, sizeof b, "RX peak %.0f%%  last decode %.0f ms  TX level %.0f%%", audio_rx_level() * 100, a->last_decode_ms, a->cfg.tx_level * 100);
    gfx_text(s, 4, y, b, C_TEXT, 1); y += 10;
    {
        audio_rx_stats_t st;
        audio_rx_stats(&st);
        uint16_t col = C_MINT;
        if (!a->audio_ok) { snprintf(b, sizeof b, "input not open"); col = C_ORANGE; }
        else if (st.rate < 1000) {
            snprintf(b, sizeof b, "NO SAMPLES from %s%s%s", a->audio_in_dev, st.last_error[0] ? ": " : "", st.last_error);
            col = C_RED;
        } else if (audio_rx_level() < 0.0005f)
        { snprintf(b, sizeof b, "input %.0f Hz OK but SILENT: check the radio's USB audio out", st.rate); col = C_ORANGE; }
        else snprintf(b, sizeof b, "input %.0f Hz, errors %ld, restarts %ld", st.rate, st.errors, st.reopens);
        if (st.rate < 1000 && st.reopens && a->audio_ok)
            snprintf(b + strlen(b), sizeof b - strlen(b), " (restarts %ld)", st.reopens);
        gfx_text_n(s, 4, y, b, s->w / FONT_W - 1, col, 1); y += 12;
    }
    {
        uplink_stats_t u;
        uplink_get(&u);
        if (!a->cfg.wsprnet_upload) snprintf(b, sizeof b, "NET  wsprnet upload off");
        else snprintf(b, sizeof b, "NET  %s (every 5 min)  https %d  http %d  dropped %d", u.last_check == 0 ? "not checked yet" : u.online ? "ONLINE" : "offline",
                      u.sent_https, u.sent_http, u.dropped);
        gfx_text(s, 4, y, b, u.online ? C_MINT : C_DIM, 1); y += 10;
        if (u.last_error[0]) { gfx_text_n(s, 4, y, u.last_error, s->w / FONT_W - 1, C_ORANGE, 1); y += 10; }
        y += 4;
    }
    if (log_path()[0]) {
        snprintf(b, sizeof b, "log: %s", log_path());
        const char *home = getenv("HOME");
        if (home && !strncmp(log_path(), home, strlen(home))) snprintf(b, sizeof b, "log: ~%s", log_path() + strlen(home));
        gfx_text_n(s, 4, y, b, s->w / FONT_W - 1, C_DIM, 1); y += 10;
    }
    gfx_text(s, 4, y, "U tune 10s  W WSPR beacon   X halt TX   +/- TX level", C_CYAN, 1);
}

static void render_help(app_t *a, surface_t *s)
{
    (void)a;
    static const char *lines[] = {
#ifdef QSOZERO_UCONSOLE
        "KEYS (uConsole)  exit: the window's X",
        "ENTER   send / reply to selected",
        "arrows  up/down; left/right: other column",
        "TAB     next mode (FT8 FT4 JS8 WSPR BCN)",
        "PgUp/PgDn  band up/down   ESC  setup/back",
        "^Q CQ   ^E JS8 heartbeat   ^X HALT TX",
        "^U tune  ^W WSPR beacon  ^T tools",
        "F11 full screen / window   commands start with /",
#else
        "KEYS (Cardputer Zero)  hold ESC: exit",
        "ENTER   send / reply to selected",
        "fn+F/X  up/down    fn+Z/C  left/right",
        "TAB     next mode (FT8 FT4 JS8 WSPR BCN)",
        "fn+L/M  band up/down     ESC  setup",
        "^Q CQ   ^E JS8 heartbeat   ^X HALT TX",
        "^U tune  ^W WSPR beacon  ^T tools",
        "commands: / is on the sym layer",
#endif
        "/band 40  /mode js8|bcn  /sub fast  /qsy on|off",
        "/cqonly (CQ filter)  /cqmod POTA",
        "/aprs CALL msg  /sms NUM msg  /email A msg",
        "/freq 7.074  /call K1ABC  /grid FN42",
        "/level 40  /pwr 23  /baud 9600  /save  /quit",
        "/auto on|off  /hback on|off  /ghost 40|off",
        "/info TEXT  /status TEXT  /net  /upload",
#ifdef QSOZERO_UCONSOLE
        "/gps gpsd|/dev/ttyAMA0|off  /gpsbaud 9600",
        "mouse: click = select, double-click = answer",
#endif
    };
    gfx_clear(s, C_BG);
    int sc = s->w >= 640 ? 2 : 1;
    for (size_t i = 0; i < sizeof lines / sizeof *lines; ++i)
        gfx_text(s, 6, 4 + (int)i * 10 * sc + (i ? 4 : 0), lines[i], i ? C_TEXT : C_MAGENTA, sc);
}

static void draw_exit_toast(app_t *a, surface_t *s)
{
    int sc = s->w >= LARGE_W ? 2 : 1;
    const char *t = a->tx_active ? "Hold ESC to exit (stops TX)" : "Hold ESC to exit";
    int w = gfx_text_w(t, sc) + 16 * sc, h = 22 * sc;
    int x = (s->w - w) / 2, y = (s->h - h) / 2;
    gfx_fill(s, x, y, w, h, C_PANEL2);
    gfx_rect(s, x, y, w, h, C_MAGENTA);
    gfx_text(s, x + 8 * sc, y + 4 * sc, t, C_TEXT, sc);
    double f = (clk_mono() - a->esc_t0) / ESC_HOLD_S;
    if (f > 1) f = 1;
    gfx_fill(s, x + 8 * sc, y + 15 * sc, w - 16 * sc, 3 * sc, C_PANEL);
    gfx_hgrad(s, x + 8 * sc, y + 15 * sc, (int)((w - 16 * sc) * f), 3 * sc, C_PURPLE, C_MAGENTA);
}

/* Pop-up box over the current screen: a flashing border, the text wrapped
 * inside, gone after notice_until or one press of esc. */
static void draw_notice(app_t *a, surface_t *s)
{
    double now = clk_mono();
    if (!a->notice[0] || now > a->notice_until) { a->notice[0] = 0; return; }
    int sc = s->w >= LARGE_W ? 2 : 1;
    int w = s->w - 24 * sc, room = (w - 12 * sc) / (FONT_W * sc);
    int rows = wrap_rows(a->notice, room, 8);
    int h = (rows + 1) * FONT_H * sc + 16 * sc;           /* + a title row with the countdown */
    int x = (s->w - w) / 2, y = (s->h - h) / 2;
    uint16_t edge = ((int)(now * 2)) & 1 ? C_SUN : C_MAGENTA;          /* flashes twice a second */
    gfx_fill(s, x - 2 * sc, y - 2 * sc, w + 4 * sc, h + 4 * sc, edge);
    gfx_fill(s, x, y, w, h, C_PANEL);
    int left = (int)(a->notice_until - now + 0.99);
    char tag[16];
    snprintf(tag, sizeof tag, "%ds", left);
    gfx_text(s, x + 6 * sc, y + 5 * sc, "SET ON THE RADIO", C_SUN, sc);
    gfx_text(s, x + w - gfx_text_w(tag, sc) - 6 * sc, y + 5 * sc, tag, C_FAINT, sc);
    const char *t = a->notice;
    int yy = y + 9 * sc + FONT_H * sc;
    for (int r = 0; r < rows && *t; ++r) {
        int n = wrap_len(t, room);
        gfx_text_n(s, x + 6 * sc, yy, t, n, C_TEXT, sc);
        t += n;
        while (*t == ' ') ++t;
        yy += FONT_H * sc;
    }
    a->dirty = 1;                                                       /* keep flashing and counting down */
}

void ui_render(app_t *a, surface_t *s)
{
    int big = s->w >= LARGE_W;
    switch (a->screen) {
    case 1: render_menu(a, s, big); break;
    case 2: render_tools(a, s, 0); break;
    case 3: render_help(a, s); break;
    case 4: render_picker(a, s, big); break;
    default:
        if (a->mode == MODE_BCN) { if (big) render_large_bcn(a, s); else render_compact_bcn(a, s); }
        else if (big) render_large_main(a, s);
        else render_compact_main(a, s);
    }
    draw_notice(a, s);
    if (a->esc_t0 > 0) draw_exit_toast(a, s);
}

/* ------------------------------------------------------------------ */
/* keys                                                                 */
/* ------------------------------------------------------------------ */

/* ---- device picker (screen 4): radio, CAT port, audio in, audio out ---- */

static const char *dev_root(void)
{
    const char *r = getenv("QSOZERO_DEVROOT");     /* tests / screenshots only */
    return r ? r : "";
}

#define PICK_RESCAN "\x01rescan"
#define PICK_TYPE "\x01type"      /* enter a port / device by hand (uConsole) */

static const char *k_pick_title[] = {"RADIO", "CAT PORT", "AUDIO IN", "AUDIO OUT", "CAT BAUD RATE", "GPS PORT", "GPS BAUD RATE"};
static const int k_bauds[] = {4800, 9600, 19200, 38400, 57600, 115200};
#define PICK_BAUD 4
#define PICK_GPS 5
#define PICK_GPSBAUD 6

static const char *pick_current(app_t *a)
{
    switch (a->pick_kind) {
    case 0: return a->radio->id;
    case 1: return a->cfg.rig_device;
    case PICK_BAUD: {
        static char b[16];
        snprintf(b, sizeof b, "%d", a->cfg.rig_baud);
        return b;
    }
    case PICK_GPS: return a->cfg.gps_device;
    case PICK_GPSBAUD: {
        static char g[16];
        snprintf(g, sizeof g, "%d", a->cfg.gps_baud);
        return g;
    }
    case 2: return a->cfg.audio_in;
    default: return a->cfg.audio_out;
    }
}

static void fill_picker(app_t *a)
{
    char d[96];
    switch (a->pick_kind) {
    case 0: {
        int n;
        const radio_profile_t *rl = radio_list(&n);
        a->pick_n = 0;
        for (int i = 0; i < n && i < DEV_MAX; ++i, ++a->pick_n) {
            dev_opt_t *o = &a->pick[i];
            snprintf(o->value, sizeof o->value, "%s", rl[i].id);
            snprintf(o->label, sizeof o->label, "%s", rl[i].name);
            snprintf(o->desc, sizeof o->desc, "%s, %d baud, %s PTT", rl[i].serial_default, rl[i].baud, ptt_name(rl[i].ptt));
        }
        break;
    }
    case PICK_GPS: {
        a->pick_n = dev_serial_list(dev_root(), "no GPS: the system clock", a->pick, DEV_MAX);
#ifdef QSOZERO_UCONSOLE
        if (a->pick_n < DEV_MAX) {                         /* gpsd: shares the GPS with other programs */
            memmove(&a->pick[2], &a->pick[1], sizeof a->pick[0] * (a->pick_n - 1));
            snprintf(a->pick[1].value, sizeof a->pick[1].value, "gpsd");
            snprintf(a->pick[1].label, sizeof a->pick[1].label, "gpsd (shared)");
            snprintf(a->pick[1].desc, sizeof a->pick[1].desc, "via gpsd: Meshtastic, Pat etc. keep the GPS too");
            ++a->pick_n;
            /* each GPS gpsd is reading, on its own: no mixing when it reads two */
            char gp[6][64], gd[6][32];
            int ng = gps_gpsd_devices(gp, gd, 6);
            for (int k = 0; k < ng && a->pick_n < DEV_MAX; ++k) {
                memmove(&a->pick[3 + k], &a->pick[2 + k], sizeof a->pick[0] * (a->pick_n - 2 - k));
                dev_opt_t *o = &a->pick[2 + k];
                snprintf(o->value, sizeof o->value, "gpsd:%s", gp[k]);
                char sn[40];
                dev_short_name(dev_root(), gp[k], sn, sizeof sn);
                snprintf(o->label, sizeof o->label, "gpsd: %s", sn);
                snprintf(o->desc, sizeof o->desc, "via gpsd, only this GPS%s%s", gd[k][0] ? " - " : "", gd[k]);
                ++a->pick_n;
            }
        }
        a->pick_n = dev_uart_add(dev_root(), a->pick, a->pick_n, DEV_MAX);   /* e.g. the AIO v2's GPS */
#endif
        snprintf(a->pick[0].label, sizeof a->pick[0].label, "none");
        char cat[160];
        app_rig_port(a, cat, sizeof cat);
        for (int i = 1; i < a->pick_n; ++i)                /* the radio's port can't be the GPS */
            if (!strcmp(a->pick[i].value, cat)) snprintf(a->pick[i].desc, sizeof a->pick[i].desc, "the radio's CAT port");
        break;
    }
    case PICK_GPSBAUD: {
        static const int gb[] = {4800, 9600, 19200, 38400, 57600, 115200};
        a->pick_n = 0;
        for (size_t i = 0; i < sizeof gb / sizeof *gb && a->pick_n < DEV_MAX; ++i) {
            dev_opt_t *o = &a->pick[a->pick_n++];
            snprintf(o->value, sizeof o->value, "%d", gb[i]);
            snprintf(o->label, sizeof o->label, "%d baud", gb[i]);
            snprintf(o->desc, sizeof o->desc, "%s", gb[i] == 9600 ? "most USB / serial GPS receivers" : gb[i] == 4800 ? "older NMEA receivers"
                                                    : gb[i] == 115200 ? "e.g. ATGM336H modules" : "set to match the receiver");
        }
        break;
    }
    case PICK_BAUD: {
        a->pick_n = 0;
        dev_opt_t *o = &a->pick[a->pick_n++];
        snprintf(o->value, sizeof o->value, "0");
        snprintf(o->label, sizeof o->label, "auto (%d)", a->radio->baud);
        snprintf(o->desc, sizeof o->desc, "the %s's usual setting", a->radio->name);
        for (size_t i = 0; i < sizeof k_bauds / sizeof *k_bauds && a->pick_n < DEV_MAX; ++i) {
            o = &a->pick[a->pick_n++];
            snprintf(o->value, sizeof o->value, "%d", k_bauds[i]);
            snprintf(o->label, sizeof o->label, "%d baud", k_bauds[i]);
            snprintf(o->desc, sizeof o->desc, "%s", k_bauds[i] == a->radio->baud ? "the radio's default" : "set the radio's CAT baud to the same");
        }
        break;
    }
    case 1:
        {
            char port[160], sn[48];
            app_rig_port(a, port, sizeof port);
            dev_short_name(dev_root(), port, sn, sizeof sn);
            snprintf(d, sizeof d, "finds the %s's port (now: %s)", a->radio->name, sn);
        }
        a->pick_n = dev_serial_list(dev_root(), d, a->pick, DEV_MAX);
        break;
    case 2: case 3: {
        char now[48] = "none found";
        const char *cur = a->pick_kind == 2 ? a->audio_in_dev : a->audio_out_dev;
        if (cur[0]) dev_short_name(dev_root(), cur, now, sizeof now);
        snprintf(d, sizeof d, "the radio's USB sound card (now: %s)", now);
        a->pick_n = dev_audio_list(dev_root(), a->pick_kind == 2, d, a->pick, DEV_MAX);
        break;
    }
    }
#ifdef QSOZERO_UCONSOLE
    /* a "type it in" row, for ports that don't show up the usual way (e.g. a
     * GPS on a board where the listed port is some other device) */
    if ((a->pick_kind == 1 || a->pick_kind == 2 || a->pick_kind == 3 || a->pick_kind == PICK_GPS) && a->pick_n < DEV_MAX) {
        dev_opt_t *t = &a->pick[a->pick_n++];
        snprintf(t->value, sizeof t->value, "%s", PICK_TYPE);
        snprintf(t->label, sizeof t->label, "<< Type it in >>");
        snprintf(t->desc, sizeof t->desc, "%s", a->pick_kind == 1 || a->pick_kind == PICK_GPS ? "any serial port, e.g. /dev/ttyS0 or /dev/ttyUSB2"
                                                 : "any ALSA device, e.g. plughw:CARD=Device,DEV=0 or default");
    }
#endif
    if (a->pick_kind > 0 && a->pick_kind != PICK_BAUD && a->pick_kind != PICK_GPSBAUD && a->pick_n < DEV_MAX) {   /* "Rescan" row on top */
        memmove(&a->pick[1], &a->pick[0], sizeof a->pick[0] * a->pick_n);
        snprintf(a->pick[0].value, sizeof a->pick[0].value, "%s", PICK_RESCAN);
        snprintf(a->pick[0].label, sizeof a->pick[0].label, "<< Rescan >>");
        snprintf(a->pick[0].desc, sizeof a->pick[0].desc, "look again (after plugging something in)");
        ++a->pick_n;
    }
    /* put the cursor on the current choice */
    const char *cur = pick_current(a);
    a->pick_sel = a->pick_kind > 0 && a->pick_kind != PICK_BAUD && a->pick_kind != PICK_GPSBAUD ? 1 : 0;   /* "auto" when nothing else matches */
    for (int i = 0; i < a->pick_n; ++i)
        if (!strcmp(a->pick[i].value, cur) || (cur[0] && !strcmp(a->pick[i].label, cur))) a->pick_sel = i;
}

static void open_picker(app_t *a, int menu_item)
{
    a->pick_kind = menu_item == MI_RADIO ? 0 : menu_item == MI_PORT ? 1 : menu_item == MI_BAUD ? PICK_BAUD
                 : menu_item == MI_GPS ? PICK_GPS : menu_item == MI_GPSBAUD ? PICK_GPSBAUD : menu_item == MI_AIN ? 2 : 3;
    fill_picker(a);
    a->screen = 4;
}

static void picker_apply(app_t *a)
{
    const char *v = a->pick[a->pick_sel].value;
    if (!strcmp(v, PICK_RESCAN)) {
        int before = a->pick_n;
        fill_picker(a);
        a->pick_sel = 0;
        app_status(a, "found %d device%s", a->pick_n - 2, a->pick_n - 2 == 1 ? "" : "s");
        (void)before;
        return;                                            /* stay in the list */
    }
    if (!strcmp(v, PICK_TYPE)) {                           /* the input line, with the command started */
        const char *c = a->pick_kind == 1 ? "/port " : a->pick_kind == 2 ? "/ain " : a->pick_kind == 3 ? "/aout " : "/gps ";
        snprintf(a->input, sizeof a->input, "%s", c);
        a->input_len = (int)strlen(a->input);
        a->screen = 0;
        app_status(a, "type the %s, then ENTER", a->pick_kind == 1 ? "CAT port" : a->pick_kind == PICK_GPS ? "GPS port" : "ALSA device");
        return;
    }
    switch (a->pick_kind) {
    case 0: app_use_radio(a, v); break;
    case 1: app_use_rig_device(a, v); break;
    case PICK_BAUD: app_use_rig_baud(a, atoi(v)); break;
    case PICK_GPS: app_use_gps(a, v, 0); break;
    case PICK_GPSBAUD: app_use_gps(a, NULL, atoi(v)); break;
    case 2: app_use_audio(a, v, NULL); break;
    default: app_use_audio(a, NULL, v);
    }
    a->screen = 1;
}

static void render_picker(app_t *a, surface_t *s, int big)
{
    int sc = big ? 2 : 1;
    gfx_clear(s, C_BG);
    gfx_fill(s, 0, 0, s->w, 12 * sc, C_PANEL);
    gfx_text(s, 2 * sc, 2 * sc, k_pick_title[a->pick_kind], C_MAGENTA, sc);
    gfx_text(s, s->w - gfx_text_w("ESC back", 1) - 4, 2 * sc, "ESC back", C_DIM, 1);
    gfx_hgrad(s, 0, 12 * sc, s->w, 1, C_MAGENTA, C_CYAN);
    if (a->pick_kind > 0 && a->pick_kind != PICK_BAUD && a->pick_kind != PICK_GPSBAUD && a->pick_n <= 2) {
        const char *what = a->pick_kind == 1 || a->pick_kind == PICK_GPS ? "no USB serial ports found" : a->pick_kind == 2 ? "nothing that records found" : "nothing that plays found";
        gfx_text(s, 8, s->h - 34 * sc, what, C_ORANGE, sc);
        gfx_text(s, 8, s->h - 24 * sc, "plug the radio in, then Rescan", C_DIM, sc);
    }
    int y0 = 16 * sc, rowh = 21 * sc;
    int vis = (s->h - y0 - 12) / rowh;
    int first = a->pick_sel - vis + 1;
    if (first < 0) first = 0;
    const char *cur = pick_current(a);
    int cols = s->w / (FONT_W * sc) - 3;
    for (int i = first; i < a->pick_n && i < first + vis; ++i) {
        const dev_opt_t *o = &a->pick[i];
        int y = y0 + (i - first) * rowh;
        int is_cur = strcmp(o->value, PICK_RESCAN) && (!strcmp(o->value, cur) || (cur[0] && !strcmp(o->label, cur)));
        if (i == a->pick_sel) { gfx_fill(s, 0, y - 1, s->w, rowh - 2, C_PANEL2); gfx_fill(s, 0, y - 1, 3 * sc, rowh - 2, C_MAGENTA); }
        gfx_text_n(s, 8 * sc, y, o->label, cols - 10, i == a->pick_sel ? C_TEXT : C_CYAN, sc);
        if (is_cur) gfx_text(s, s->w - gfx_text_w("in use", sc) - 6 * sc, y, "in use", C_MINT, sc);
        gfx_text_n(s, 8 * sc, y + 10 * sc, o->desc, cols, C_DIM, sc);
    }
    gfx_text(s, 4, s->h - 10, a->pick_kind == PICK_BAUD || a->pick_kind == PICK_GPSBAUD ? "ENTER use  then Setup > Save settings" : "ENTER use  R rescan  then Setup > Save settings", C_FAINT, 1);
}

static void menu_change(app_t *a, int dir)
{
    int nb;
    band_table(&nb);
    switch (a->menu_sel) {
    case MI_MODE: app_set_mode(a, app_next_mode(a, dir)); break;
    case MI_BBANDS: {                                  /* scan -> hold 20 -> hold 17 ... (the radio's bands) */
        unsigned bb = app_bcn_bands(a);
        int opts[BCN_NBANDS + 1], n = 0, cur = 0;
        opts[n++] = -1;
        for (int k = 0; k < BCN_NBANDS; ++k) if (bb & (1u << k)) opts[n++] = k;
        for (int i = 1; i < n; ++i) if (!a->cfg.bcn_scan && a->band == BCN_BAND0 + opts[i]) cur = i;
        int nx = (cur + n + dir) % n;
        a->cfg.bcn_scan = opts[nx] < 0;
        app_set_band(a, a->cfg.bcn_scan ? app_bcn_band_now(a, clk_now()) : BCN_BAND0 + opts[nx]);
        break;
    }
    case MI_BDWELL: {
        static const int v[] = {3, 6, 9, 15, 30};
        int k = 0;
        for (int i = 0; i < 5; ++i) if (v[i] == a->cfg.bcn_dwell) k = i;
        k = k + dir < 0 ? 0 : k + dir > 4 ? 4 : k + dir;
        a->cfg.bcn_dwell = v[k];
        break;
    }
    case MI_BPITCH:
        a->cfg.bcn_pitch = (int)fmax(400, fmin(1000, a->cfg.bcn_pitch + dir * 50));
        app_set_band(a, a->band);                      /* retune: dial = beacon - pitch */
        break;
    case MI_BRMODE:
        a->cfg.bcn_cw = !a->cfg.bcn_cw;
        app_set_band(a, a->band);                      /* retune in the new mode */
        break;
    case MI_BSNR: a->cfg.bcn_min_snr = (int)fmax(0, fmin(20, a->cfg.bcn_min_snr + dir)); break;
    case MI_BLINES: a->cfg.bcn_lines = !a->cfg.bcn_lines; break;
    case MI_BLOG: a->cfg.bcn_log = !a->cfg.bcn_log; break;
    case MI_SUB: a->js8_sub = (a->js8_sub + 4 + dir) % 4; break;
    case MI_BAND: app_step_band(a, dir); break;
    case MI_RADIO: case MI_PORT: case MI_BAUD: case MI_GPS: case MI_GPSBAUD: case MI_AIN: case MI_AOUT: open_picker(a, a->menu_sel); break;
    case MI_TXL: a->cfg.tx_level = (float)fmax(0.05, fmin(1.0, a->cfg.tx_level + dir * 0.05)); break;
    case MI_WPWR: {
        static const int v[] = {0,3,7,10,13,17,20,23,27,30,33,37,40,43,47};
        int k = 0;
        for (int i = 0; i < 15; ++i) if (v[i] == wspr_valid_dbm(a->cfg.wspr_dbm)) k = i;
        k = k + dir < 0 ? 0 : k + dir > 14 ? 14 : k + dir;
        a->cfg.wspr_dbm = v[k];
        break;
    }
    case MI_WPCT: a->cfg.wspr_tx_pct = (int)fmax(0, fmin(100, a->cfg.wspr_tx_pct + dir * 10)); break;
    case MI_AGRID: a->cfg.auto_grid = !a->cfg.auto_grid; break;
    case MI_PSK: a->cfg.pskreporter = !a->cfg.pskreporter; break;
    case MI_GHOST: app_set_ghostnet(a, !a->cfg.ghostnet); break;
    case MI_AINLVL: app_audio_level(a, 1, dir * 5); break;
    case MI_AOUTLVL: app_audio_level(a, 0, dir * 5); break;
    case MI_CQMOD: {
        static const char *pre[] = {"", "DX", "POTA", "SOTA", "QRP"};
        int k = 0, n = (int)(sizeof pre / sizeof *pre);
        for (int i = 0; i < n; ++i) if (!strcmp(pre[i], a->cfg.cq_mod)) k = i;
        app_set_cq_mod(a, pre[(k + n + dir) % n]);
        break;
    }
    case MI_GN80: app_ghostnet_band(a, 1); break;
    case MI_GN40: app_ghostnet_band(a, 3); break;
    case MI_GN20: app_ghostnet_band(a, 5); break;
    case MI_QSY:
        a->cfg.auto_qsy = !a->cfg.auto_qsy;
        if (a->cfg.auto_qsy) app_set_band(a, a->band);    /* snap to the mode frequency now */
        break;
    case MI_AUTO: a->cfg.js8_autoreply = !a->cfg.js8_autoreply; break;
    case MI_HBACK: a->cfg.js8_hb_ack = !a->cfg.js8_hb_ack; break;
    case MI_WRX: a->cfg.wspr_rx = !a->cfg.wspr_rx; break;
    }
}

static void menu_enter(app_t *a)
{
    switch (a->menu_sel) {
    case MI_CALL: snprintf(a->input, sizeof a->input, "/call "); a->input_len = 6; a->screen = 0; break;
    case MI_GRID: snprintf(a->input, sizeof a->input, "/grid "); a->input_len = 6; a->screen = 0; break;
    case MI_INFO: snprintf(a->input, sizeof a->input, "/info "); a->input_len = 6; a->screen = 0; break;
    case MI_STATUS: snprintf(a->input, sizeof a->input, "/status "); a->input_len = 8; a->screen = 0; break;
    case MI_TUNE: a->screen = 0; app_tune(a, TUNE_SECONDS); break;
    case MI_ARESCAN: app_rescan_audio(a); break;
    case MI_CQMOD: snprintf(a->input, sizeof a->input, "/cqmod "); a->input_len = 7; a->screen = 0; break;
    case MI_APRS: break;
    case MI_APOS: a->screen = 0; app_aprs_position(a); break;
    case MI_AMSG: snprintf(a->input, sizeof a->input, "/aprs "); a->input_len = 6; a->screen = 0; break;
    case MI_ASMS: snprintf(a->input, sizeof a->input, "/sms "); a->input_len = 5; a->screen = 0; break;
    case MI_AMAIL: snprintf(a->input, sizeof a->input, "/email "); a->input_len = 7; a->screen = 0; break;
    case MI_SAVE: app_status(a, config_save(&a->cfg, config_default_path()) ? "save failed" : "settings saved"); a->screen = 0; break;
    case MI_QUIT: a->quit = 1; break;
    case MI_BCLEAR: app_bcn_clear(a); break;
    default: menu_change(a, 1);
    }
}

void ui_start(app_t *a)
{
    a->screen = 1;
    a->menu_sel = MI_RADIO;
    a->dirty = 1;
}

void ui_key(app_t *a, const keyev_t *k)
{
    a->dirty = 1;
    /* launcher convention: hold ESC to exit (from any screen) */
    if (k->key == K_ESC_HOLDING) { a->esc_t0 = clk_mono(); return; }
    if (k->key == K_ESC_HOLD) { a->esc_t0 = 0; a->quit = 1; return; }
    if (k->key == K_ESC) a->esc_t0 = 0;
    if (k->key == K_ESC && a->notice[0] && clk_mono() < a->notice_until) { a->notice[0] = 0; return; }   /* esc closes the pop-up */
    int ctrl = k->mods & MOD_CTRL;
    /* global hot keys */
    if (ctrl && k->key == K_CHAR) {
        switch (k->ch) {
        case 'x': app_halt_tx(a); return;
        case 't': a->screen = a->screen == 2 ? 0 : 2; return;
        case 'u': app_tune(a, TUNE_SECONDS); return;
        case 'w': if (a->mode != MODE_WSPR) app_set_mode(a, MODE_WSPR); app_toggle_wspr(a); return;
        case 'q': app_call_cq(a); return;
        case 'e': app_send_heartbeat(a); return;
        case 'r': app_reply_selected(a); return;
        case 'n': case 'p':
            if (a->mode == MODE_BCN) a->cfg.bcn_scan = 0;    /* a band chosen by hand: hold it */
            app_step_band(a, k->ch == 'n' ? 1 : -1);
            return;
        /* (no Ctrl + ; . , / arrows: on the Cardputer Zero those are Sym codes;
         *  its arrows are Fn + F / X / Z / C, which arrive as real arrow keys) */
        }
    }
    if (k->key == K_F1) { a->screen = a->screen == 3 ? 0 : 3; return; }

    if (a->screen == 1) {
        switch (k->key) {
        case K_ESC: a->screen = 0; break;
        case K_UP: a->menu_sel = menu_step(a, a->menu_sel, -1); break;
        case K_DOWN: a->menu_sel = menu_step(a, a->menu_sel, 1); break;
        case K_LEFT: menu_change(a, -1); break;
        case K_RIGHT: menu_change(a, 1); break;
        case K_ENTER: menu_enter(a); break;
        }
        return;
    }
    if (a->screen == 2) {
        if (k->key == K_ESC) a->screen = 0;
        else if (k->key == K_CHAR) {
            switch (k->ch) {
            case 'u': case 'U': app_tune(a, TUNE_SECONDS); break;
            case 'w': case 'W': if (a->mode != MODE_WSPR) app_set_mode(a, MODE_WSPR); app_toggle_wspr(a); break;
            case 'x': case 'X': app_halt_tx(a); break;
            case '+': case '=': a->cfg.tx_level = (float)fmin(1.0, a->cfg.tx_level + 0.05); break;
            case '-': a->cfg.tx_level = (float)fmax(0.05, a->cfg.tx_level - 0.05); break;
            }
        }
        return;
    }
    if (a->screen == 3) { a->screen = 0; return; }
    if (a->screen == 4) {
        switch (k->key) {
        case K_ESC: a->screen = 1; break;
        case K_UP: if (a->pick_sel > 0) --a->pick_sel; break;
        case K_DOWN: if (a->pick_sel + 1 < a->pick_n) ++a->pick_sel; break;
        case K_ENTER: if (a->pick_n) picker_apply(a); break;
        case K_CHAR: if (k->ch == 'r' || k->ch == 'R') fill_picker(a); break;
        }
        return;
    }

    /* main screen */
    int step = (k->mods & MOD_SHIFT) ? 100 : 10;
    switch (k->key) {
    case K_CLICK: {                         /* click a decode: select it; double-click: answer it (= Enter) */
        int i = ui_line_at(k->x, k->y);
        if (i < 0 || i >= a->nlines) break;
        a->sel = i;
        if (k->clicks >= 2 && !a->input_len) app_reply_selected(a);
        break;
    }
    case K_CHAR:
        if (a->input_len < (int)sizeof a->input - 1 && k->ch >= 32 && k->ch < 127) {
            a->input[a->input_len++] = (char)k->ch;
            a->input[a->input_len] = 0;
        }
        break;
    case K_BKSP: if (a->input_len) a->input[--a->input_len] = 0; break;
    case K_ENTER: app_submit_input(a); break;
    case K_TAB: app_set_mode(a, app_next_mode(a, 1)); break;
    case K_ESC:
        if (a->input_len) { a->input_len = 0; a->input[0] = 0; }
        else if (a->sel >= 0) a->sel = -1;
        else { a->screen = 1; }
        break;
    case K_UP: case K_DOWN:                 /* up = older, down = newer (both list layouts) */
        if (k->key == K_DOWN) goto list_down;
        {                                   /* previous listed line (the filter may hide some) */
        int i = a->sel < 0 ? a->nlines : a->sel;
        while (--i >= 0 && !line_shown(a, &a->lines[i])) {}
        if (i >= 0) a->sel = i;
        break;
        }
    list_down:                              /* next listed line; past the newest = back to live */
        if (a->sel >= 0) {
            int i = a->sel;
            while (++i < a->nlines && !line_shown(a, &a->lines[i])) {}
            a->sel = i < a->nlines ? i : -1;
        }
        break;
    case K_LEFT: case K_RIGHT:
        if (a->mode == MODE_BCN) {                       /* BCN: the map's band */
            unsigned bb = app_bcn_bands(a);
            int v = bcn_view_band(a);
            for (int n = 0; n < BCN_NBANDS && bb; ++n) {
                v = (v + (k->key == K_RIGHT ? 1 : BCN_NBANDS - 1)) % BCN_NBANDS;
                if (bb & (1u << v)) break;
            }
            a->bcn_view = v;
            break;
        }
        /* two columns with a decode selected: hop to the same row in the
         * other column (the nearest decode there). Otherwise: audio offset. */
        if (g_cells_ok && a->sel >= 0) {
            int sc = -1, sr = -1;
            for (int c = 0; c < 2 && sc < 0; ++c)
                for (int r = 0; r < g_cell_rows; ++r) if (g_cell[c][r] == a->sel) { sc = c; sr = r; break; }
            if (sc >= 0) {
                int tc = k->key == K_RIGHT ? 1 : 0;
                if (tc != sc) {
                    int best = -1, bd = 99;
                    for (int r = 0; r < g_cell_rows; ++r)
                        if (g_cell[tc][r] >= 0 && abs(r - sr) < bd) { bd = abs(r - sr); best = g_cell[tc][r]; }
                    if (best >= 0) a->sel = best;
                }
                break;                              /* already in that column: stay */
            }
        }
        if (k->key == K_LEFT) a->rx_off = (int)fmax(200, a->rx_off - step);
        else a->rx_off = (int)fmin(2900, a->rx_off + step);
        a->tx_off = a->rx_off;
        break;
    case K_PGUP: case K_PGDN:
        if (a->mode == MODE_BCN && a->cfg.bcn_scan) { a->cfg.bcn_scan = 0; app_status(a, "BCN: holding the band (Setup > Beacon bands to scan)"); }
        app_step_band(a, k->key == K_PGUP ? 1 : -1);
        break;
    }
}
