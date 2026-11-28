#include "pskreporter.h"
#include "core/log.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <netdb.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#ifndef QSOZERO_VERSION
#define QSOZERO_VERSION "dev"
#endif

#define RX_TID 0x9992              /* receiver record format (options template) */
#define RX_TID_ANT 0x9994          /* ... with antenna information */
#define TX_TID 0x9993              /* sender record format */
#define ENT 30351u                 /* PSKReporter's IANA enterprise number */
#define MAXQ 512
#define MAX_DGRAM 1400
#define DUPE_S 3600                /* same station, band and mode: once an hour */
#define TEMPLATE_PACKETS 3         /* record formats in the first packets ... */
#define TEMPLATE_EVERY_S 3600      /* ... and then hourly */

/* ------------------------------------------------------------------ */
/* message parsing                                                      */
/* ------------------------------------------------------------------ */

int pskr_valid_call(const char *c)
{
    size_t n = strlen(c);
    if (n < 3 || n > 12 || c[0] == '/' || c[n - 1] == '/') return 0;
    int dig = 0, let = 0;
    for (const char *p = c; *p; ++p) {
        if (isdigit((unsigned char)*p)) dig = 1;
        else if (isupper((unsigned char)*p)) let = 1;
        else if (*p != '/') return 0;
    }
    return dig && let && strcmp(c, "RR73");
}

static int is_grid(const char *g)
{
    return strlen(g) == 4 && g[0] >= 'A' && g[0] <= 'R' && g[1] >= 'A' && g[1] <= 'R' &&
           isdigit((unsigned char)g[2]) && isdigit((unsigned char)g[3]) && strcmp(g, "RR73");
}

static int split(const char *text, char tok[][16], int max)
{
    int n = 0;
    for (const char *p = text; *p && n < max;) {
        while (*p == ' ') ++p;
        if (!*p) break;
        size_t l = strcspn(p, " ");
        snprintf(tok[n++], 16, "%.*s", (int)(l < 15 ? l : 15), p);
        p += l;
    }
    return n;
}

static void strip_brackets(char *c)
{
    size_t n = strlen(c);
    if (n >= 2 && c[0] == '<' && c[n - 1] == '>') { memmove(c, c + 1, n - 2); c[n - 2] = 0; }
}

int pskr_sender_ft(const char *text, char *call, size_t cn, char *grid, size_t gn)
{
    char t[8][16];
    int n = split(text, t, 8), k;
    call[0] = grid[0] = 0;
    if (n < 2) return -1;
    if (!strcmp(t[0], "CQ") || !strcmp(t[0], "QRZ") || !strcmp(t[0], "DE")) {
        k = 1;
        if (k < n - 1 && !pskr_valid_call(t[k])) ++k;          /* CQ DX / CQ POTA / CQ 123 */
    } else k = 1;                                              /* TO FROM ... */
    strip_brackets(t[k]);
    if (!pskr_valid_call(t[k])) return -1;
    snprintf(call, cn, "%s", t[k]);
    if (k + 1 < n && is_grid(t[k + 1])) snprintf(grid, gn, "%s", t[k + 1]);
    return 0;
}

int pskr_sender_js8(const char *text, char *call, size_t cn, char *grid, size_t gn)
{
    call[0] = grid[0] = 0;
    const char *colon = strchr(text, ':');
    if (!colon || colon == text || colon - text > 15) return -1;
    char from[16];
    snprintf(from, sizeof from, "%.*s", (int)(colon - text), text);
    if (!pskr_valid_call(from)) return -1;
    snprintf(call, cn, "%s", from);
    char t[16][16];
    int n = split(colon + 1, t, 16);
    for (int i = 0; i + 1 < n; ++i)                            /* HEARTBEAT FN31 / CQ CQ CQ FN31 / GRID FN31 */
        if ((!strcmp(t[i], "HEARTBEAT") || !strcmp(t[i], "CQ") || !strcmp(t[i], "GRID")) && is_grid(t[i + 1])) {
            snprintf(grid, gn, "%s", t[i + 1]);
            break;
        }
    return 0;
}

/* ------------------------------------------------------------------ */
/* IPFIX datagram                                                       */
/* ------------------------------------------------------------------ */

typedef struct { uint8_t *b; size_t n, cap; int over; } wbuf_t;

