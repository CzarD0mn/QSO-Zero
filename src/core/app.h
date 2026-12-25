/* QSO-Zero - application state shared by the engine threads and the UI. */
#ifndef QSOZERO_APP_H
#define QSOZERO_APP_H

#include <pthread.h>
#include <stdint.h>
#include "config.h"
#include "devices.h"
#include "battery.h"
#include "audio/mixer.h"
#include "rig/radios.h"
#include "dsp/beacon.h"

/* BCN: listen to the NCDXF / IARU beacons (receive only) */
typedef enum { MODE_FT8 = 0, MODE_FT4, MODE_JS8, MODE_WSPR, MODE_BCN, MODE_COUNT } op_mode_t;
/* FT8 and FT4 share messages, the auto-sequencer and the CQ modifier */
static inline int mode_is_ft(op_mode_t m) { return m == MODE_FT8 || m == MODE_FT4; }

#define LINE_CQ      0x01
#define LINE_TOME    0x02
#define LINE_TX      0x04
#define LINE_PARTIAL 0x08
#define LINE_HB      0x10
#define LINE_SYS     0x20
#define LINE_MENTION 0x40   /* our callsign somewhere in the line, not as the addressee */

typedef struct {
    double    utc;
    int       snr;
    float     dt, freq;
    op_mode_t mode;
    uint8_t   flags;
    int       slot_odd;       /* FT8: decoded in an odd 15 s slot */
    char      text[200];
} rxline_t;

#define WF_BINS 320           /* 0..3000 Hz in 9.375 Hz bins */
#define WF_ROWS 120
#define WF_FMAX 3000.0f
#define MAX_LINES 200
#define TUNE_SECONDS 10.0    /* ctrl+U / Setup > Tune / Tools U / plain /tune */
/* status line ticker: characters that fit on the 320 px screen, scroll speed, pauses */
#define STATUS_COLS 52
#define STATUS_SCROLL_CPS 8.0
#define STATUS_PAUSE_S 1.5
#define MAX_TXQ 32

typedef enum { TXK_NONE, TXK_FT8, TXK_JS8, TXK_WSPR, TXK_TUNE } tx_kind_t;

typedef struct {
    tx_kind_t kind;
    char      text[40];       /* FT8 message, or 12-char JS8 frame */
    int       bits;           /* JS8 frame flags */
    int       slot_odd;       /* FT8: -1 any, 0 even, 1 odd */
} txitem_t;

typedef enum { SEQ_IDLE, SEQ_CQ, SEQ_REPLYING, SEQ_REPORT, SEQ_RREPORT, SEQ_RR73, SEQ_73 } seq_state_t;

typedef struct {
    seq_state_t st;
    char dx[16], dxgrid[8];
    int  snr_sent, snr_rcvd, tries, slot_odd;
    int  logged;             /* this QSO is already in the ADIF log */
    char last_tx[40];
} ft8seq_t;

#define MAX_HEARD 32
typedef struct { char call[16]; double utc; int snr; double last_hb_ack; } heard_t;

