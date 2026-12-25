#include "beacon.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "fft/kiss_fftr.h"
#include "cwdec.h"

/* In sending order: at 00:00:00 UTC 4U1UN is on 14.100, W6WX... follow it.
 * Positions are the published site coordinates, rounded. */
static const bcn_station_t k_bcn[BCN_COUNT] = {
    {"4U1UN", "New York", "FN30", 40.75f, -73.97f},
    {"VE8AT", "Inuvik", "CP38", 68.32f, -133.60f},
    {"W6WX", "California", "CM97", 37.16f, -121.90f},
    {"KH6RS", "Maui", "BL10", 20.75f, -156.43f},
    {"ZL6B", "New Zealand", "RE78", -41.06f, 175.60f},
    {"VK6RBP", "W Australia", "OF87", -32.10f, 116.05f},
    {"JA2IGY", "Japan", "PM84", 34.45f, 136.80f},
    {"RR9O", "Novosibirsk", "NO14", 54.98f, 82.90f},
    {"VR2B", "Hong Kong", "OL72", 22.27f, 114.15f},
    {"4S7B", "Sri Lanka", "MJ96", 6.90f, 79.87f},
    {"ZS6DN", "South Africa", "KG44", -25.90f, 28.30f},
    {"5Z4B", "Kenya", "KI88", -1.25f, 36.90f},
    {"4X6TU", "Israel", "KM72", 32.06f, 34.77f},
    {"OH2B", "Finland", "KP20", 60.30f, 24.00f},
    {"CS3B", "Madeira", "IM12", 32.80f, -17.00f},
    {"LU4AA", "Argentina", "GF05", -34.60f, -58.40f},
    {"OA4B", "Peru", "FH17", -12.08f, -76.90f},
    {"YV5B", "Venezuela", "FK60", 10.40f, -66.90f},
};
static const int64_t k_freq[BCN_NBANDS] = {14100000, 18110000, 21150000, 24930000, 28200000};

const bcn_station_t *bcn_station(int i) { return i >= 0 && i < BCN_COUNT ? &k_bcn[i] : NULL; }
int64_t bcn_freq(int k) { return k >= 0 && k < BCN_NBANDS ? k_freq[k] : 0; }

int bcn_slot(double utc)
{
    double c = fmod(utc, BCN_CYCLE_S);
    if (c < 0) c += BCN_CYCLE_S;
    int s = (int)(c / BCN_SLOT_S);
    return s < BCN_COUNT ? s : BCN_COUNT - 1;
}

/* each beacon starts on 20 m and moves up one band per slot */
int bcn_on_air(int k, double utc) { return ((bcn_slot(utc) - k) % BCN_COUNT + BCN_COUNT) % BCN_COUNT; }

int bcn_find(const char *call)
{
    for (int i = 0; i < BCN_COUNT; ++i) if (!strcmp(k_bcn[i].call, call)) return i;
    return -1;
}

/* ---- detector ----
 * 512-point FFT frames (42.7 ms, 23.4 Hz bins) every 128 samples (10.7 ms):
 * short enough to see the 55 ms gaps inside the callsign's letters, so a
 * long letter (the "1" in 4U1UN is .---- , 0.93 s) breaks up and isn't
 * taken for a dash. The dashes are then the long (0.8 - 4.6 s) tone
 * stretches that follow each other at the end of the slot; two or more
 * dashes running together count by their length. (The frames stretch a tone
 * by ~0.07 s: a dash reads 0.87 s, a strong Y, -.-- , 0.79 s.) */
#define BN 512
#define BHOP 128
#define NOISE_CAL 0.726f /* noise alone: its quietest 10% of quarter-second windows (5 bins) average 0.726 x its mean (measured over 2100 bins) */
#define BSPAN 19          /* bins each side of the pitch kept: +-445 Hz */

/* what a beacon sends, as measured on the air (see bcn_classify) */
#define CALL_T0 0.08      /* s: the callsign starts */
#define CALL_WPM 22.25
#define DASH_AFTER 0.38   /* s: end of the callsign to the first dash */
#define DASH_LEN 0.80
#define DASH_STEP 1.00    /* s: start of one dash to the next */

typedef struct { int k0, k1; } seg_t;