static void put8(wbuf_t *w, unsigned v) { if (w->n + 1 > w->cap) { w->over = 1; return; } w->b[w->n++] = (uint8_t)v; }
static void put16(wbuf_t *w, unsigned v) { put8(w, v >> 8); put8(w, v); }
static void put32(wbuf_t *w, uint32_t v) { put16(w, v >> 16); put16(w, v & 0xFFFF); }
static void putstr(wbuf_t *w, const char *s)
{
    size_t l = strlen(s);
    if (l > 254) l = 254;
    put8(w, (unsigned)l);
    for (size_t i = 0; i < l; ++i) put8(w, (unsigned char)s[i]);
}
static void pad4(wbuf_t *w, size_t from) { while ((w->n - from) % 4) put8(w, 0); }
static void set_len(wbuf_t *w, size_t at) { if (at + 2 <= w->cap) { size_t l = w->n - at + 2; w->b[at] = (uint8_t)(l >> 8); w->b[at + 1] = (uint8_t)l; } }
static void ent_field(wbuf_t *w, unsigned id, unsigned len) { put16(w, 0x8000 | id); put16(w, len); put32(w, ENT); }

size_t pskr_build(uint8_t *buf, size_t cap, const pskr_spot_t *s, int n, int templates,
                  const char *rcall, const char *rgrid, const char *antenna, uint32_t seq, uint32_t domain, uint32_t now)
{
    wbuf_t w = {buf, 0, cap, 0};
    int ant = antenna && antenna[0];
    put16(&w, 10);                          /* IPFIX version */
    put16(&w, 0);                           /* length, filled in below */
    put32(&w, now);                         /* export time */
    put32(&w, seq);                         /* data records sent before this message */
    put32(&w, domain);                      /* random, constant for this run */
    if (templates) {
        size_t at = w.n;                    /* receiver: options template set */
        put16(&w, 3); put16(&w, 0);
        put16(&w, ant ? RX_TID_ANT : RX_TID); put16(&w, ant ? 4 : 3); put16(&w, 0);
        ent_field(&w, 2, 0xFFFF);           /* receiverCallsign */
        ent_field(&w, 4, 0xFFFF);           /* receiverLocator */
        ent_field(&w, 8, 0xFFFF);           /* decoderSoftware */
        if (ant) ent_field(&w, 9, 0xFFFF);  /* antennaInformation */
        pad4(&w, at);
        set_len(&w, at + 2);
        at = w.n;                           /* sender: template set */
        put16(&w, 2); put16(&w, 0);
        put16(&w, TX_TID); put16(&w, 7);
        ent_field(&w, 1, 0xFFFF);           /* senderCallsign */
        ent_field(&w, 5, 4);                /* frequency, Hz */
        ent_field(&w, 6, 1);                /* sNR */
        ent_field(&w, 10, 0xFFFF);          /* mode */
        ent_field(&w, 3, 0xFFFF);           /* senderLocator */
        ent_field(&w, 11, 1);               /* informationSource */
        put16(&w, 150); put16(&w, 4);       /* flowStartSeconds (IANA) */
        pad4(&w, at);
        set_len(&w, at + 2);
    }
    {
        size_t at = w.n;                    /* receiver record */
        char sw[48];
        snprintf(sw, sizeof sw, "QSO-Zero %s", QSOZERO_VERSION);
        put16(&w, ant ? RX_TID_ANT : RX_TID); put16(&w, 0);
        putstr(&w, rcall); putstr(&w, rgrid); putstr(&w, sw);
        if (ant) putstr(&w, antenna);
        pad4(&w, at);
        set_len(&w, at + 2);
    }
    if (n > 0) {
        size_t at = w.n;                    /* sender records */
        put16(&w, TX_TID); put16(&w, 0);
        for (int i = 0; i < n; ++i) {
            putstr(&w, s[i].call);
            put32(&w, (uint32_t)s[i].freq_hz);
            put8(&w, (unsigned)(int8_t)s[i].snr);
            putstr(&w, s[i].mode);
            putstr(&w, s[i].grid);
            put8(&w, 1);                    /* automatically extracted */
            put32(&w, (uint32_t)s[i].t);
        }
        pad4(&w, at);
        set_len(&w, at + 2);
    }
    if (w.over) return 0;
    buf[2] = (uint8_t)(w.n >> 8);
    buf[3] = (uint8_t)w.n;
    return w.n;
}