typedef struct app {
    pthread_mutex_t lock;
    config_t   cfg;
    const radio_profile_t *radio;

    op_mode_t  mode;
    int        js8_sub;
    int        band;          /* index into the band table */
    int64_t    dial_hz;
    int        rx_off, tx_off;
    unsigned   band_mask;     /* bands this radio covers (and config allows) */
    unsigned   band_rejected; /* bands the radio refused this session */
    int64_t    ghost_hz[11];
    int        aprs_msgno;
    int        qmx_logged;        /* QMX mode/bandwidth logged for this connection */
    batt_state_t batt;        /* battery, polled every 30 s */    /* APRS message number for the {n} ack id */  /* GHOSTNET: where the operator last tuned on each band (0 = net default) */

    /* audio ring (12 kHz) with UTC mapping */
    int16_t   *ring;
    int        ring_len;
    uint64_t   ring_total;
    double     ring_utc0;     /* UTC of sample #0 (monotone index) */
    int        have_utc0;

    /* waterfall */
    uint8_t    wf[WF_ROWS][WF_BINS];
    int        wf_head;
    float      wf_floor;

    /* receive log */
    rxline_t   lines[MAX_LINES];
    int        nlines;
    int        sel;           /* selected line (-1 none) */
    int        scroll;

    /* transmit */
    txitem_t   txq[MAX_TXQ];
    int        ntxq;
    int        tx_active;     /* 1 while audio is playing */
    float      tx_progress;
    int        tx_enabled;    /* master TX enable (Ctrl+X clears) */
    int        wspr_beacon;   /* WSPR: beacon running */
    double     wspr_tx_slot;  /* start of the last slot we transmitted WSPR in */
    double     tune_secs;         /* length of the queued tune carrier */
    ft8seq_t   seq;

    /* BCN: the latest from each beacon on each band (utc 0 = not heard from
     * yet: never listened, or cleared). dashes 0 = listened, nothing heard. */
    struct { int8_t dashes; int8_t snr; double utc; } bcn[BCN_NBANDS][BCN_COUNT];
    int        bcn_view;          /* map band tab, 0 = 20 m .. 4 = 10 m */
    int        bcn_last;          /* beacon of the last slot listened to (-1 none) */
    int        bcn_last_k;        /* its BCN band */
    bcn_result_t bcn_last_res;
    double     bcn_tuned;         /* UTC the radio last changed band in BCN (slots across it are skipped) */
    int        bcn_in_cw;         /* the radio is in CW mode now (else USB-D) */
    float      bcn_cw_pitch;      /* CW mode: the tone the radio makes (its CW pitch, read back or the setting) */

    /* JS8 automation */
    heard_t    heard[MAX_HEARD];
    int        nheard;
    char       js8_last_tx[160];
    int        autoreplies;   /* count sent this session */

    /* status */
    int        rig_ok, audio_ok, gps_ok;
    volatile int rig_busy;    /* reconnecting to the radio in the background */
    char       audio_in_dev[96], audio_out_dev[96];   /* what is actually open */
    mixer_level_t mix_in, mix_out;                    /* their sound card levels */
    char       status[96];
    double     status_until;
    double     status_t0;         /* when the status was set (the status line scrolls long ones) */
    char       notice[200];       /* pop-up box over every screen (e.g. QMX settings to make) */
    double     notice_until;      /* shown until then, or until esc */
    float      swr, power;
    int        decoding;
    double     last_decode_ms;

    /* UI */
    char       input[160];
    int        input_len;
    int        large;         /* large (HDMI) layout */
    int        screen;        /* 0 main, 1 menu, 2 tools, 3 help, 4 device picker */
    int        pick_kind, pick_n, pick_sel;
    dev_opt_t  pick[DEV_MAX];
    int        menu_sel;
    double     esc_t0;        /* >0 while ESC is held (exit countdown) */
    volatile int dirty;
    volatile int quit;
} app_t;

/* Shown in the decode list? With the CQ-only filter on (FT8/FT4), only CQ
 * calls, messages to us, our own transmissions and notices are listed;
 * nothing is deleted, so turning the filter off brings the rest back. */
static inline int line_shown(const app_t *a, const rxline_t *l)
{
    if (!a->cfg.cq_only || !mode_is_ft(a->mode) || !mode_is_ft(l->mode)) return 1;
    return (l->flags & (LINE_CQ | LINE_TOME | LINE_MENTION | LINE_TX | LINE_SYS)) != 0;
}

typedef struct { const char *name; int64_t ft8, js8, wspr, lo, hi, ft4; } band_t;   /* ft4 0 = none on that band */
const band_t *band_table(int *count);

const char *mode_name(op_mode_t m);
int  grid_distance_km(const char *g1, const char *g2);
double mode_period(const app_t *a);    /* seconds: FT8 15, FT4 7.5, JS8 by speed, WSPR 120 */

int  app_init(app_t *a, const char *config_path, int hw);
void app_shutdown(app_t *a);
void app_set_mode(app_t *a, op_mode_t m);
op_mode_t app_next_mode(const app_t *a, int dir);   /* Tab / Setup: the next mode (BCN only on radios with 20-10 m) */
/* BCN: the beacon bands (bit k = BCN band k, 20 m .. 10 m) this radio covers */
unsigned app_bcn_bands(const app_t *a);
int  app_bcn_band_now(const app_t *a, double utc);  /* table band to be on at utc (scan or hold) */
void app_bcn_clear(app_t *a);
void app_bcn_check_mode(app_t *a);   /* BCN: radio really still in CW? else set it again / USB-D */
void app_bcn_result(app_t *a, int k, int beacon, const bcn_result_t *r, double utc);   /* store + log one slot */
void app_set_band(app_t *a, int band);      /* explicit band choice: always tunes */
void app_step_band(app_t *a, int dir);
/* Setup pickers: change the radio, CAT port or sound cards and reconnect
 * without restarting. NULL leaves that setting as it is. */
