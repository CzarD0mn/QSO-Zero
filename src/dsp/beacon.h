/* QSO-Zero - the NCDXF / IARU International Beacon Project.
 *
 * 18 beacons take turns on 14.100, 18.110, 21.150, 24.930 and 28.200 MHz.
 * Each one sends for 10 s, then moves up a band, so the whole set repeats
 * every 3 minutes (180 s, from 00:00:00 UTC). A transmission is the
 * callsign in CW at 22 wpm, then four 1-second dashes at 100 W, 10 W, 1 W
 * and 100 mW. How many dashes you hear tells you how good the path is.
 * (Measured on the air: 22.25 wpm, the dashes 0.8 s long and 1.0 s apart.) */
#ifndef QSOZERO_BEACON_H
#define QSOZERO_BEACON_H

#include <stdint.h>

#define BCN_COUNT  18      /* beacons */
#define BCN_NBANDS 5       /* 20 17 15 12 10 m */
#define BCN_SLOT_S 10.0
#define BCN_CYCLE_S 180.0
#define BCN_BAND0  5       /* band_table() index of 20 m; BCN band k = table band BCN_BAND0 + k */

typedef struct {
    const char *call, *where, *grid;
    float lat, lon;
} bcn_station_t;

const bcn_station_t *bcn_station(int i);   /* 0..17, in sending order */
int64_t bcn_freq(int k);                   /* Hz, BCN band k (0 = 20 m .. 4 = 10 m) */
int     bcn_slot(double utc);              /* 0..17: which 10 s slot of the 3-minute cycle */
int     bcn_on_air(int k, double utc);     /* the beacon sending on BCN band k at utc */
int     bcn_find(const char *call);        /* index of a callsign, -1 if not a beacon */

/* Whether a slot really held the beacon scheduled in it (bcn_classify). */
typedef enum {
    BCN_V_NONE,          /* nothing there */
    BCN_V_BEACON,        /* heard: the keying is its callsign */
    BCN_V_PARTIAL,       /* maybe: a dash or a trace of the callsign where it should be, too weak or faded to be sure */
    BCN_V_FALSE          /* long tones, but not this beacon's: another station or interference */
} bcn_verdict_t;

/* What one 10 s slot held at the listening pitch. */
typedef struct {
    int   dashes;        /* 0..4: 1 = only 100 W heard (the callsign counts: it's sent at 100 W), ... 4 = down to 100 mW */
    float snr[4];        /* each dash heard, dB over the noise in the narrow CW filter */
    float pitch;         /* Hz where the tone was found */
    float call_end;      /* s into the slot where the first dash starts (the callsign is before it) */
    char  cw[16];        /* the callsign as read by the CW decoder ("" if too weak to read) */
    /* filled in by bcn_classify: */
    bcn_verdict_t verdict;
    float call_match;    /* how well the keying follows the callsign, -1..1 (noise: under ~0.3) */
    int   call_rank;     /* 1 = it fits better than the other 17 callsigns */
    float dash_db;       /* tone + noise over noise where the first dash should be, dB */
    float call_t0;       /* where the callsign starts, s into the slot (about 0.08 with the clock right) */
    int   tones;         /* dashes as bcn_detect counted them, from long tones alone */
} bcn_result_t;

/* Look for the four power-step dashes in one slot of audio (pcm, n samples
 * at rate Hz), with the tone near pitch_hz (+-60 Hz). A dash counts when it
 * stays min_snr_db over the noise for most of its second. Returns dashes. */
int bcn_detect(const int16_t *pcm, int n, int rate, float pitch_hz, float min_snr_db, bcn_result_t *out);
/* The same, with the tone searched for within +-search_hz of the pitch (in
 * the radio's CW mode the pitch is the radio's; bcn_detect: 60 Hz). The noise
 * is measured at the tone's own frequency over the slot, so the shape of the
 * radio's filter doesn't matter. The callsign before the dashes is read with
 * the CW decoder (22 wpm) into out->cw. */
int bcn_detect_ex(const int16_t *pcm, int n, int rate, float pitch_hz, float search_hz,
                  float min_snr_db, bcn_result_t *out);

/* When a beacon's first dash starts, s into the slot: after its callsign and
 * a word space (CS3B on the air: 3.0 s). */
float bcn_dash_start(int beacon);

/* The last word on one slot, after bcn_detect(_ex) on the same audio: did it
 * hold the beacon scheduled in it? bcn_detect finds the tone, but a fading
 * dash hides a beacon from it and any long tone passes for one, so the
 * callsign's keying decides. Sets r->verdict, and r->dashes and r->snr to the
 * beacon's own: 0 unless it was heard, else the dashes that reach min_snr_db
 * where this beacon sends them (at least 1), and r->pitch to the tone where
 * the callsign fits best, within 24 Hz. */
bcn_verdict_t bcn_classify(const int16_t *pcm, int n, int rate, int beacon, float min_snr_db, bcn_result_t *r);
const char *bcn_verdict_name(bcn_verdict_t v);   /* "none" "beacon" "partial" "false" */

/* Which beacon a decoded callsign is: its index, with *exact = 1 for an
 * exact match, 0 for one character off; -1 if it's none of them. */
int bcn_match(const char *cw, int *exact);

#endif