static int cmpf(const void *x, const void *y) { float d = *(const float *)x - *(const float *)y; return (d > 0) - (d < 0); }

int bcn_detect(const int16_t *pcm, int n, int rate, float pitch_hz, float min_snr_db, bcn_result_t *out)
{
    return bcn_detect_ex(pcm, n, rate, pitch_hz, 60, min_snr_db, out);
}

/* edit distance, for callsigns read with one character wrong */
static int lev(const char *a, const char *b)
{
    int la = (int)strlen(a), lb = (int)strlen(b), d[17][17];
    if (la > 16 || lb > 16) return 99;
    for (int i = 0; i <= la; ++i) d[i][0] = i;
    for (int j = 0; j <= lb; ++j) d[0][j] = j;
    for (int i = 1; i <= la; ++i)
        for (int j = 1; j <= lb; ++j) {
            int c = d[i - 1][j - 1] + (a[i - 1] != b[j - 1]);
            if (d[i - 1][j] + 1 < c) c = d[i - 1][j] + 1;
            if (d[i][j - 1] + 1 < c) c = d[i][j - 1] + 1;
            d[i][j] = c;
        }
    return d[la][lb];
}

int bcn_match(const char *cw, int *exact)
{
    char t[16];
    int n = 0;
    for (const char *p = cw; *p && n < 15; ++p) if (*p != ' ') t[n++] = *p;   /* a gap read as a word space */
    t[n] = 0;
    if (exact) *exact = 0;
    if (n < 3) return -1;
    int best = -1, bd = 99, ties = 0;
    for (int i = 0; i < BCN_COUNT; ++i) {
        int d = lev(t, k_bcn[i].call);
        if (d < bd) { bd = d; best = i; ties = 0; }
        else if (d == bd) ++ties;
    }
    if (bd == 0) { if (exact) *exact = 1; return best; }
    return bd == 1 && !ties && n >= 4 ? best : -1;
}

