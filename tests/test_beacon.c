/* NCDXF / IARU beacons: the schedule and the power-step dash detector.
 *  1. who sends when: 4U1UN on 14.100 at 00:00:00, one band up each 10 s
 *  2. synthetic slots, timed as on the air: callsign at 22.25 wpm + four
 *     0.8 s dashes 1 s apart, 10 dB down each,
 *     in white noise; the dash count follows the signal strength, the
 *     callsign's long letters are not taken for dashes, a carrier is not a
 *     beacon, and an off-pitch tone is still found
 *  6. sorting the slots for the recordings: beacon, partial, false, none */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "dsp/beacon.h"
#include "dsp/cwdec.h"

static int fails;
#define CHECK(c, ...) do { if (c) printf("  ok    " __VA_ARGS__); else { printf("  FAIL  " __VA_ARGS__); ++fails; } printf("\n"); } while (0)

#define RATE 12000
#define SLOT_N (int)(10.3 * RATE)

static double gauss(void)
{
    double u = (rand() + 1.0) / (RAND_MAX + 2.0), v = (rand() + 1.0) / (RAND_MAX + 2.0);
    return sqrt(-2 * log(u)) * cos(2 * M_PI * v);
}

static const char *morse(char ch)
{
    static const char *L[26] = {".-", "-...", "-.-.", "-..", ".", "..-.", "--.", "....", "..", ".---", "-.-", ".-..", "--",
                                "-.", "---", ".--.", "--.-", ".-.", "...", "-", "..-", "...-", ".--", "-..-", "-.--", "--.."};
    static const char *D[10] = {"-----", ".----", "..---", "...--", "....-", ".....", "-....", "--...", "---..", "----."};
    if (ch >= 'A' && ch <= 'Z') return L[ch - 'A'];
    if (ch >= '0' && ch <= '9') return D[ch - '0'];
    return "";
}

/* One beacon slot: callsign, then four 0.8 s dashes 1 s apart (as measured on the air). snr0 is the
 * first dash's SNR in a 23.4 Hz bin (512-point Hann frame) over the noise;
 * each following dash is 10 dB down. carrier: a steady tone instead. */
static void slot(int16_t *out, const char *call, double snr0_db, double pitch, double noise, int carrier)
{
    double *env = calloc(SLOT_N, sizeof(double));
    double unit = 1.2 / 22.25, t = 0.08;
    #define KEY(t0, t1, a) for (int i = (int)((t0) * RATE); i < (int)((t1) * RATE) && i < SLOT_N; ++i) env[i] = (a)
    if (carrier) { KEY(0, 10.3, 1.0); }
    else {
        for (const char *c = call; *c; ++c) {
            for (const char *e = morse(*c); *e; ++e) {
                double d = *e == '-' ? 3 * unit : unit;
                KEY(t, t + d, 1.0);
                t += d + unit;
            }
            t += 2 * unit;
        }
        t += 0.38 - 3 * unit;                          /* the loop left 3 units after the last letter */
        for (int k = 0; k < 4; ++k) { KEY(t, t + 0.8, pow(10, -k / 2.0)); t += 1.0; }
    }
    /* bin SNR = A^2 N / (6 sigma^2) for a Hann window, N = 512 */
    double A = noise * sqrt(6 * pow(10, snr0_db / 10) / 512);
    for (int i = 0; i < SLOT_N; ++i) {
        double v = A * env[i] * sin(2 * M_PI * pitch * i / RATE) + noise * gauss();
        out[i] = (int16_t)fmax(-32767, fmin(32767, v));
    }
    free(env);
}

/* A narrow CW filter, as in the radio: two band-pass sections at fc
 * (Q 2.5 each: about 200 Hz wide, 0 dB in the middle). */
static void cw_filter(int16_t *x, int n, double fc)
{
    double w0 = 2 * M_PI * fc / RATE, al = sin(w0) / (2 * 2.5), a0 = 1 + al;
    double b0 = al / a0, b2 = -al / a0, a1 = -2 * cos(w0) / a0, a2 = (1 - al) / a0;
    for (int pass = 0; pass < 2; ++pass) {
        double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
        for (int i = 0; i < n; ++i) {
            double y = b0 * x[i] + b2 * x2 - a1 * y1 - a2 * y2;
            x2 = x1; x1 = x[i]; y2 = y1; y1 = y;
            x[i] = (int16_t)fmax(-32767, fmin(32767, y));
        }
    }
}

