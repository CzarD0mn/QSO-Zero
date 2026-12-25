/* GPS on a port the user picks (uConsole: USB / serial GPS; Cardputer: the
 * Cap's UART): NMEA read through a real serial device (a pseudo-terminal)
 * at the chosen baud sets the clock and the grid, like the Cap GPS does.  */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sys/socket.h>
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

/* a stand-in gpsd: checks the WATCH request, then streams NMEA once a second;
 * after `drop_after` sentences it closes the connection (gpsd restarting) */
static int g_lsock, g_gpsd_port, g_watch_ok, g_conns;
static time_t g_gps_t0;
static void *fake_gpsd(void *arg)
{
    (void)arg;
    for (int c = 0; c < 2; ++c) {
        int s = accept(g_lsock, NULL, NULL);
        if (s < 0) return NULL;
        ++g_conns;
        char req[200] = "";
        ssize_t r = recv(s, req, sizeof req - 1, 0);
        if (r > 0 && strstr(req, "?WATCH=") && strstr(req, "\"nmea\":true")) ++g_watch_ok;
        const char *v = "{\"class\":\"VERSION\",\"release\":\"3.25\"}\r\n";
        send(s, v, strlen(v), MSG_NOSIGNAL);
        for (int i = 0; i < 3; ++i) {
            char l[160];
            rmc(g_gps_t0 + c * 10 + i, l, sizeof l);
            send(s, l, strlen(l), MSG_NOSIGNAL);
            struct timespec ts = {1, 0};
            nanosleep(&ts, NULL);
        }
        close(s);                                        /* gpsd goes away */
    }
    return NULL;
}