int bcn_detect_ex(const int16_t *pcm, int n, int rate, float pitch_hz, float search_hz,
                  float min_snr_db, bcn_result_t *out)
{
    memset(out, 0, sizeof *out);
    out->pitch = pitch_hz;
    int nfr = n >= BN ? (n - BN) / BHOP + 1 : 0;
    if (nfr < 50 || rate <= 0) return 0;
    float bw = (float)rate / BN;
    int c = (int)lroundf(pitch_hz / bw);
    if (c - BSPAN < 1 || c + BSPAN >= BN / 2) return 0;
    int nb = 2 * BSPAN + 1;
    float *P = malloc(sizeof(float) * nfr * nb);
    float *r = malloc(sizeof(float) * nfr), *rs = malloc(sizeof(float) * nfr);
    seg_t *seg = malloc(sizeof(seg_t) * (nfr / 2 + 2));
    kiss_fftr_cfg cfg = kiss_fftr_alloc(BN, 0, NULL, NULL);
    if (!P || !r || !rs || !seg || !cfg) { free(P); free(r); free(rs); free(seg); free(cfg); return 0; }
    float win[BN], in[BN];
    kiss_fft_cpx X[BN / 2 + 1];
    for (int i = 0; i < BN; ++i) win[i] = 0.5f - 0.5f * cosf(2 * (float)M_PI * i / BN);
    for (int f = 0; f < nfr; ++f) {
        const int16_t *p = pcm + (size_t)f * BHOP;
        for (int i = 0; i < BN; ++i) in[i] = p[i] * win[i];
        kiss_fftr(cfg, in, X);
        for (int j = 0; j < nb; ++j) {
            kiss_fft_cpx z = X[c - BSPAN + j];
            P[f * nb + j] = z.r * z.r + z.i * z.i;
        }
    }
    free(cfg);

    /* The noise, measured at each frequency over time, not beside the tone:
     * the radio's filter shapes the noise (an X6200 CW filter is 10-15 dB
     * down 200 Hz from its centre), so the bins either side of the tone say
     * nothing about the noise at the tone - measured there, noise alone in a
     * CW filter read as "4 dashes at +13 dB". A beacon leaves at least ~2 s of
     * its slot quiet (after the dashes), so the quietest tenth of the slot,
     * in quarter-second windows, is noise; picking the quietest makes it read
     * low by a fixed amount (NOISE_CAL), put back here. Each bin is pooled
     * with two either side (the filter is near flat over +-47 Hz). */
    int wl = (int)lround(0.25 * rate / BHOP), nw = nfr / wl;   /* quarter-second windows */
    int nq = nw / 10 < 3 ? 3 : nw / 10;                    /* the quietest 10%: a beacon leaves ~2 s quiet */
    float *nz = malloc(sizeof(float) * nb), *wm = malloc(sizeof(float) * (nw + 1));
    if (!nz || !wm || nw < 8) { free(nz); free(wm); free(P); free(r); free(rs); free(seg); return 0; }
    float cal = NOISE_CAL;
    for (int j = 2; j + 2 < nb; ++j) {
        for (int w = 0; w < nw; ++w) {
            double s = 0;
            for (int f = w * wl; f < (w + 1) * wl; ++f) for (int d = -2; d <= 2; ++d) s += P[f * nb + j + d];
            wm[w] = (float)(s / (5 * wl));
        }
        qsort(wm, nw, sizeof(float), cmpf);
        double s = 0;
        for (int w = 0; w < nq; ++w) s += wm[w];
        nz[j] = (float)(s / nq / cal);
        if (nz[j] <= 0) nz[j] = 1e-9f;
    }
    free(wm);

    /* the tone: the bin within +-search_hz that stands highest over its own
     * noise (not the loudest: in CW that is just the middle of the filter) */
    int reach = (int)ceilf(search_hz / bw), best = BSPAN;
    if (reach > BSPAN - 2) reach = BSPAN - 2;
    double bestv = -1;
    for (int j = BSPAN - reach; j <= BSPAN + reach; ++j) {
        double sum = 0;
        for (int f = 0; f < nfr; ++f) sum += P[f * nb + j];
        double v = sum / nfr / nz[j];
        if (v > bestv) { bestv = v; best = j; }
    }
    out->pitch = (c - BSPAN + best) * bw;
    float noise = nz[best];
    free(nz);

    /* tone power over the noise (0 = noise only), lightly smoothed */
    for (int f = 0; f < nfr; ++f) r[f] = P[f * nb + best] / noise - 1;
    free(P);
    for (int f = 0; f < nfr; ++f) {
        float s = r[f], w = 1;
        if (f > 0) { s += r[f - 1]; ++w; }
        if (f + 1 < nfr) { s += r[f + 1]; ++w; }
        rs[f] = s / w;
    }

    /* tone on / off, with hysteresis (on at the threshold, off 3 dB under) */
    float on = powf(10, min_snr_db / 10), off = on / 2;
    int ns = 0, state = 0, k0 = 0;
    for (int f = 0; f <= nfr; ++f) {
        int hi = f < nfr && (state ? rs[f] >= off : rs[f] >= on);
        if (hi && !state) { state = 1; k0 = f; }
        else if (!hi && state) {
            state = 0;
            if (ns && k0 - seg[ns - 1].k1 <= 2) seg[ns - 1].k1 = f;   /* bridge a 1-2 frame dropout */
            else seg[ns++] = (seg_t){k0, f};
        }
    }
    double fs = (double)BHOP / rate;                        /* seconds per frame */
    /* a tone on for most of the slot is a carrier (birdie), not a beacon */
    for (int i = 0; i < ns; ++i)
        if ((seg[i].k1 - seg[i].k0) * fs > 4.6) { free(r); free(rs); free(seg); return 0; }
    /* the dash group: the last long stretch, and the long ones just before it */
    int last = -1;
    for (int i = ns - 1; i >= 0 && last < 0; --i) if ((seg[i].k1 - seg[i].k0) * fs >= 0.8) last = i;
    if (last < 0) { free(r); free(rs); free(seg); return 0; }
    int first = last, prev_start = seg[last].k0;
    for (int i = last - 1; i >= 0; --i) {
        double d = (seg[i].k1 - seg[i].k0) * fs;
        if (d < 0.8) continue;
        if ((prev_start - seg[i].k1) * fs >= 0.35) break;
        first = i;
        prev_start = seg[i].k0;
    }
    /* the dashes: the first starts where the group starts (100 W, as strong
     * as the callsign); each is 0.8 s, 1 s apart. Measure each over its
     * middle half - weak ones come and go in the noise,
     * too broken up to be long stretches - and count it if the average
     * clears the threshold. Power only goes down, so stop at the first miss. */
    int dashes = 0, T1 = seg[first].k0;
    double S = DASH_STEP / fs, L = DASH_LEN / fs;
    for (int k = 0; k < 4; ++k) {
        int m0 = T1 + (int)lround(k * S + 0.25 * L), m1 = T1 + (int)lround(k * S + 0.75 * L);
        if (m1 > nfr) break;
        double s = 0;
        for (int f = m0; f < m1; ++f) s += r[f];
        double v = s / (m1 - m0);
        if (v < on) break;
        out->snr[dashes++] = (float)(10 * log10(v));
    }
    out->dashes = dashes;
    out->call_end = (float)(T1 * fs);
    free(r); free(rs); free(seg);
    /* the callsign, read from the audio before the first dash */
    if (dashes) {
        int cn = (int)((out->call_end - 0.05) * rate);
        if (cn > rate / 2 && cn <= n) cw_decode(pcm, cn, rate, out->pitch, 22, out->cw, sizeof out->cw);
    }
    return dashes;
}

