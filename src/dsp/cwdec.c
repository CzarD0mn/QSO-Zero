#include "cwdec.h"
#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

static const struct { char c; const char *m; } k_morse[] = {
    {'A', ".-"}, {'B', "-..."}, {'C', "-.-."}, {'D', "-.."}, {'E', "."}, {'F', "..-."}, {'G', "--."}, {'H', "...."},
    {'I', ".."}, {'J', ".---"}, {'K', "-.-"}, {'L', ".-.."}, {'M', "--"}, {'N', "-."}, {'O', "---"}, {'P', ".--."},
    {'Q', "--.-"}, {'R', ".-."}, {'S', "..."}, {'T', "-"}, {'U', "..-"}, {'V', "...-"}, {'W', ".--"}, {'X', "-..-"},
    {'Y', "-.--"}, {'Z', "--.."}, {'0', "-----"}, {'1', ".----"}, {'2', "..---"}, {'3', "...--"}, {'4', "....-"},
    {'5', "....."}, {'6', "-...."}, {'7', "--..."}, {'8', "---.."}, {'9', "----."}, {'/', "-..-."}, {'?', "..--.."},
    {'.', ".-.-.-"}, {',', "--..--"}, {'=', "-...-"},
};

const char *cw_morse(char c)
{
    c = (char)toupper((unsigned char)c);
    for (size_t i = 0; i < sizeof k_morse / sizeof *k_morse; ++i) if (k_morse[i].c == c) return k_morse[i].m;
    return "";
}

char cw_char(const char *m)
{
    for (size_t i = 0; i < sizeof k_morse / sizeof *k_morse; ++i) if (!strcmp(k_morse[i].m, m)) return k_morse[i].c;
    return 0;
}

static int cmpf(const void *x, const void *y) { float d = *(const float *)x - *(const float *)y; return (d > 0) - (d < 0); }

#define STEP_S 0.002     /* envelope every 2 ms */
#define SMOOTH_S 0.020   /* 20 ms smoothing: ~50 Hz wide, still well under a dot at 40 wpm (30 ms) */