/* ------------------------------------------------------------------ */
/* queue, duplicate filter, sender thread                               */
/* ------------------------------------------------------------------ */

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cond = PTHREAD_COND_INITIALIZER;
static pthread_t g_thr;
static volatile int g_run, g_kick, g_done;
static pskr_spot_t g_q[MAXQ];
static int g_nq;
static pskr_stats_t g_st;
static char g_host[96], g_ant[64], g_chk_host[96] = PSKR_CHECK_HOST;
static int g_port, g_chk_port = PSKR_CHECK_PORT, g_online;
static const char *(*g_rcall)(void), *(*g_rgrid)(void);
static uint32_t g_domain, g_seq;
static int g_packets;
static long g_last_templates;

typedef struct { char key[40]; long t; } seen_t;
static seen_t g_seen[1024];
static int g_nseen;

static int band_of(int64_t hz) { return (int)(hz / 1000000); }   /* MHz: enough to tell bands apart */

int pskr_add(const pskr_spot_t *s)
{
    if (!pskr_valid_call(s->call) || s->freq_hz <= 0) return -1;
    char key[40];
    snprintf(key, sizeof key, "%s|%d|%s", s->call, band_of(s->freq_hz), s->mode);
    int r = 0;
    pthread_mutex_lock(&g_lock);
    if (!g_online) {                                           /* no connection: not kept for later */
        ++g_st.dropped;
        pthread_mutex_unlock(&g_lock);
        return 2;
    }
    int slot = -1, oldest = 0, recent = 0;
    size_t cl = strlen(s->call);
    for (int i = 0; i < g_nseen; ++i) {
        if (!strcmp(g_seen[i].key, key)) slot = i;
        else if (!strncmp(g_seen[i].key, s->call, cl) && g_seen[i].key[cl] == '|' && s->t - g_seen[i].t < 300) recent = 1;
        if (g_seen[i].t < g_seen[oldest].t) oldest = i;
    }
    /* once an hour per band and mode, and never twice in 5 minutes */
    if ((slot >= 0 && s->t - g_seen[slot].t < DUPE_S) || recent) { ++g_st.skipped_dupe; r = 1; }
    else {
        if (slot < 0) slot = g_nseen < (int)(sizeof g_seen / sizeof *g_seen) ? g_nseen++ : oldest;
        snprintf(g_seen[slot].key, sizeof g_seen[slot].key, "%s", key);
        g_seen[slot].t = s->t;
        if (g_nq == MAXQ) { memmove(g_q, g_q + 1, sizeof *g_q * (MAXQ - 1)); --g_nq; ++g_st.dropped; }
        g_q[g_nq++] = *s;
        g_st.queued = g_nq;
    }
    pthread_mutex_unlock(&g_lock);
    return r;
}

/* the internet check: a TCP connection to pskreporter.info:443 within 5 s
 * (needs working DNS, a route, and PSKReporter's site answering) */
static int check_online(char *err, size_t en)
{
    char ps[8];
    snprintf(ps, sizeof ps, "%d", g_chk_port);
    struct addrinfo hint = {.ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM}, *res;
    int e = getaddrinfo(g_chk_host, ps, &hint, &res);
    if (e) { snprintf(err, en, "%s: %s", g_chk_host, gai_strerror(e)); return 0; }
    int ok = 0;
    for (struct addrinfo *ai = res; ai && !ok; ai = ai->ai_next) {
        int fd = socket(ai->ai_family, ai->ai_socktype, 0);
        if (fd < 0) continue;
        fcntl(fd, F_SETFL, O_NONBLOCK);
        if (!connect(fd, ai->ai_addr, ai->ai_addrlen) || errno == EINPROGRESS) {
            struct pollfd p = {.fd = fd, .events = POLLOUT};
            int so = 0;
            socklen_t sl = sizeof so;
            ok = poll(&p, 1, 5000) == 1 && !getsockopt(fd, SOL_SOCKET, SO_ERROR, &so, &sl) && !so;
        }
        close(fd);
    }
    freeaddrinfo(res);
    if (!ok) snprintf(err, en, "no connection to %s:%d", g_chk_host, g_chk_port);
    return ok;
}