/* ---- is it really the beacon? ----
 * bcn_detect only looks for long tones. Here the slot is compared with what
 * the scheduled beacon sends. Measured on an X6200, 2026-12-12 (CS3B and
 * ZS6DN, 27 slots): the callsign starts 0.08 s into the slot at 22.25 wpm,
 * the first dash 0.38 s after it ends; dashes 0.80 s long, 1.00 s apart.
 * The keying followed the callsign at 0.44 - 0.81 in the clear ones; in some
 * 500 other slots nothing fitted its callsign better than 0.38. */
#define ER 200            /* envelope points a second */
#define MATCH_SURE 0.42f  /* keying that is the callsign */
#define MATCH_DASH 0.33f  /* ... with a clear first dash after it as well */
#define MATCH_TRACE 0.30f /* a trace of it */
#define DASH_CLEAR 5.0f   /* dB, that dash */
/* Fading can spoil a good callsign enough for another to fit it a little
 * better (CS3B at 0.53 with a 10 dB dash, second to W6WX by 3 %). Only one
 * beacon is due, so a near tie with a strong dash where it's due is enough. */
#define CLOSE_2ND 0.94f   /* of the best callsign's score */
#define DASH_STRONG 7.0f  /* dB */
/* A callsign too faded for the limits above still counts with a strong first
 * dash that is also the right shape: quiet, 0.8 s on, quiet again, when it's
 * due. Either the callsign is about the best fit, or it's the best and the
 * dash is stronger still. Tried on 765 recordings: 6 more heard, none lost; with
 * CALL_LATE below, 24000 slots of other stations' Morse and tones gave 55
 * false ones instead of 111, and 6000 of noise none. */
#define MATCH_FADED 0.32f /* best, or a close second */
#define SHAPE_FADED 0.60f
#define MATCH_FAINT 0.26f /* best */
#define SHAPE_FAINT 0.65f
#define DASH_FAINT 8.0f   /* dB */
/* Someone else's steady Morse at about the same speed can fit a callsign by
 * chance, but at any time: the real ones all started 0.05 - 0.20 s into the
 * slot (333 of them). Later than this, only a clear one counts (the clock
 * here may be a little slow). */
#define CALL_LATE 0.30f   /* s */
#define MATCH_CLEAR 0.60f

static int call_units(const char *c, uint8_t *u, int max)   /* keying, one entry per dot length; returns the count */
{
    int n = 0;
    for (; *c; ++c) {
        for (const char *e = cw_morse(*c); *e; ++e) {
            for (int i = *e == '-' ? 3 : 1; i > 0 && n < max; --i) u[n++] = 1;
            if (n < max) u[n++] = 0;
        }
        for (int i = 0; i < 2 && n < max; ++i) u[n++] = 0;
    }
    while (n && !u[n - 1]) --n;
    return n;
}

float bcn_dash_start(int beacon)
{
    const bcn_station_t *b = bcn_station(beacon);
    uint8_t u[128];
    return b ? (float)(CALL_T0 + call_units(b->call, u, 128) * 1.2 / CALL_WPM + DASH_AFTER) : 0;
}