void app_use_radio(app_t *a, const char *id);
void app_poll_battery(app_t *a);              /* read now (also done every 30 s) */
/* FT8 CQ modifier: "" or 1-4 letters A-Z or exactly 3 digits (the WSJT-X
 * 77-bit rule). Returns 0 if accepted. */
int  app_set_cq_mod(app_t *a, const char *mod);
int  cq_mod_valid(const char *mod);
/* JS8 -> APRS through the @APRSIS group (relayed to APRS-IS by JS8Call
 * stations with APRS spotting on). Return 0 if queued. */
int  app_aprs_position(app_t *a);
int  app_aprs_message(app_t *a, const char *to, const char *text);   /* to = CALL[-SSID] */
int  app_aprs_sms(app_t *a, const char *number, const char *text);   /* number or alias */
int  app_aprs_email(app_t *a, const char *addr, const char *text);
/* GHOSTNET JS8 frequencies. ghostnet_freq() is 0 for bands without one. */
int64_t ghostnet_freq(int band);
void app_set_ghostnet(app_t *a, int on);          /* on: JS8 on the nearest GHOSTNET band */
void app_ghostnet_band(app_t *a, int band);       /* JS8 + GHOSTNET default frequency on this band */
void app_use_rig_device(app_t *a, const char *dev);
void app_use_rig_baud(app_t *a, int baud);                 /* 0 = the radio's default */
void app_use_gps(app_t *a, const char *dev, int baud);     /* dev "" = no GPS, NULL = keep; baud 0 = keep */
void app_use_audio(app_t *a, const char *in, const char *out);
void app_rescan_audio(app_t *a);
int  log_dir_make(const char *file);   /* create the folder a file goes in (mkdir -p); 0 = ok */
void app_audio_level(app_t *a, int capture, int delta);   /* change the sound card level by delta % */
void app_rig_port(const app_t *a, char *out, int outsz);   /* the CAT port in use (saved or auto) */             /* look for sound devices again and reconnect */      /* next/previous band the radio covers */
int  band_from_freq(int64_t hz);            /* band index, -1 outside the ham bands */
unsigned app_bands(const app_t *a);         /* usable band bits */
void app_status(app_t *a, const char *fmt, ...);
void app_add_line(app_t *a, const rxline_t *l);
/* our callsign as a whole word in text, searching from offset `from`: the
 * offset, or -1. Also finds <CALL> (FT8 hashed), CALL/P and VE3/CALL. */
int  call_find(const char *text, const char *call, int from);
/* queue a PSKReporter spot: parse text (FT8/FT4/JS8) or use call/grid (WSPR) */
int  app_psk_spot(app_t *a, op_mode_t mode, const char *text, const char *call, const char *grid,
                  float audio_hz, int snr, double utc);
/* set LINE_TOME (the message is addressed to us) or LINE_MENTION (our call
 * appears elsewhere in it) on a received FT8/FT4/JS8 line */
void line_mark_call(const app_t *a, rxline_t *l);

/* audio callback (12 kHz) */
void app_audio_in(const int16_t *pcm, int n, double utc_first, void *user);

/* user actions */
void app_submit_input(app_t *a);
void app_reply_selected(app_t *a);
void app_call_cq(app_t *a);
void app_send_heartbeat(app_t *a);
void app_halt_tx(app_t *a);
void app_tune(app_t *a, double seconds);
void app_toggle_wspr(app_t *a);

/* engine threads */
int  app_start_threads(app_t *a);
void app_stop_threads(app_t *a);

/* scheduler.c */
void seq_on_decode(app_t *a, const rxline_t *l);
void seq_start_reply(app_t *a, const rxline_t *l);
int seq_start_typed(app_t *a, const char *text);
void seq_start_cq(app_t *a);
void seq_reset(app_t *a);
void seq_after_cycle(app_t *a, int rx_slot_odd);
void js8_assemble(app_t *a, const char frame[13], int bits, int snr, float freq, float dt, double utc);
/* js8auto.c (lock held) */
void js8_heard(app_t *a, const char *call, int snr, double utc);
void js8_auto_on_message(app_t *a, const rxline_t *l);
void app_queue_js8_locked(app_t *a, const char *text);

void adif_log(app_t *a, const char *call, const char *grid, const char *mode, int sent, int rcvd);

#endif