/* a stand-in gpsd with two GPS units: answers ?DEVICES, then records the WATCH */
static char g_watch2[256];
static void *fake_gpsd2(void *arg)
{
    (void)arg;
    for (int c = 0; c < 2; ++c) {
        int s = accept(g_lsock, NULL, NULL);
        if (s < 0) return NULL;
        char req[256] = "";
        ssize_t r = recv(s, req, sizeof req - 1, 0);
        if (r > 0 && strstr(req, "?DEVICES")) {
            const char *dv = "{\"class\":\"VERSION\",\"release\":\"3.25\"}\r\n"
                             "{\"class\":\"DEVICES\",\"devices\":[{\"class\":\"DEVICE\",\"path\":\"/dev/ttyAMA0\",\"driver\":\"NMEA0183\"},"
                             "{\"class\":\"DEVICE\",\"path\":\"/dev/ttyACM3\",\"driver\":\"u-blox\"}]}\r\n";
            send(s, dv, strlen(dv), MSG_NOSIGNAL);
        } else if (r > 0) {
            snprintf(g_watch2, sizeof g_watch2, "%s", req);
            g_watch2[strcspn(g_watch2, "\n")] = 0;
            struct timespec w = {1, 0};
            nanosleep(&w, NULL);
        }
        close(s);
    }
    return NULL;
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
    CHECK(gps_start("/dev/nonexistent-gps", 9600, 50) != 0 && strstr(gps_error(), "not there"),
          "a port that isn't there is reported, with the reason: \"%s\"", gps_error());

    printf("[1b] silent or unreadable GPS, and the cap's power switch\n");
    {
        gps_quiet_s = 1;
        struct timespec w = {1, 300000000};
        CHECK(gps_start(slave, 9600, 50) == 0 && gps_data() == GPS_DATA_OK, "just opened: no complaint yet");
        nanosleep(&w, NULL);
        CHECK(gps_data() == GPS_DATA_NONE, "nothing from the port: no data");
        for (int i = 0; i < 4; ++i) { if (write(m, "\xf8\x80\x78junk\n", 8) < 0) break; nanosleep(&(struct timespec){0, 400000000}, NULL); }
        CHECK(gps_data() == GPS_DATA_BAD, "bytes that aren't NMEA: unreadable (wrong baud)");
        char l[160];
        rmc(time(NULL) + 3600, l, sizeof l);
        if (write(m, l, strlen(l)) < 0) ++fails;
        nanosleep(&(struct timespec){0, 300000000}, NULL);
        gps_get(&g);
        CHECK(gps_data() == GPS_DATA_OK && g.fix, "a good sentence: data, and a fix");
        nanosleep(&w, NULL); nanosleep(&(struct timespec){0, 400000000}, NULL);
        gps_get(&g);
        CHECK(gps_data() == GPS_DATA_NONE && !g.fix, "silent again: no data, and the old fix dropped");
        gps_stop();
        CHECK(gps_data() == GPS_DATA_OK, "GPS off: no complaint");
        gps_quiet_s = 15;

        char sw[] = "/tmp/qso-gps-swXXXXXX", b[8] = "";
        int fd = mkstemp(sw);
        if (fd >= 0 && write(fd, "0\n", 2) == 2) {
            CHECK(gps_power_on(sw) == 1 && pread(fd, b, 1, 0) == 1 && b[0] == '1', "cap's power off: switched on");
            CHECK(gps_power_on(sw) == 0, "on already: left alone");
            if (pwrite(fd, "255", 3, 0) == 3) CHECK(gps_power_on(sw) == 0 && pread(fd, b, 3, 0) == 3 && !strncmp(b, "255", 3), "on, read as 255: left alone");
            close(fd);
            unlink(sw);
        }
        CHECK(gps_power_on("/nonexistent/brightness") == -1, "no such switch: says so");
    }
    close(m);

    printf("[2] shared through gpsd (Meshtastic, Pat ... keep the GPS too)\n");
    {
        g_lsock = socket(AF_INET, SOCK_STREAM, 0);
        int one = 1;
        setsockopt(g_lsock, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
        bind(g_lsock, (struct sockaddr *)&a, sizeof a);
        socklen_t al = sizeof a;
        getsockname(g_lsock, (struct sockaddr *)&a, &al);
        g_gpsd_port = ntohs(a.sin_port);
        listen(g_lsock, 4);
        g_gps_t0 = time(NULL) + 3600;                     /* the same receiver time as [1] */
        pthread_t t;
        pthread_create(&t, NULL, fake_gpsd, NULL);
        char dev[64];
        snprintf(dev, sizeof dev, "gpsd:127.0.0.1:%d", g_gpsd_port);
        CHECK(gps_start(dev, 0, 50) == 0, "connected to gpsd (%s)", dev);
        double age0 = clk_age();                          /* since [1]'s last sample */
        struct timespec ts = {2, 200000000};
        nanosleep(&ts, NULL);
        gps_state_t g;
        gps_get(&g);
        double off = clk_offset(), age = clk_age();
        CHECK(g_watch_ok >= 1, "asked gpsd for raw NMEA (?WATCH nmea:true)");
        CHECK(g.fix && !strncmp(g.grid, "FN31", 4), "fix and grid %s through gpsd (its JSON lines ignored)", g.grid);
        CHECK(age < 1.5 && age < age0 && fabs(off - 3600) < 1.5, "gpsd's sentences keep the clock on GPS time (last sample %.1f s ago, offset %+.2f s)", age, off);
        for (int i = 0; i < 12 && g_conns < 2; ++i) { struct timespec w = {1, 0}; nanosleep(&w, NULL); }
        struct timespec w2 = {2, 0};
        nanosleep(&w2, NULL);
        CHECK(g_conns == 2 && g_watch_ok == 2, "gpsd restarted: reconnected and asked again (%d connections)", g_conns);
        gps_stop();
        pthread_join(t, NULL);
        close(g_lsock);
        CHECK(gps_start("gpsd:127.0.0.1:1", 0, 50) != 0 && strstr(gps_error(), "gpsd not answering"),
              "no gpsd listening: reported, not hung on (\"%s\")", gps_error());
    }

    printf("[3] gpsd reading two GPS units: list them, follow just one\n");
    {
        int ls = socket(AF_INET, SOCK_STREAM, 0), one = 1;
        setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(2947), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
        if (bind(ls, (struct sockaddr *)&a, sizeof a) || listen(ls, 4)) { printf("  skip  port 2947 busy here\n"); goto done; }
        g_lsock = ls;
        pthread_t t;
        pthread_create(&t, NULL, fake_gpsd2, NULL);
        char p[6][64], d[6][32];
        int n = gps_gpsd_devices(p, d, 6);
        CHECK(n == 2 && !strcmp(p[0], "/dev/ttyAMA0") && !strcmp(p[1], "/dev/ttyACM3") && !strcmp(d[1], "u-blox"),
              "gpsd's GPS units listed: %d (%s, %s %s)", n, n > 0 ? p[0] : "", n > 1 ? p[1] : "", n > 1 ? d[1] : "");
        CHECK(gps_start("gpsd:/dev/ttyACM3", 0, 50) == 0, "following only /dev/ttyACM3 through gpsd");
        struct timespec w = {1, 500000000};
        nanosleep(&w, NULL);
        CHECK(strstr(g_watch2, "\"device\":\"/dev/ttyACM3\"") != NULL, "asked gpsd for that GPS only: %s", g_watch2);
        gps_stop();
        pthread_join(t, NULL);
        close(ls);
    }
done:
    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