/* throw away whatever was collected (offline: nothing is kept for later) */
static void discard(void)
{
    pthread_mutex_lock(&g_lock);
    g_st.dropped += g_nq;
    g_nq = 0;
    g_st.queued = 0;
    pthread_mutex_unlock(&g_lock);
}

static void do_check(void)
{
    char err[96] = "";
    int on = check_online(err, sizeof err);
    pthread_mutex_lock(&g_lock);
    int was = g_st.last_check > 0 ? g_online : -1;          /* -1: the first check, always logged */
    g_online = on;
    g_st.online = on;
    g_st.last_check = (double)time(NULL);
    snprintf(g_st.last_error, sizeof g_st.last_error, "%s", on ? "" : err);
    int n = g_nq;
    pthread_mutex_unlock(&g_lock);
    if (!on) discard();
    if (on != was) {
        if (on) qlog("psk", "PSKReporter: online - collecting spots");
        else qlog("psk", "PSKReporter: offline (%s) - nothing collected until a check finds the internet (every %d s)", err, PSKR_CHECK_S);
    }
    if (!on && n) qlog("psk", "PSKReporter: %d spot%s discarded (offline)", n, n == 1 ? "" : "s");
}

static int send_dgram(const uint8_t *b, size_t n, char *err, size_t en)
{
    char ps[8];
    snprintf(ps, sizeof ps, "%d", g_port);
    struct addrinfo hint = {.ai_family = AF_UNSPEC, .ai_socktype = SOCK_DGRAM}, *res;
    int e = getaddrinfo(g_host, ps, &hint, &res);
    if (e) { snprintf(err, en, "%s: %s", g_host, gai_strerror(e)); return -1; }
    int ok = -1;
    for (struct addrinfo *ai = res; ai && ok; ai = ai->ai_next) {
        int fd = socket(ai->ai_family, ai->ai_socktype, 0);
        if (fd < 0) continue;
        if (sendto(fd, b, n, 0, ai->ai_addr, ai->ai_addrlen) == (ssize_t)n) ok = 0;
        else snprintf(err, en, "send to %s: %s", g_host, strerror(errno));
        close(fd);
    }
    freeaddrinfo(res);
    return ok;
}

static void flush(void)
{
    pthread_mutex_lock(&g_lock);
    pskr_spot_t q[MAXQ];
    int n = g_nq;
    memcpy(q, g_q, sizeof *q * n);
    pthread_mutex_unlock(&g_lock);
    if (!n) return;
    long now = (long)time(NULL);
    const char *rc = g_rcall(), *rg = g_rgrid();
    if (!rc[0] || !strcmp(rc, "N0CALL")) {                    /* no callsign yet: nothing can be reported */
        pthread_mutex_lock(&g_lock);
        g_st.dropped += g_nq; g_nq = 0; g_st.queued = 0;
        pthread_mutex_unlock(&g_lock);
        return;
    }
    int done = 0, failed = 0;
    char err[96] = "";
    while (done < n && !failed) {
        int tpl = g_packets < TEMPLATE_PACKETS || now - g_last_templates >= TEMPLATE_EVERY_S;
        uint8_t b[MAX_DGRAM];
        int k = n - done;                                      /* as many as fit in one datagram */
        size_t len = 0;
        while (k > 0 && !(len = pskr_build(b, sizeof b, q + done, k, tpl, rc, rg, g_ant, g_seq, g_domain, (uint32_t)now))) --k;
        if (!k) break;
        if (send_dgram(b, len, err, sizeof err)) { failed = 1; break; }
        ++g_packets;
        if (tpl) g_last_templates = now;
        g_seq += (uint32_t)k;
        done += k;
        qlog("psk", "PSKReporter: %d spot%s sent (%zu bytes%s)", k, k == 1 ? "" : "s", len, tpl ? ", with record formats" : "");
    }
    pthread_mutex_lock(&g_lock);
    /* sent ones leave the queue; if sending failed the rest are discarded
     * (no backlog); spots heard while this ran stay for the next upload */
    memmove(g_q, g_q + n, sizeof *g_q * (g_nq - n));
    g_nq -= n;
    g_st.dropped += n - done;
    g_st.queued = g_nq;
    g_st.sent += done;
    g_st.packets = g_packets;
    if (done) g_st.last_send = (double)now;
    snprintf(g_st.last_error, sizeof g_st.last_error, "%s", failed ? err : "");
    pthread_mutex_unlock(&g_lock);
    if (failed) qlog("psk", "PSKReporter: %s - %d spot%s discarded", err, n - done, n - done == 1 ? "" : "s");
}

