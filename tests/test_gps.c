/* GPS on a port the user picks (uConsole: USB / serial GPS; Cardputer: the
 * Cap's UART): NMEA read through a real serial device (a pseudo-terminal)
 * at the chosen baud sets the clock and the grid, like the Cap GPS does.  */
#define _GNU_SOURCE
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "core/clock.h"
#include "gps/gps.h"

static int fails;
#define CHECK(c, ...) do { int ok_ = (c); printf(ok_ ? "  ok    " : "  FAIL  "); printf(__VA_ARGS__); printf("\n"); if (!ok_) ++fails; } while (0)

/* "$GPRMC,...*CS\r\n" for this UTC time, valid fix at 41.7140 N 72.7270 W (FN31) */
static void rmc(time_t t, char *out, size_t n)
{
    struct tm tm;
    gmtime_r(&t, &tm);
    char body[120];
    snprintf(body, sizeof body, "GPRMC,%02d%02d%02d.00,A,4142.840,N,07243.620,W,0.0,0.0,%02d%02d%02d,,,A",
             tm.tm_hour, tm.tm_min, tm.tm_sec, tm.tm_mday, tm.tm_mon + 1, tm.tm_year % 100);
    unsigned cs = 0;
    for (const char *p = body; *p; ++p) cs ^= (unsigned char)*p;
    snprintf(out, n, "$%s*%02X\r\n", body, cs);
}

int main(void)
{
    clk_init();
    printf("[1] a USB / serial GPS at 9600 baud (through a pseudo-terminal)\n");
    int m = posix_openpt(O_RDWR | O_NOCTTY);
    if (m < 0 || grantpt(m) || unlockpt(m)) { printf("  skip  no pseudo-terminals here\n"); return 0; }
    const char *slave = ptsname(m);
    CHECK(gps_start(slave, 9600, 50) == 0, "opened %s at 9600 baud", slave);
    /* a receiver whose idea of UTC is 1 hour ahead of the system clock: if the
     * clock follows it, GPS time is being used */
    time_t gps_t = time(NULL) + 3600;
    for (int i = 0; i < 4; ++i) {
        char l[160];
        rmc(gps_t + i, l, sizeof l);
        if (write(m, l, strlen(l)) < 0) break;
        struct timespec ts = {1, 0};
        nanosleep(&ts, NULL);                                /* one burst per second, as receivers send */
    }
    gps_state_t g;
    gps_get(&g);
    CHECK(g.fix && g.time_valid && !strncmp(g.grid, "FN31", 4), "fix, valid time, grid %s", g.grid);
    double off = clk_offset();
    CHECK(clk_source() == CLK_GPS && fabs(off - 3600) < 1.5, "the clock follows GPS time (offset %+.2f s from the system clock)", off);
    gps_stop();
    gps_get(&g);
    CHECK(!g.fix && !g.time_valid, "GPS off (port changed): no stale fix left behind");
    CHECK(gps_start("/dev/nonexistent-gps", 9600, 50) != 0, "a port that isn't there is reported, not hung on");
    close(m);
    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
