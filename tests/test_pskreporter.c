/* PSKReporter uploads:
 *   - who sent an FT8 / FT4 / JS8 message (and their grid)
 *   - the IPFIX datagram byte by byte (header, record formats, records,
 *     4-byte padding), as on pskreporter.info/pskdev
 *   - record formats in the first 3 packets only; sequence numbers count records
 *   - each station once an hour per band and mode, never twice in 5 minutes
 *   - delivered over UDP to a local listener
 *   - internet check: spots only collected while online; offline = discarded */
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include "net/pskreporter.h"
#include "core/log.h"

static int fails;
#define CHECK(c, ...) do { int ok_ = (c); printf(ok_ ? "  ok    " : "  FAIL  "); printf(__VA_ARGS__); printf("\n"); if (!ok_) ++fails; } while (0)

static unsigned g16(const uint8_t *p) { return (unsigned)p[0] << 8 | p[1]; }
static uint32_t g32(const uint8_t *p) { return (uint32_t)g16(p) << 16 | g16(p + 2); }
static const char *str_cfg = "K1ABC", *grid_cfg = "FN31PR";

/* a TCP listener standing in for pskreporter.info:443 (the internet check) */
static int tcp_listener(int *port)
{
    int s = socket(AF_INET, SOCK_STREAM, 0), one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    bind(s, (struct sockaddr *)&a, sizeof a);
    socklen_t l = sizeof a;
    getsockname(s, (struct sockaddr *)&a, &l);
    listen(s, 8);
    *port = ntohs(a.sin_port);
    return s;
}
static const char *rc(void) { return str_cfg; }
static const char *rg(void) { return grid_cfg; }

typedef struct { int sets, tpl_rx, tpl_tx, rx_rec, tx_rec, bad; char calls[8][16], modes[8][8], grids[8][8]; uint32_t freq[8]; int snr[8], src[8]; uint32_t t[8]; char rcall[16], rgrid[8], sw[40]; } parsed_t;

/* walk the sets of one datagram, decoding the records we know */
static parsed_t parse(const uint8_t *b, size_t n)
{
    parsed_t r;
    memset(&r, 0, sizeof r);
    if (n < 16 || g16(b) != 10 || g16(b + 2) != n) { r.bad = 1; return r; }
    for (size_t o = 16; o + 4 <= n;) {
        unsigned id = g16(b + o), len = g16(b + o + 2);
        if (len < 4 || o + len > n || len % 4) { r.bad = 1; return r; }
        ++r.sets;
        const uint8_t *p = b + o + 4, *e = b + o + len;
        if (id == 3) r.tpl_rx = g16(p);
        else if (id == 2) r.tpl_tx = g16(p);
        else if (id == 0x9992 || id == 0x9994) {
            ++r.rx_rec;
            char *dst[3] = {r.rcall, r.rgrid, r.sw};
            size_t sz[3] = {sizeof r.rcall, sizeof r.rgrid, sizeof r.sw};
            for (int k = 0; k < 3; ++k) { snprintf(dst[k], sz[k], "%.*s", p[0], p + 1); p += 1 + p[0]; }
        } else if (id == 0x9993) {
            while (p < e && *p && r.tx_rec < 8) {      /* padding is zero bytes */
                int k = r.tx_rec++;
                snprintf(r.calls[k], 16, "%.*s", p[0], p + 1); p += 1 + p[0];
                r.freq[k] = g32(p); p += 4;
                r.snr[k] = (int8_t)*p++;
                snprintf(r.modes[k], 8, "%.*s", p[0], p + 1); p += 1 + p[0];
                snprintf(r.grids[k], 8, "%.*s", p[0], p + 1); p += 1 + p[0];
                r.src[k] = *p++;
                r.t[k] = g32(p); p += 4;
            }
        }
        o += len;
    }
    return r;
}

