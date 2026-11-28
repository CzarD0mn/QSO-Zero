/* QSO-Zero - PSKReporter uploads (FT8, FT4, JS8, WSPR reception reports).
 *
 * Protocol: IPFIX over UDP to report.pskreporter.info:4739, as described on
 * pskreporter.info/pskdev: a receiver record (our callsign, locator, software)
 * and sender records (callsign, frequency, SNR, mode, locator, source,
 * time). Datagrams go at most once every 5 minutes (plus a random delay, not
 * tied to the clock), the record formats are sent in the first packets and
 * then hourly, and each station is reported at most once an hour per band and
 * mode.
 *
 * No backlog: the internet is checked every 2 minutes (a TCP connection to
 * pskreporter.info:443). Spots are only collected while the last check found
 * a connection; when a check fails, or the upload finds no connection, the
 * collected spots are discarded. Each upload carries only what was heard since
 * the previous one. */
#ifndef QSOZERO_PSKREPORTER_H
#define QSOZERO_PSKREPORTER_H

#include <stddef.h>
#include <stdint.h>

#define PSKR_HOST "report.pskreporter.info"
#define PSKR_PORT 4739           /* 14739: PSKReporter's test listener */
#define PSKR_INTERVAL_S 300
#define PSKR_CHECK_S 120
#define PSKR_CHECK_HOST "pskreporter.info"
#define PSKR_CHECK_PORT 443

typedef struct {
    char    call[16], grid[8];
    int64_t freq_hz;             /* dial + audio */
    int     snr;
    char    mode[8];             /* FT8 FT4 JS8 WSPR */
    long    t;                   /* UTC seconds of the reception */
} pskr_spot_t;

typedef struct {
    int    online;               /* result of the last check */
    double last_check;           /* UTC, 0 = none yet */
    int    queued, sent, skipped_dupe, dropped, packets;
    double last_send;            /* UTC, 0 = none */
    char   last_error[96];
} pskr_stats_t;

/* rcall / rgrid are read each time a packet is built, so edits apply.
 * antenna may be NULL. host NULL = PSKR_HOST, port 0 = PSKR_PORT. */
void pskr_start(const char *host, int port, const char *(*rcall)(void), const char *(*rgrid)(void),
                const char *antenna);
void pskr_stop(void);
/* queue a spot; returns 0 if queued, 1 if the station was reported in the
 * last hour on this band and mode, 2 if offline (discarded), -1 if invalid */
int  pskr_add(const pskr_spot_t *s);
void pskr_send_now(void);        /* tests: check the internet, then send what is queued */
/* tests: where the internet check connects (default pskreporter.info:443) */
void pskr_set_check(const char *host, int port);
void pskr_test_online(int online);   /* tests without the thread */
void pskr_get(pskr_stats_t *out);

/* Who sent a decoded message, and their grid if the message carries it.
 * FT8 / FT4: "CQ [DX|POTA|123] CALL [GRID]", "TO FROM [GRID|report|RR73|73]";
 * JS8: "FROM: ..." (grid from HEARTBEAT / CQ / GRID messages).
 * Returns 0 if a plausible callsign was found. */
int  pskr_sender_ft(const char *text, char *call, size_t cn, char *grid, size_t gn);
int  pskr_sender_js8(const char *text, char *call, size_t cn, char *grid, size_t gn);
int  pskr_valid_call(const char *c);

/* tests: build the datagram for these spots (with or without the record
 * formats); returns its length */
size_t pskr_build(uint8_t *buf, size_t cap, const pskr_spot_t *s, int n, int templates,
                  const char *rcall, const char *rgrid, const char *antenna, uint32_t seq, uint32_t domain, uint32_t now);

#endif