int main(void)
{
    printf("[1] schedule\n");
    double t0 = 1764979200.0;                         /* 2025-12-06 00:00:00 UTC */
    CHECK(bcn_slot(t0) == 0 && !strcmp(bcn_station(bcn_on_air(0, t0))->call, "4U1UN"), "00:00:00 4U1UN on 14.100");
    CHECK(!strcmp(bcn_station(bcn_on_air(1, t0 + 10))->call, "4U1UN"), "00:00:10 4U1UN moves up to 18.110");
    CHECK(!strcmp(bcn_station(bcn_on_air(0, t0 + 10))->call, "VE8AT"), "00:00:10 VE8AT on 14.100");
    CHECK(!strcmp(bcn_station(bcn_on_air(4, t0 + 40))->call, "4U1UN"), "00:00:40 4U1UN on 28.200");
    CHECK(!strcmp(bcn_station(bcn_on_air(0, t0 + 179.9))->call, "YV5B"), "00:02:59 YV5B on 14.100 (last of 18)");
    CHECK(!strcmp(bcn_station(bcn_on_air(0, t0 + 180))->call, "4U1UN"), "00:03:00 the cycle starts again");
    CHECK(!strcmp(bcn_station(bcn_on_air(2, t0 + 3600 + 25))->call, "4U1UN") && bcn_freq(2) == 21150000, "01:00:25 4U1UN on 21.150");
    CHECK(!strcmp(bcn_station(bcn_on_air(0, t0 + 130))->call, "OH2B"), "00:02:10 OH2B on 14.100");
    CHECK(bcn_find("CS3B") == 14 && bcn_find("K1ABC") == -1, "callsign lookup");

    printf("[2] power-step dashes in noise\n");
    int16_t *pcm = malloc(sizeof(int16_t) * SLOT_N);
    bcn_result_t r;
    struct { const char *call; double snr; int want; const char *what; } cs[] = {
        {"4U1UN", 37, 4, "strong: all four dashes (37/27/17/7 dB)"},
        {"OH2B", 27, 3, "27/17/7/-3 dB: 100 W, 10 W, 1 W"},
        {"JA2IGY", 18, 2, "18/8/-2/-12 dB: 100 W, 10 W"},
        {"VK6RBP", 9, 1, "9/-1/-11/-21 dB: 100 W only"},
        {"ZL6B", -10, 0, "-10 dB: nothing"},
    };
    srand(11);
    for (size_t i = 0; i < sizeof cs / sizeof *cs; ++i) {
        slot(pcm, cs[i].call, cs[i].snr, 700, 1500, 0);
        bcn_detect(pcm, SLOT_N, RATE, 700, 3, &r);                /* as the app does it: the tone, then is it the beacon */
        bcn_classify(pcm, SLOT_N, RATE, bcn_find(cs[i].call), 3, &r);
        int d = r.dashes;
        CHECK(d == cs[i].want, "%-6s %-40s -> %d dash%s, SNR %+.0f %+.0f %+.0f %+.0f", cs[i].call, cs[i].what, d, d == 1 ? "" : "es",
              r.snr[0], r.snr[1], r.snr[2], r.snr[3]);
    }
    slot(pcm, "OH2B", 27, 700, 1500, 0);
    bcn_detect(pcm, SLOT_N, RATE, 700, 3, &r);
    CHECK(fabsf(r.snr[0] - 27) < 3 && fabsf(r.snr[1] - 17) < 3 && fabsf(r.snr[2] - 7) < 3, "SNR per dash about right: %+.1f %+.1f %+.1f",
          r.snr[0], r.snr[1], r.snr[2]);

    printf("[3] what isn't a beacon\n");
    {
        int ok = 1;
        for (int k = 0; k < 10; ++k) {
            slot(pcm, "4U1UN", -60, 700, 1500, 0);
            ok &= bcn_detect(pcm, SLOT_N, RATE, 700, 3, &r) == 0;
        }
        CHECK(ok, "noise only (10 slots): no dashes");
    }
    slot(pcm, "4U1UN", 30, 700, 1500, 1);
    CHECK(bcn_detect(pcm, SLOT_N, RATE, 700, 3, &r) == 0, "a steady carrier at the pitch: not a beacon");
    {   /* callsigns with long letters (the 1 in 4U1UN is .---- , 0.93 s; J .---,
         * O ---, 9 ----.): only the dashes after them are counted */
        const char *calls[] = {"4U1UN", "JA2IGY", "VK6RBP", "RR9O", "4S7B", "YV5B"};
        int ok = 1;
        for (int k = 0; k < 6; ++k) {
            slot(pcm, calls[k], 37, 700, 1500, 0);
            int d4 = bcn_detect(pcm, SLOT_N, RATE, 700, 3, &r);
            slot(pcm, calls[k], 27, 700, 1500, 0);
            int d3 = bcn_detect(pcm, SLOT_N, RATE, 700, 3, &r);
            if (d4 != 4 || d3 != 3) { ok = 0; printf("        %s: %d at 37 dB, %d at 27 dB\n", calls[k], d4, d3); }
        }
        CHECK(ok, "6 callsigns with long letters: 4 dashes at 37 dB, 3 at 27 dB, never more");
    }

    printf("[4] tuning a little off\n");
    slot(pcm, "CS3B", 27, 735, 1500, 0);
    int d = bcn_detect(pcm, SLOT_N, RATE, 700, 3, &r);
    CHECK(d == 3 && fabsf(r.pitch - 735) < 15, "tone at 735 Hz, listening at 700: %d dashes, found at %.0f Hz", d, r.pitch);
    free(pcm);

    printf("[5] CW decoder\n");
    {
        /* plain text at a few speeds, speed known and worked out */
        const char *txt = "CQ TEST DE K1ABC K";
        struct { double wpm, snr; int auto_speed; } sp[] = {{22, 20, 0}, {15, 20, 1}, {22, 20, 1}, {30, 20, 1}, {22, 18, 0}};
        for (size_t c = 0; c < sizeof sp / sizeof *sp; ++c) {
            int n = 14 * RATE;
            double *env = calloc(n, sizeof(double));
            double unit = 1.2 / sp[c].wpm, t = 0.3;
            for (const char *ch = txt; *ch; ++ch) {
                if (*ch == ' ') { t += 4 * unit; continue; }           /* 7 units with the 3 after the letter */
                for (const char *e = cw_morse(*ch); *e; ++e) {
                    double d = *e == '-' ? 3 * unit : unit;
                    for (int i = (int)(t * RATE); i < (int)((t + d) * RATE) && i < n; ++i) env[i] = 1;
                    t += d + unit;
                }
                t += 2 * unit;
            }
            double A = 1500 * sqrt(6 * pow(10, sp[c].snr / 10) / 512);
            int16_t *q = malloc(sizeof(int16_t) * n);
            for (int i = 0; i < n; ++i) q[i] = (int16_t)fmax(-32767, fmin(32767, A * env[i] * sin(2 * M_PI * 650 * i / RATE) + 1500 * gauss()));
            char out[64];
            cw_decode(q, n, RATE, 650, sp[c].auto_speed ? 0 : (float)sp[c].wpm, out, sizeof out);
            CHECK(!strcmp(out, txt), "%2.0f wpm %s, %2.0f dB: \"%s\"", sp[c].wpm, sp[c].auto_speed ? "(speed worked out)" : "(speed given)  ", sp[c].snr, out);
            free(env); free(q);
        }
        int16_t *z = calloc(RATE * 5, sizeof(int16_t));
        for (int i = 0; i < RATE * 5; ++i) z[i] = (int16_t)(1500 * gauss());
        char out[64];
        CHECK(cw_decode(z, RATE * 5, RATE, 650, 22, out, sizeof out) == 0, "noise only: nothing (\"%s\")", out);
        free(z);
    }
    {
        /* the beacon's callsign, read from the slot */
        const char *calls[] = {"4U1UN", "VE8AT", "W6WX", "KH6RS", "ZL6B", "VK6RBP", "JA2IGY", "RR9O", "VR2B", "4S7B",
                               "ZS6DN", "5Z4B", "4X6TU", "OH2B", "CS3B", "LU4AA", "OA4B", "YV5B"};
        int16_t *q = malloc(sizeof(int16_t) * SLOT_N);
        int good = 0, matched = 0;
        for (int k = 0; k < 18; ++k) {
            slot(q, calls[k], 24, 700, 1500, 0);
            bcn_detect(q, SLOT_N, RATE, 700, 3, &r);
            int ex;
            good += !strcmp(r.cw, calls[k]);
            matched += bcn_match(r.cw, &ex) == k;
            if (strcmp(r.cw, calls[k])) printf("        %s read as \"%s\"\n", calls[k], r.cw);
        }
        CHECK(good == 18 && matched == 18, "all 18 beacon calls read from their slots at 24 dB (%d exact, %d matched)", good, matched);
        int ex = 0;
        CHECK(bcn_match("OH2B", &ex) == 13 && ex, "OH2B -> OH2B, exact");
        CHECK(bcn_match("4X6TV", &ex) == 12 && !ex, "4X6TV (one letter off) -> 4X6TU");
        CHECK(bcn_match("K1ABC", &ex) == -1 && bcn_match("EE", &ex) == -1, "K1ABC, EE -> no beacon");
        /* radio in CW mode: narrow filter, tone at the radio's pitch */
        slot(q, "CS3B", 27, 620, 1500, 0);
        int d = bcn_detect_ex(q, SLOT_N, RATE, 700, 150, 3, &r);
        CHECK(d == 3 && fabsf(r.pitch - 620) < 15 && !strcmp(r.cw, "CS3B"), "CW mode, tone at 620 Hz (pitch set 700): %d dashes at %.0f Hz, \"%s\"", d, r.pitch, r.cw);
        /* the radio's narrow CW filter shapes the noise: loudest in the middle,
         * 10-15 dB down 200 Hz away (as recorded on an X6200). Noise alone in
         * it is not a beacon (it was: "4 dashes at +13 dB" on every band), and
         * a beacon in it still counts right. */
        {
            int fp = 0;
            for (int k = 0; k < 20; ++k) {
                slot(q, "4U1UN", -60, 600, 1500, 0);
                cw_filter(q, SLOT_N, 600);
                fp += bcn_detect_ex(q, SLOT_N, RATE, 600, 150, 3, &r) != 0;
            }
            CHECK(fp == 0, "noise through a narrow CW filter (20 slots): no dashes (%d slots with)", fp);
            int good = 0;
            for (int k = 0; k < 10; ++k) {
                slot(q, "OH2B", 27, 600, 1500, 0);
                cw_filter(q, SLOT_N, 600);
                good += bcn_detect_ex(q, SLOT_N, RATE, 600, 150, 3, &r) == 3;
            }
            CHECK(good >= 9, "27 dB beacon through the CW filter: 3 dashes (%d of 10)", good);
        }
        free(q);
    }

    printf("[6] beacon, partial or false\n");
    {
        int16_t *q = malloc(sizeof(int16_t) * SLOT_N);
        int good = 0, none = 0, wrong = 0, faded = 0;
        CHECK(fabsf(bcn_dash_start(bcn_find("CS3B")) - 3.0f) < 0.06f, "CS3B's first dash due at %.2f s (3.0 on the air)", bcn_dash_start(14));
        for (int k = 0; k < BCN_COUNT; ++k) {
            slot(q, bcn_station(k)->call, 15, 600, 1500, 0);
            cw_filter(q, SLOT_N, 600);
            bcn_detect_ex(q, SLOT_N, RATE, 600, 150, 3, &r);
            if (bcn_classify(q, SLOT_N, RATE, k, 3, &r) == BCN_V_BEACON) ++good;
            else printf("        %s: %s, match %.2f #%d\n", bcn_station(k)->call, bcn_verdict_name(r.verdict), r.call_match, r.call_rank);
            r.cw[0] = 0;                                                  /* a different one was due, call not read */
            wrong += bcn_classify(q, SLOT_N, RATE, (k + 5) % BCN_COUNT, 3, &r) == BCN_V_BEACON;
        }
        CHECK(good == BCN_COUNT, "all 18 beacons at 15 dB: beacon (%d)", good);
        CHECK(wrong == 0, "none of them taken for another beacon (%d)", wrong);
        for (int k = 0; k < 90; ++k) {
            slot(q, "4U1UN", -60, 600, 1500, 0);
            cw_filter(q, SLOT_N, 600);
            bcn_detect_ex(q, SLOT_N, RATE, 600, 150, 3, &r);
            none += bcn_classify(q, SLOT_N, RATE, k % BCN_COUNT, 3, &r) == BCN_V_NONE;
        }
        CHECK(none >= 88, "noise only: none (%d of 90)", none);
        for (int k = 0; k < BCN_COUNT; ++k) {                             /* the callsign faded away, the dash a little short */
            slot(q, bcn_station(k)->call, -60, 600, 1500, 0);
            double t1 = bcn_dash_start(k), A = 1500 * sqrt(6 * pow(10, 0.8) / 512);
            for (int i = (int)(t1 * RATE); i < (int)((t1 + 0.6) * RATE); ++i) q[i] += (int16_t)(A * sin(2 * M_PI * 600 * i / RATE));
            cw_filter(q, SLOT_N, 600);
            bcn_detect_ex(q, SLOT_N, RATE, 600, 150, 3, &r);
            faded += bcn_classify(q, SLOT_N, RATE, k, 3, &r) == BCN_V_PARTIAL && r.dashes == 0;
        }
        CHECK(faded >= 16, "a short dash at 8 dB, no callsign: not heard, but kept as partial (%d of 18)", faded);
        {   /* a tone between or beside the detector's 23 Hz bins, and the detector a bin off */
            int ok = 0, n = 0;
            for (int k = 0; k < BCN_COUNT; ++k)
                for (int off = -22; off <= 22; off += 11, ++n) {
                    slot(q, bcn_station(k)->call, 12, 609 + off, 1500, 0);
                    cw_filter(q, SLOT_N, 600);
                    memset(&r, 0, sizeof r);
                    r.pitch = 609;
                    ok += bcn_classify(q, SLOT_N, RATE, k, 3, &r) == BCN_V_BEACON && fabsf(r.pitch - 609 - off) <= 24;
                }
            CHECK(ok >= n - 2, "12 dB, tone up to 22 Hz off the pitch given: heard (%d of %d)", ok, n);
        }
        {   /* the callsign is there but the dashes have faded: still heard, at 100 W */
            int hid = 0, ok = 0;
            for (int k = 0; k < BCN_COUNT; ++k) {
                slot(q, bcn_station(k)->call, 12, 600, 1500, 0);
                for (int i = (int)((bcn_dash_start(k) - 0.1) * RATE); i < SLOT_N; ++i) q[i] = (int16_t)(1500 * gauss());
                cw_filter(q, SLOT_N, 600);
                hid += bcn_detect_ex(q, SLOT_N, RATE, 600, 150, 3, &r) == 0;
                ok += bcn_classify(q, SLOT_N, RATE, k, 3, &r) == BCN_V_BEACON && r.dashes == 1 && fabsf(r.snr[0] - 12) < 4;
            }
            CHECK(ok >= 17, "callsign at 12 dB, dashes faded away (%d with no long tone): heard, 1 dash (%d of 18)", hid, ok);
            int cnt = 0;
            struct { double snr; int want; } lv[] = {{37, 4}, {27, 3}, {17, 2}, {9, 1}};
            for (int c = 0; c < 4; ++c)
                for (int k = 0; k < BCN_COUNT; ++k) {
                    slot(q, bcn_station(k)->call, lv[c].snr, 600, 800, 0);
                    cw_filter(q, SLOT_N, 600);
                    bcn_detect_ex(q, SLOT_N, RATE, 600, 150, 3, &r);
                    bcn_classify(q, SLOT_N, RATE, k, 3, &r);
                    if (r.dashes == lv[c].want) ++cnt;
                    else printf("        %s at %.0f dB: %d dashes, not %d (match %.2f #%d, %+.0f %+.0f %+.0f %+.0f)\n", bcn_station(k)->call, lv[c].snr,
                                r.dashes, lv[c].want, r.call_match, r.call_rank, r.snr[0], r.snr[1], r.snr[2], r.snr[3]);
                }
            CHECK(cnt >= 70, "all 18 at 37 / 27 / 17 / 9 dB: 4 / 3 / 2 / 1 dashes (%d of 72)", cnt);
        }
        {   /* a fade in the middle of the callsign, so another one fits a little better: a strong dash settles it */
            int second = 0, ok = 0, wrong2 = 0;
            for (int k = 0; k < BCN_COUNT; ++k)
                for (int c = 0; c < 8; ++c) {
                    slot(q, bcn_station(k)->call, 15, 600, 1500, 0);
                    for (int i = (int)((0.15 + 0.25 * c) * RATE), e = i + (int)(0.75 * RATE); i < e; ++i) q[i] = (int16_t)(1500 * gauss());
                    cw_filter(q, SLOT_N, 600);
                    bcn_detect_ex(q, SLOT_N, RATE, 600, 150, 3, &r);
                    r.cw[0] = 0;
                    bcn_result_t r2 = r;
                    bcn_classify(q, SLOT_N, RATE, k, 3, &r);
                    if (r.call_rank > 1 && r.call_match >= 0.42f) { ++second; ok += r.verdict == BCN_V_BEACON; }
                    wrong2 += bcn_classify(q, SLOT_N, RATE, (k + 5) % BCN_COUNT, 3, &r2) == BCN_V_BEACON;
                }
            printf("        second-best callsign in %d of 144 faded slots, %d of them heard by the dash; %d taken for another beacon\n", second, ok, wrong2);
            CHECK(second >= 3 && ok == second, "second-best by a little, strong dash when due: heard (%d of %d)", ok, second);
            /* the price: with a wrong clock (another beacon's slot) two much alike, 5Z4B and OA4B,
             * can be mixed up when part is missing. With the right clock only the one due is sending. */
            CHECK(wrong2 <= 4, "the clock a slot off and part of the callsign faded: rarely taken for the one due (%d of 144)", wrong2);
        }
        {   /* a callsign almost lost in the noise, with a strong dash of the right shape after it; then the dash alone */
            int faint = 0, ok = 0, alone = 0;
            for (int pass = 0; pass < 2; ++pass)
                for (int k = 0; k < BCN_COUNT * 4; ++k) {
                    int b = k % BCN_COUNT;
                    slot(q, bcn_station(b)->call, pass ? -60 : 1, 600, 1500, 0);
                    double t1 = bcn_dash_start(b), A = 1500 * (sqrt(6 * pow(10, 1.2) / 512) - (pass ? 0 : sqrt(6 * pow(10, 0.1) / 512)));
                    for (int i = (int)(t1 * RATE); i < (int)((t1 + 0.8) * RATE); ++i) q[i] += (int16_t)(A * sin(2 * M_PI * 600 * i / RATE));
                    cw_filter(q, SLOT_N, 600);
                    bcn_detect_ex(q, SLOT_N, RATE, 600, 150, 3, &r);
                    r.cw[0] = 0;
                    bcn_classify(q, SLOT_N, RATE, b, 3, &r);
                    if (pass) alone += r.verdict == BCN_V_BEACON;
                    else if (r.call_rank == 1 && r.call_match >= 0.27f && r.call_match < 0.33f) { ++faint; ok += r.verdict == BCN_V_BEACON; }
                }
            CHECK(faint >= 5 && ok >= faint * 3 / 4, "a trace of the callsign, then a strong dash of the right shape: heard (%d of %d)", ok, faint);
            CHECK(alone <= 1, "the same dash with no callsign: not heard (%d of %d taken for one)", alone, BCN_COUNT * 4);
        }
        {   /* steady Morse that isn't a beacon's: a callsign at the right strength, but starting late */
            int late = 0, clear = 0;
            for (int pass = 0; pass < 2; ++pass)
                for (int k = 0; k < BCN_COUNT; ++k) {
                    int shift = (int)(0.35 * RATE);                        /* 0.43 s into the slot */
                    slot(q, bcn_station(k)->call, pass ? 20 : 5, 600, 1500, 0);
                    memmove(q + shift, q, sizeof(int16_t) * (SLOT_N - shift));
                    for (int i = 0; i < shift; ++i) q[i] = (int16_t)(1500 * gauss());
                    cw_filter(q, SLOT_N, 600);
                    bcn_detect_ex(q, SLOT_N, RATE, 600, 150, 3, &r);
                    r.cw[0] = 0;
                    bcn_classify(q, SLOT_N, RATE, k, 3, &r);
                    if (pass) clear += r.verdict == BCN_V_BEACON;
                    else late += r.verdict == BCN_V_BEACON;
                }
            CHECK(late <= 2, "faint and 0.35 s late: not heard (%d of %d taken for it)", late, BCN_COUNT);
            CHECK(clear >= 16, "clear and 0.35 s late (a slow clock): heard (%d of %d)", clear, BCN_COUNT);
        }
        /* someone else's tuning tone, at the wrong time and then at the right one */
        for (int pass = 0; pass < 2; ++pass) {
            slot(q, "4S7B", -60, 600, 1500, 0);
            double t1 = pass ? bcn_dash_start(9) : 6.5, A = 1500 * sqrt(6 * pow(10, 2.5) / 512);
            for (int i = (int)(t1 * RATE); i < (int)((t1 + 2.4) * RATE); ++i) q[i] += (int16_t)(A * sin(2 * M_PI * 600 * i / RATE));
            cw_filter(q, SLOT_N, 600);
            int d = bcn_detect_ex(q, SLOT_N, RATE, 600, 150, 3, &r);
            bcn_classify(q, SLOT_N, RATE, 9, 3, &r);
            CHECK(d > 0 && r.verdict == BCN_V_FALSE && r.dashes == 0, "25 dB tone at %.1f s: %d dash-like tones, not heard, sorted as %s", t1, d, bcn_verdict_name(r.verdict));
        }
        free(q);
    }

    printf(fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails != 0;
}