int main(void)
{
    char c[16], g[8];
    printf("[1] who sent it\n");
    {
        struct { const char *t; const char *call, *grid; int ok; } F[] = {
            {"CQ W1AW FN31", "W1AW", "FN31", 0},          {"CQ DX VE3XYZ FN03", "VE3XYZ", "FN03", 0},
            {"CQ POTA N7LD DM43", "N7LD", "DM43", 0},       {"CQ 123 K5QRP EM12", "K5QRP", "EM12", 0},
            {"K1ABC W9XYZ -08", "W9XYZ", "", 0},           {"K1ABC W9XYZ EN52", "W9XYZ", "EN52", 0},
            {"W2XX K3YY RR73", "K3YY", "", 0},             {"<K1ABC> W9XYZ/P R-12", "W9XYZ/P", "", 0},
            {"W9XYZ <PJ4/K1ABC> 73", "PJ4/K1ABC", "", 0},  {"TNX BOB 73 GL", "", "", -1},
            {"CQ W1AW", "W1AW", "", 0},                    {"K1ABC <...> RR73", "", "", -1}};
        int ok = 1;
        for (size_t i = 0; i < sizeof F / sizeof *F; ++i) {
            int r = pskr_sender_ft(F[i].t, c, sizeof c, g, sizeof g);
            if (r != F[i].ok || (r == 0 && (strcmp(c, F[i].call) || strcmp(g, F[i].grid)))) {
                ok = 0; printf("        \"%s\" -> %d %s %s\n", F[i].t, r, c, g);
            }
        }
        CHECK(ok, "FT8 / FT4: CQ (with DX / POTA / 123), replies, hashed and portable calls, grids; free text skipped");
        struct { const char *t; const char *call, *grid; int ok; } J[] = {
            {"W1AW: @HB HEARTBEAT FN31 ", "W1AW", "FN31", 0}, {"VE3XYZ: @ALLCALL CQ CQ CQ FN03 ", "VE3XYZ", "FN03", 0},
            {"W9XYZ: K1ABC SNR -12 ", "W9XYZ", "", 0},       {"N0XYZ: K1ABC GRID EM48 ", "N0XYZ", "EM48", 0},
            {"QTH ON A HILLTOP ", "", "", -1},               {"W9XYZ/P: K1ABC HELLO", "W9XYZ/P", "", 0}};
        ok = 1;
        for (size_t i = 0; i < sizeof J / sizeof *J; ++i) {
            int r = pskr_sender_js8(J[i].t, c, sizeof c, g, sizeof g);
            if (r != J[i].ok || (r == 0 && (strcmp(c, J[i].call) || strcmp(g, J[i].grid)))) {
                ok = 0; printf("        \"%s\" -> %d %s %s\n", J[i].t, r, c, g);
            }
        }
        CHECK(ok, "JS8: FROM, grid from HEARTBEAT / CQ / GRID; continuation frames skipped");
        CHECK(!pskr_valid_call("RR73") && !pskr_valid_call("FN") && !pskr_valid_call("123") && pskr_valid_call("G4ABC"), "RR73, words and numbers are not callsigns");
    }

    printf("[2] the datagram\n");
    {
        pskr_spot_t s[2] = {{"W1AW", "FN31", 7075512, -12, "FT8", 1764340000}, {"VE3XYZ", "", 14097105, -25, "WSPR", 1764340060}};
        uint8_t b[1400];
        size_t n = pskr_build(b, sizeof b, s, 2, 1, "K1ABC", "FN31PR", NULL, 42, 0xDEADBEEF, 1764340100);
        CHECK(n > 0 && n % 4 == 0 && g16(b) == 10 && g16(b + 2) == n && g32(b + 4) == 1764340100 && g32(b + 8) == 42 && g32(b + 12) == 0xDEADBEEF,
              "header: version 10, length %zu, export time, sequence 42, domain id", n);
        /* the record formats, byte for byte */
        static const uint8_t rx_tpl[] = {0x00, 0x03, 0x00, 0x24, 0x99, 0x92, 0x00, 0x03, 0x00, 0x00,
                                         0x80, 0x02, 0xFF, 0xFF, 0x00, 0x00, 0x76, 0x8F,
                                         0x80, 0x04, 0xFF, 0xFF, 0x00, 0x00, 0x76, 0x8F,
                                         0x80, 0x08, 0xFF, 0xFF, 0x00, 0x00, 0x76, 0x8F, 0x00, 0x00};
        static const uint8_t tx_tpl[] = {0x00, 0x02, 0x00, 0x3C, 0x99, 0x93, 0x00, 0x07,
                                         0x80, 0x01, 0xFF, 0xFF, 0x00, 0x00, 0x76, 0x8F,
                                         0x80, 0x05, 0x00, 0x04, 0x00, 0x00, 0x76, 0x8F,
                                         0x80, 0x06, 0x00, 0x01, 0x00, 0x00, 0x76, 0x8F,
                                         0x80, 0x0A, 0xFF, 0xFF, 0x00, 0x00, 0x76, 0x8F,
                                         0x80, 0x03, 0xFF, 0xFF, 0x00, 0x00, 0x76, 0x8F,
                                         0x80, 0x0B, 0x00, 0x01, 0x00, 0x00, 0x76, 0x8F,
                                         0x00, 0x96, 0x00, 0x04};
        CHECK(!memcmp(b + 16, rx_tpl, sizeof rx_tpl), "receiver record format: callsign, locator, software (enterprise 30351)");
        CHECK(!memcmp(b + 16 + sizeof rx_tpl, tx_tpl, sizeof tx_tpl), "sender record format: call, frequency, SNR, mode, locator, source, flowStartSeconds");
        parsed_t p = parse(b, n);
        CHECK(!p.bad && p.sets == 4 && p.rx_rec == 1 && p.tx_rec == 2, "4 sets, every one a multiple of 4 bytes (%d sets)", p.sets);
        CHECK(!strcmp(p.rcall, "K1ABC") && !strcmp(p.rgrid, "FN31PR") && !strncmp(p.sw, "QSO-Zero ", 9), "receiver: K1ABC FN31PR \"%s\"", p.sw);
        CHECK(!strcmp(p.calls[0], "W1AW") && p.freq[0] == 7075512 && p.snr[0] == -12 && !strcmp(p.modes[0], "FT8") && !strcmp(p.grids[0], "FN31")
              && p.src[0] == 1 && p.t[0] == 1764340000, "spot 1: W1AW 7075512 Hz -12 dB FT8 FN31, automatically extracted");
        CHECK(!strcmp(p.calls[1], "VE3XYZ") && p.freq[1] == 14097105 && p.snr[1] == -25 && !strcmp(p.modes[1], "WSPR") && !p.grids[1][0],
              "spot 2: VE3XYZ WSPR, no locator");
        n = pskr_build(b, sizeof b, s, 2, 0, "K1ABC", "FN31PR", "EFHW 40m", 44, 1, 1764340100);
        p = parse(b, n);
        CHECK(!p.bad && p.sets == 2 && !p.tpl_rx && !p.tpl_tx && g16(b + 16) == 0x9994, "later packets: records only (antenna variant 0x9994)");
        uint8_t small[64];
        CHECK(pskr_build(small, sizeof small, s, 2, 1, "K1ABC", "FN31PR", NULL, 0, 1, 1) == 0, "a buffer too small is refused, not overrun");
    }

    printf("[3] sending over UDP\n");
    {
        int srv = socket(AF_INET, SOCK_DGRAM, 0);
        struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
        bind(srv, (struct sockaddr *)&a, sizeof a);
        socklen_t al = sizeof a;
        getsockname(srv, (struct sockaddr *)&a, &al);
        struct timeval tv = {3, 0};
        setsockopt(srv, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        int chk_port, chk = tcp_listener(&chk_port);
        pskr_set_check("127.0.0.1", chk_port);
        pskr_start("127.0.0.1", ntohs(a.sin_port), rc, rg, NULL);
        pskr_stats_t st;
        for (int i = 0; i < 50; ++i) { pskr_get(&st); if (st.last_check > 0) break; usleep(100000); }
        CHECK(st.online, "internet check at start: online");
        long now = (long)time(NULL);
        pskr_spot_t s = {"W1AW", "FN31", 7075512, -12, "FT8", now};
        CHECK(pskr_add(&s) == 0, "W1AW queued");
        s.snr = -3; s.t = now + 15;
        CHECK(pskr_add(&s) == 1, "W1AW again 15 s later: not reported twice");
        s.freq_hz = 14075000; s.t = now + 120;
        CHECK(pskr_add(&s) == 1, "W1AW on 20 m two minutes later: still within 5 minutes, skipped");
        s.t = now + 400;
        CHECK(pskr_add(&s) == 0, "W1AW on 20 m after 5 minutes: a new band, reported");
        s.t = now + 900; s.freq_hz = 7075600;
        CHECK(pskr_add(&s) == 1, "W1AW back on 40 m within the hour: skipped");
        pskr_spot_t w = {"G4ABC", "IO91", 7040100, -22, "WSPR", now};
        pskr_add(&w);
        pskr_spot_t bad = {"RR73", "", 7074000, 0, "FT8", now};
        CHECK(pskr_add(&bad) == -1, "RR73 is never a spot");
        pskr_send_now();
        uint8_t b[1500];
        ssize_t n = recv(srv, b, sizeof b, 0);
        parsed_t p = n > 0 ? parse(b, (size_t)n) : (parsed_t){.bad = 1};
        CHECK(n > 0 && !p.bad && p.tpl_rx && p.tpl_tx && p.tx_rec == 3, "first datagram: record formats + 3 spots (%zd bytes)", n);
        CHECK(g32(b + 8) == 0, "sequence starts at 0");
        uint32_t dom = g32(b + 12);
        pskr_get(&st);
        CHECK(st.sent == 3 && st.queued == 0 && st.skipped_dupe == 3, "stats: 3 sent, 0 waiting, 3 duplicates skipped");
        int with_tpl = 0;
        for (int k = 0; k < 3; ++k) {
            pskr_spot_t x = {"", "", 7074000 + k, -10, "FT4", now};
            snprintf(x.call, sizeof x.call, "N%dXYZ", k);
            pskr_add(&x);
            pskr_send_now();
            n = recv(srv, b, sizeof b, 0);
            p = n > 0 ? parse(b, (size_t)n) : (parsed_t){.bad = 1};
            with_tpl += p.tpl_tx != 0;
            if (k == 0) CHECK(g32(b + 8) == 3 && g32(b + 12) == dom, "second datagram: sequence 3 (records before it), same domain id");
        }
        CHECK(with_tpl == 2, "record formats in the first 3 datagrams only (%d of the next 3 had them)", with_tpl);
        pskr_send_now();
        CHECK(recv(srv, b, sizeof b, MSG_DONTWAIT) < 0, "nothing queued: nothing sent");
        /* the internet goes away: nothing is kept for later */
        pskr_spot_t o1 = {"K7AAA", "", 7074100, -9, "FT8", now};
        CHECK(pskr_add(&o1) == 0, "K7AAA queued while online");
        close(chk);                                           /* the check now fails */
        pskr_send_now();
        pskr_get(&st);
        CHECK(!st.online && st.queued == 0 && recv(srv, b, sizeof b, MSG_DONTWAIT) < 0,
              "check fails: offline, the waiting spot discarded, nothing sent (%s)", st.last_error);
        pskr_spot_t o2 = {"K7BBB", "", 7074200, -9, "FT8", now};
        CHECK(pskr_add(&o2) == 2, "while offline: spots are not stored");
        chk = tcp_listener(&chk_port);                        /* back online */
        pskr_set_check("127.0.0.1", chk_port);
        pskr_send_now();
        pskr_get(&st);
        CHECK(st.online && recv(srv, b, sizeof b, MSG_DONTWAIT) < 0, "back online: nothing old is sent");
        CHECK(pskr_add(&o2) == 0, "K7BBB heard again now: queued (it was never reported)");
        pskr_send_now();
        n = recv(srv, b, sizeof b, 0);
        p = n > 0 ? parse(b, (size_t)n) : (parsed_t){.bad = 1};
        CHECK(p.tx_rec == 1 && !strcmp(p.calls[0], "K7BBB"), "only the spot heard since coming back online is sent");
        close(chk);

        str_cfg = "N0CALL";
        pskr_spot_t y = {"K9ZZZ", "", 7074000, -1, "FT8", now};
        chk = tcp_listener(&chk_port);
        pskr_set_check("127.0.0.1", chk_port);
        pskr_send_now();
        pskr_add(&y);
        pskr_send_now();
        pskr_get(&st);
        CHECK(recv(srv, b, sizeof b, MSG_DONTWAIT) < 0 && st.queued == 0, "no callsign set yet: spots are dropped, not sent");
        pskr_stop();
        close(chk);
        close(srv);
    }
    printf("[4] starting with no internet: the log says so\n");
    {
        if (log_open("/tmp/qz_psk_test.log")) { printf("  FAIL  cannot open test log\n"); return 1; }
        pskr_set_check("127.0.0.1", 1);                       /* nothing listens on port 1 */
        pskr_start("127.0.0.1", 9, rc, rg, NULL);
        pskr_stats_t st = {0};
        for (int i = 0; i < 50; ++i) { pskr_get(&st); if (st.last_check > 0) break; usleep(100000); }
        pskr_stop();
        log_close();
        FILE *f = fopen("/tmp/qz_psk_test.log", "r");
        char line[300], found[300] = "";
        while (f && fgets(line, sizeof line, f)) if (strstr(line, "PSKReporter: offline")) snprintf(found, sizeof found, "%s", line);
        if (f) fclose(f);
        found[strcspn(found, "\n")] = 0;
        CHECK(!st.online && found[0], "first check offline is logged: %s", strstr(found, "[psk]") ? strstr(found, "[psk]") : "(missing)");
        remove("/tmp/qz_psk_test.log");
    }
    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