/* best correlation of the (log) envelope with a callsign's keying, over
 * small differences in speed and start; *score also favours longer calls.
 * *t0, *t1: where it starts and ends there (s) */
static float call_fit(const float *le, int ne, const char *call, float *score, float *t0, float *t1)
{
    uint8_t u[128];
    int nu = call_units(call, u, 128);
    float best = -1;
    *score = -99;
    for (double wpm = 21; wpm < 23.1; wpm += 0.5) {
        double ul = 1.2 / wpm * ER;
        int nk = (int)(nu * ul), nt = nk + ER / 5;          /* and 0.2 s of quiet after it */
        double st = 0;
        for (int i = 0; i < nk; ++i) st += u[(int)(i / ul)];
        double vt = st - st * st / nt;
        for (int o = 0; o < ER * 6 / 10 && o + nt <= ne; o += 2) {
            double sx = 0, sxx = 0, sxt = 0;
            for (int i = 0; i < nt; ++i) {
                double x = le[o + i];
                sx += x;
                sxx += x * x;
                if (i < nk && u[(int)(i / ul)]) sxt += x;
            }
            double vx = sxx - sx * sx / nt;
            if (vx <= 0 || vt <= 0) continue;
            float q = (float)((sxt - sx * st / nt) / sqrt(vx * vt));
            if (q * sqrtf((float)nt) > *score) {
                *score = q * sqrtf((float)nt);
                best = q;
                *t0 = (float)o / ER + 0.02f;               /* the middle of the 40 ms window */
                *t1 = *t0 + (float)(nu * 1.2 / wpm);
            }
        }
    }
    return best;
}

const char *bcn_verdict_name(bcn_verdict_t v)
{
    return v == BCN_V_BEACON ? "beacon" : v == BCN_V_PARTIAL ? "partial" : v == BCN_V_FALSE ? "false" : "none";
}

/* the tone's power ER times a second (40 ms Hann, ~37 Hz wide) and its log */
static int slot_env(const int16_t *pcm, int n, int rate, float pitch, float *e, float *le)
{
    int D = rate / ER, L = rate / 25, ne = (n - L) / D + 1;
    float *w = malloc(sizeof(float) * L), *xi = malloc(sizeof(float) * n), *xq = malloc(sizeof(float) * n);
    if (!w || !xi || !xq) { free(w); free(xi); free(xq); return 0; }
    double ph = 2 * M_PI * pitch / rate;
    for (int i = 0; i < n; ++i) { xi[i] = (float)(pcm[i] * cos(ph * i)); xq[i] = (float)(pcm[i] * sin(ph * i)); }
    for (int i = 0; i < L; ++i) w[i] = 0.5f - 0.5f * cosf(2 * (float)M_PI * (i + 0.5f) / L);
    for (int m = 0; m < ne; ++m) {
        float I = 0, Q = 0;
        for (int i = 0; i < L; ++i) { I += w[i] * xi[m * D + i]; Q += w[i] * xq[m * D + i]; }
        e[m] = I * I + Q * Q;
        le[m] = log10f(e[m] + 1);
    }
    free(w); free(xi); free(xq);
    return ne;
}

/* mean of the envelope between two times (s) */
static double env_mean(const float *e, int ne, double t0, double t1)
{
    int m0 = (int)lround((t0 - 0.02) * ER), m1 = (int)lround((t1 - 0.02) * ER);
    double s = 0;
    if (m0 < 0) m0 = 0;
    if (m1 > ne) m1 = ne;
    for (int m = m0; m < m1; ++m) s += e[m];
    return m1 > m0 ? s / (m1 - m0) : 0;
}

/* how closely the (linear) envelope follows 0.3 s of quiet, a dash and 0.15 s
 * of quiet, the dash starting within 0.1 s of t (s): correlation, -1..1 */