static void *thread_fn(void *arg)
{
    (void)arg;
    time_t next_check = 0, next_send = time(NULL) + PSKR_INTERVAL_S + rand() % 31;
    while (g_run) {
        time_t now = time(NULL);
        int kicked;
        pthread_mutex_lock(&g_lock);
        kicked = g_kick;
        g_kick = 0;
        pthread_mutex_unlock(&g_lock);
        if (kicked || now >= next_check) { do_check(); next_check = now + PSKR_CHECK_S; }   /* every 2 minutes */
        if (kicked || now >= next_send) {                      /* every 5 minutes plus a random delay */
            pthread_mutex_lock(&g_lock);
            int on = g_online;
            pthread_mutex_unlock(&g_lock);
            if (on) flush(); else discard();
            next_send = now + PSKR_INTERVAL_S + rand() % 31;
        }
        pthread_mutex_lock(&g_lock);
        if (kicked) { ++g_done; pthread_cond_broadcast(&g_cond); }   /* tells pskr_send_now it's done */
        struct timespec ts = {.tv_sec = next_check < next_send ? next_check : next_send};
        while (g_run && !g_kick && pthread_cond_timedwait(&g_cond, &g_lock, &ts) != ETIMEDOUT) {}
        pthread_mutex_unlock(&g_lock);
    }
    return NULL;
}

void pskr_set_check(const char *host, int port)
{
    snprintf(g_chk_host, sizeof g_chk_host, "%s", host);
    g_chk_port = port;
}

void pskr_test_online(int online)
{
    pthread_mutex_lock(&g_lock);
    g_online = g_st.online = online;
    pthread_mutex_unlock(&g_lock);
}

void pskr_start(const char *host, int port, const char *(*rcall)(void), const char *(*rgrid)(void), const char *antenna)
{
    if (g_run) return;
    snprintf(g_host, sizeof g_host, "%s", host && *host ? host : PSKR_HOST);
    g_port = port > 0 ? port : PSKR_PORT;
    snprintf(g_ant, sizeof g_ant, "%s", antenna ? antenna : "");
    g_rcall = rcall;
    g_rgrid = rgrid;
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    srand((unsigned)(ts.tv_nsec ^ ts.tv_sec ^ getpid()));
    g_domain = ((uint32_t)rand() << 16) ^ (uint32_t)rand();
    g_seq = 0;
    g_packets = 0;
    g_last_templates = 0;
    g_online = 0;                                          /* until the first check, straight away */
    pthread_mutex_lock(&g_lock);
    memset(&g_st, 0, sizeof g_st);                         /* a fresh start: the first check is logged */
    g_nq = 0;
    pthread_mutex_unlock(&g_lock);
    g_run = 1;
    pthread_create(&g_thr, NULL, thread_fn, NULL);
    qlog("psk", "PSKReporter uploads on: %s:%d every %d s; internet checked every %d s; nothing kept while offline",
         g_host, g_port, PSKR_INTERVAL_S, PSKR_CHECK_S);
}

void pskr_stop(void)
{
    if (!g_run) return;
    pthread_mutex_lock(&g_lock);
    g_run = 0;
    pthread_cond_broadcast(&g_cond);
    pthread_mutex_unlock(&g_lock);
    pthread_join(g_thr, NULL);
}

void pskr_send_now(void)
{
    if (!g_run) return;
    pthread_mutex_lock(&g_lock);
    int d0 = g_done;
    g_kick = 1;
    pthread_cond_broadcast(&g_cond);
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += 10;
    while (g_done == d0 && pthread_cond_timedwait(&g_cond, &g_lock, &ts) != ETIMEDOUT) {}
    pthread_mutex_unlock(&g_lock);
}

void pskr_get(pskr_stats_t *out)
{
    pthread_mutex_lock(&g_lock);
    *out = g_st;
    pthread_mutex_unlock(&g_lock);
}