int cw_decode(const int16_t *pcm, int n, int rate, float pitch_hz, float wpm, char *out, int outsz)
{
    if (outsz > 0) out[0] = 0;
    int L = (int)lround(rate * SMOOTH_S), D = (int)lround(rate * STEP_S);
    if (n < L * 4 || D < 1 || outsz < 2) return 0;
    int ne = (n - L) / D + 1;
    float *env = malloc(sizeof(float) * ne), *sorted = malloc(sizeof(float) * ne);
    double *ci = malloc(sizeof(double) * (n + 1)), *cq = malloc(sizeof(double) * (n + 1));
    if (!env || !sorted || !ci || !cq) { free(env); free(sorted); free(ci); free(cq); return 0; }
    /* mix the tone down to 0 Hz; running sums give the 20 ms average cheaply */
    double w = 2 * M_PI * pitch_hz / rate, si = 0, sq = 0;
    ci[0] = cq[0] = 0;
    for (int i = 0; i < n; ++i) {
        si += pcm[i] * cos(w * i);
        sq -= pcm[i] * sin(w * i);
        ci[i + 1] = si;
        cq[i + 1] = sq;
    }
    for (int m = 0; m < ne; ++m) {
        int a = m * D;
        double I = ci[a + L] - ci[a], Q = cq[a + L] - cq[a];
        env[m] = (float)(I * I + Q * Q);
    }
    free(ci);
    free(cq);
    /* levels: noise from the quiet part, signal from the loud part */
    memcpy(sorted, env, sizeof(float) * ne);
    qsort(sorted, ne, sizeof(float), cmpf);
    /* noise alone is exponential: its 20th percentile is 0.223 x its mean */
    float noise = sorted[ne / 5] / 0.223f, sig = sorted[ne * 97 / 100];
    free(sorted);
    if (noise <= 0) noise = 1e-9f;
    if (sig < noise * 8) { free(env); return 0; }           /* under ~9 dB: not readable (noise alone peaks ~3.5x) */
    float on = sqrtf(noise * sig), off = on / 2;            /* half way in dB, 3 dB hysteresis */
    /* runs of key down / key up, in steps */
    int *run = malloc(sizeof(int) * (ne + 1)), nr = 0, state = 0, len = 0;
    if (!run) { free(env); return 0; }
    int started = 0;
    for (int m = 0; m < ne; ++m) {
        int hi = state ? env[m] >= off : env[m] >= on;
        if (!started) { if (!hi) continue; started = 1; state = 1; len = 0; }
        if (hi == state) { ++len; continue; }
        run[nr++] = len;                                    /* even index = mark, odd = space */
        state = hi;
        len = 1;
    }
    if (started && state) run[nr++] = len;                  /* ends keyed: keep the last mark */
    free(env);
    /* glitches under 10 ms: fold into the runs around them */
    int g = (int)lround(0.010 / STEP_S);
    for (int i = 1; i + 1 < nr; ++i)
        if (run[i] < g) { run[i - 1] += run[i] + run[i + 1]; memmove(&run[i], &run[i + 2], sizeof(int) * (nr - i - 2)); nr -= 2; --i; }
    /* the smoothing lengthens marks and shortens spaces by about its length */
    float sm = (float)(SMOOTH_S / STEP_S);
    float unit;
    if (wpm > 0) unit = (float)(1.2 / wpm / STEP_S);
    else {                                                  /* two groups of mark lengths: dots and dashes */
        float lo = 1e9f, hi = 0;
        for (int i = 0; i < nr; i += 2) { float d = run[i] - sm; if (d < lo) lo = d; if (d > hi) hi = d; }
        if (lo < 1) lo = 1;
        for (int it = 0; it < 8; ++it) {
            double s0 = 0, s1 = 0;
            int c0 = 0, c1 = 0;
            for (int i = 0; i < nr; i += 2) {
                float d = run[i] - sm;
                if (fabsf(d - lo) <= fabsf(d - hi)) { s0 += d; ++c0; } else { s1 += d; ++c1; }
            }
            if (c0) lo = (float)(s0 / c0);
            if (c1) hi = (float)(s1 / c1);
        }
        unit = hi > lo * 2 ? (lo + hi / 3) / 2 : lo;        /* only one length: take it as dots */
        if (unit < 1) unit = 1;
    }
    /* a "mark" well under a dot is a noise spike: fold it into the gap */
    for (int i = 0; i < nr; i += 2) {
        if (run[i] - sm >= 0.5f * unit) continue;
        if (i == 0) { int k = nr > 1 ? 2 : 1; memmove(run, run + k, sizeof(int) * (nr - k)); nr -= k; }
        else if (i + 1 >= nr) nr -= 2;                      /* the last one: drop it and the gap before */
        else { run[i - 1] += run[i] + run[i + 1]; memmove(&run[i], &run[i + 2], sizeof(int) * (nr - i - 2)); nr -= 2; }
        i -= 2;
    }
    int o = 0;
    char sym[12];
    int ns = 0;
    #define FLUSH() do { if (ns) { sym[ns] = 0; char c = cw_char(sym); if (o < outsz - 1) out[o++] = c ? c : '*'; ns = 0; } } while (0)
    for (int i = 0; i < nr; ++i) {
        float d = i % 2 == 0 ? run[i] - sm : run[i] + sm;
        if (i % 2 == 0) { if (ns < 10) sym[ns++] = d < 2 * unit ? '.' : '-'; }
        else if (d >= 5 * unit) { FLUSH(); if (o && out[o - 1] != ' ' && o < outsz - 1) out[o++] = ' '; }
        else if (d >= 2 * unit) FLUSH();
    }
    FLUSH();
    while (o && out[o - 1] == ' ') --o;
    out[o] = 0;
    free(run);
    return o;
}