static float dash_shape(const float *e, int ne, double t)
{
    const int n0 = (int)(0.30 * ER), n1 = (int)lround(DASH_LEN * ER), n = n0 + n1 + (int)(0.15 * ER);
    float best = -1;
    for (int k = -4; k <= 4; ++k) {
        int a = (int)lround((t + 0.025 * k - 0.30 - 0.02) * ER);
        if (a < 0 || a + n > ne) continue;
        double sx = 0, sxx = 0, sxt = 0;
        for (int i = 0; i < n; ++i) {
            double x = log10(e[a + i] + 1);
            sx += x;
            sxx += x * x;
            if (i >= n0 && i < n0 + n1) sxt += x;
        }
        double vx = sxx - sx * sx / n, vt = n1 - (double)n1 * n1 / n;
        if (vx <= 0) continue;
        float q = (float)((sxt - sx * n1 / n) / sqrt(vx * vt));
        if (q > best) best = q;
    }
    return best;
}

bcn_verdict_t bcn_classify(const int16_t *pcm, int n, int rate, int beacon, float min_snr_db, bcn_result_t *r)
{
    float tone_at = r->call_end, tone_db = r->snr[0];
    r->tones = r->dashes;
    r->dashes = 0;
    memset(r->snr, 0, sizeof r->snr);
    r->verdict = r->tones ? BCN_V_FALSE : BCN_V_NONE;
    r->call_match = r->dash_db = r->call_t0 = 0;
    r->call_rank = 0;
    int D = rate / ER, L = rate / 25, ne = D > 0 && n > L ? (n - L) / D + 1 : 0;
    if (beacon < 0 || beacon >= BCN_COUNT || ne < 9 * ER) return r->verdict;
    float *e = malloc(sizeof(float) * ne), *le = malloc(sizeof(float) * ne);
    float *e2 = malloc(sizeof(float) * ne), *le2 = malloc(sizeof(float) * ne);
    if (!e || !le || !e2 || !le2 || !slot_env(pcm, n, rate, r->pitch, e, le)) { free(e); free(le); free(e2); free(le2); return r->verdict; }

    /* The callsign: how well it fits, and whether another one fits better.
     * bcn_detect's pitch is a 23 Hz bin, and a weak beacon's can be the next
     * one over (ZS6DN at 622 Hz, taken for 609: match 0.21 instead of 0.47),
     * so a little to either side is tried too and the best fit kept. The
     * others get the same chance: off its tone a callsign is blurred, and
     * can pass for another. That's slow, so only if there's a trace. */
    float own, c0 = 0, c1 = 0, p0 = r->pitch, top[BCN_COUNT], x0, x1, s2;
    r->call_match = call_fit(le, ne, k_bcn[beacon].call, &own, &c0, &c1);
    for (int i = 0; i < BCN_COUNT; ++i) call_fit(le, ne, k_bcn[i].call, &top[i], &x0, &x1);
    for (int i = -3; i <= 3; ++i) {
        if (!i || !slot_env(pcm, n, rate, p0 + 8 * i, e2, le2)) continue;
        float q = call_fit(le2, ne, k_bcn[beacon].call, &s2, &x0, &x1);
        if (q < MATCH_TRACE || q <= r->call_match) continue;
        float *t = e;
        e = e2; e2 = t;
        r->call_match = q;
        r->pitch = p0 + 8 * i;
        own = s2;
        c0 = x0;
        c1 = x1;
    }
    if (r->call_match >= MATCH_TRACE)
        for (int i = -3; i <= 3; ++i) {
            if (!i || !slot_env(pcm, n, rate, p0 + 8 * i, e2, le2)) continue;
            for (int j = 0; j < BCN_COUNT; ++j) {
                call_fit(le2, ne, k_bcn[j].call, &s2, &x0, &x1);
                if (s2 > top[j]) top[j] = s2;
            }
        }
    r->call_rank = 1;
    float best_other = 0;
    for (int j = 0; j < BCN_COUNT; ++j) {
        if (j == beacon) continue;
        if (top[j] > own) ++r->call_rank;
        if (top[j] > best_other) best_other = top[j];
    }
    free(le); free(e2); free(le2);
    r->call_t0 = c0;

    /* where the first dash is due: after the callsign as found, or by the
     * clock when that's no guide; a little either way for the strongest spot */
    float due = bcn_dash_start(beacon);
    int fits = r->call_rank == 1 && r->call_match >= MATCH_SURE;
    double t1 = fits ? c1 + DASH_AFTER : due, best = -1, at = t1, reach = fits ? 0.051 : 0.151;
    for (double sh = -reach; sh <= reach; sh += 0.05) {
        double v = env_mean(e, ne, t1 + sh + 0.06, t1 + sh + DASH_LEN - 0.06);
        if (v > best) { best = v; at = t1 + sh; }
    }
    /* the noise: the quiet end of the slot after the last dash, or the
     * slot's middle quarter-second window when that's lower */
    float wm[64];
    int nw = 0, wl = ER / 4;
    for (int m = 0; m + wl <= ne && nw < 64; m += wl) wm[nw++] = (float)env_mean(e, ne, m / (double)ER + 0.02, (m + wl) / (double)ER + 0.02);
    qsort(wm, nw, sizeof(float), cmpf);
    double nz = wm[nw / 2], tail = env_mean(e, ne, at + 3 * DASH_STEP + DASH_LEN + 0.1, 10.15);
    if (tail > 0 && tail < nz) nz = tail;
    if (nz <= 0) nz = 1e-9;
    r->dash_db = (float)(10 * log10(best / nz + 1e-9));

    int exact = 0, read = r->cw[0] ? bcn_match(r->cw, &exact) : -1;
    int dash = r->dash_db >= DASH_CLEAR;
    int tie = r->call_match >= MATCH_SURE && own >= CLOSE_2ND * best_other && r->dash_db >= DASH_STRONG;
    int faded = 0;
    if (r->dash_db >= DASH_STRONG && r->call_match >= MATCH_FAINT) {
        float shape = dash_shape(e, ne, t1);
        faded = (r->call_match >= MATCH_FADED && own >= CLOSE_2ND * best_other && shape >= SHAPE_FADED) ||
                (r->call_rank == 1 && r->dash_db >= DASH_FAINT && shape >= SHAPE_FAINT);
    }
    int timed = r->call_t0 <= CALL_LATE || r->call_match >= MATCH_CLEAR;
    if (read == beacon || (timed && (fits || tie || faded || (r->call_rank == 1 && r->call_match >= MATCH_DASH && dash)))) {
        r->verdict = BCN_V_BEACON;
        float on = powf(10, min_snr_db / 10);
        for (int k = 0; k < 4; ++k) {                       /* power only goes down: stop at the first miss */
            double v = env_mean(e, ne, at + k * DASH_STEP + 0.06, at + k * DASH_STEP + DASH_LEN - 0.06) / nz - 1;
            if (v < on) break;
            r->snr[r->dashes++] = (float)(10 * log10(v));
        }
        if (!r->dashes) {                                   /* the dash faded: the callsign was at 100 W too */
            uint8_t u[128];
            int nu = call_units(k_bcn[beacon].call, u, 128), c = 0, g = 0;
            double ul = (c1 - c0) / nu, s = 0, q = 0;
            for (int i = 0; i < nu; ++i) {
                double v = env_mean(e, ne, c0 + i * ul, c0 + (i + 1) * ul);
                if (u[i]) { s += v; ++c; }
                else if (!u[i - 1] && !u[i + 1]) { q += v; ++g; }   /* the middle of the gap between two letters */
            }
            if (g && q / g < nz) nz = q / g;                /* someone else on the air later in the slot isn't the noise */
            double v = s / c / nz - 1;
            r->snr[0] = (float)(10 * log10(v > 1 ? v : 1));
            r->dashes = 1;
        }
        r->call_end = (float)at;
        if (!exact) {                                       /* bcn_detect read it only if it saw dashes, up to where it saw them */
            char cw[16];
            int cn = (int)((at - 0.05) * rate), ex2 = 0;
            cw_decode(pcm, cn < n ? cn : n, rate, r->pitch, 22, cw, sizeof cw);
            if (cw[0] && (!r->cw[0] || (bcn_match(cw, &ex2) == beacon && ex2))) memcpy(r->cw, cw, sizeof cw);
        }
    } else if (r->tones) {                                  /* strong enough to read, but no callsign: someone else */
        r->verdict = fabsf(tone_at - due) <= 0.35f && (tone_db < 15 || r->call_match >= MATCH_TRACE) ? BCN_V_PARTIAL : BCN_V_FALSE;
    } else if (r->dash_db >= 3 || (r->call_rank == 1 && r->call_match >= MATCH_TRACE)) r->verdict = BCN_V_PARTIAL;
    free(e);
    return r->verdict;
}
