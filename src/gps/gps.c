#include "gps.h"
#include "core/log.h"
#include "core/clock.h"
#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <sys/socket.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

static pthread_t       g_thr;
static volatile int    g_run;
static int             g_fd = -1;
static double          g_latency = 0.05;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static gps_state_t     g_st;
static int             g_burst_used;   /* only one time sample per burst */
static char            g_gpsd[96];     /* "host:port" when reading through gpsd, else "" */
static char            g_gpsd_dev[96]; /* gpsd: only this GPS's sentences ("" = all) */
static char            g_err[128];     /* why the last gps_start failed */

static double          g_rx_at, g_ok_at; /* when the last byte / the last good sentence came (or the reader started) */
static int             g_cap;          /* reading the cap's GPS: its power is ours to switch on */
double                 gps_quiet_s = 15;

#define CAP_PORT  "/dev/serial0"
#define CAP_POWER "/sys/class/leds/ext_5v_out/brightness"

const char *gps_error(void) { return g_err; }

gps_data_t gps_data(void)
{
    pthread_mutex_lock(&g_lock);
    double now = clk_mono(), rx = now - g_rx_at, ok = now - g_ok_at;
    pthread_mutex_unlock(&g_lock);
    return !g_run ? GPS_DATA_OK : rx > gps_quiet_s ? GPS_DATA_NONE : ok > gps_quiet_s ? GPS_DATA_BAD : GPS_DATA_OK;
}

int gps_power_on(const char *sw)
{
    char b[16] = "";
    int fd = open(sw, O_RDONLY);
    if (fd < 0) return errno == EACCES ? -2 : -1;
    ssize_t r = read(fd, b, sizeof b - 1);
    close(fd);
    if (r > 0 && atoi(b) > 0) return 0;
    fd = open(sw, O_WRONLY);
    if (fd < 0) return -2;
    r = write(fd, "1", 1);
    close(fd);
    return r == 1 ? 1 : -2;
}

/* is this the cap's port, by any of its names (/dev/serial0, /dev/ttyS0, gpsd:/dev/ttyS0)? */
static int is_cap_port(const char *dev)
{
#ifdef QSOZERO_UCONSOLE
    (void)dev;
    return 0;
#else
    char a[PATH_MAX], b[PATH_MAX];
    if (!strncmp(dev, "gpsd:/", 6)) dev += 5;
    return realpath(dev, a) && realpath(CAP_PORT, b) && !strcmp(a, b);
#endif
}

static void cap_power(const char *when)
{
    static int said;
    int p = gps_power_on(CAP_POWER);
    if (p == 1) qlog("gps", "cap's 5 V power was off%s: switched on", when);
    else if (p == -2 && !said) { said = 1; qlog("gps", "cap's 5 V power is off and can't be switched on (%s: not in the gpio group, or reboot needed)", CAP_POWER); }
}

void latlon_to_grid(double lat, double lon, char g[7])
{
    double x = lon + 180.0, y = lat + 90.0;
    if (x < 0) x = 0;
    if (x >= 360) x = 359.9999;
    if (y < 0) y = 0;
    if (y >= 180) y = 179.9999;
    g[0] = 'A' + (int)(x / 20); g[1] = 'A' + (int)(y / 10);
    g[2] = '0' + (int)fmod(x / 2, 10); g[3] = '0' + (int)fmod(y, 10);
    g[4] = 'a' + (int)fmod(x * 12, 24); g[5] = 'a' + (int)fmod(y * 24, 24);
    g[6] = 0;
}

static int nmea_checksum_ok(const char *s)
{
    if (*s != '$') return 0;
    const char *star = strchr(s, '*');
    if (!star) return 0;
    unsigned cs = 0;
    for (const char *p = s + 1; p < star; ++p) cs ^= (unsigned char)*p;
    return (unsigned)strtoul(star + 1, NULL, 16) == cs;
}

/* split comma fields in place */
static int fields(char *s, char **f, int max)
{
    int n = 0;
    f[n++] = s;
    for (char *p = s; *p && n < max; ++p)
        if (*p == ',' || *p == '*') { *p = 0; f[n++] = p + 1; }
    return n;
}

static double nmea_deg(const char *v, const char *hemi)
{
    if (!*v) return NAN;
    double d = atof(v);
    int deg = (int)(d / 100);
    double r = deg + (d - deg * 100) / 60.0;
    if (*hemi == 'S' || *hemi == 'W') r = -r;
    return r;
}

static time_t utc_mktime(int y, int mo, int d, int h, int mi, int s)
{
    struct tm tm = {0};
    tm.tm_year = y - 1900; tm.tm_mon = mo - 1; tm.tm_mday = d;
    tm.tm_hour = h; tm.tm_min = mi; tm.tm_sec = s;
    return timegm(&tm);
}

void gps_feed_line(const char *line, double burst_start)
{
    if (!nmea_checksum_ok(line)) return;
    char buf[128];
    snprintf(buf, sizeof buf, "%s", line + 1);
    char *f[24];
    int n = fields(buf, f, 24);
    const char *type = f[0] + 2;   /* skip talker GP/GN/BD */
    pthread_mutex_lock(&g_lock);
    g_ok_at = clk_mono();
    if (!strcmp(type, "RMC") && n >= 10) {
        /* hhmmss.ss, A/V, lat, N, lon, E, sog, cog, ddmmyy */
        int valid = f[2][0] == 'A';
        if (strlen(f[1]) >= 6 && strlen(f[9]) == 6) {
            int hh = (f[1][0] - '0') * 10 + f[1][1] - '0', mm = (f[1][2] - '0') * 10 + f[1][3] - '0';
            int ss = (f[1][4] - '0') * 10 + f[1][5] - '0';
            double frac = strlen(f[1]) > 6 ? atof(f[1] + 6) : 0.0;
            int dd = (f[9][0] - '0') * 10 + f[9][1] - '0', mo = (f[9][2] - '0') * 10 + f[9][3] - '0';
            int yy = 2000 + (f[9][4] - '0') * 10 + f[9][5] - '0';
            double utc = (double)utc_mktime(yy, mo, dd, hh, mm, ss) + frac;
            g_st.last_utc = utc;
            g_st.time_valid = valid;
            /* time is usable once the receiver reports a valid fix */
            if (valid && !g_burst_used && burst_start > 0) {
                g_burst_used = 1;
                pthread_mutex_unlock(&g_lock);
                clk_gps_sample(utc, burst_start - g_latency);
                pthread_mutex_lock(&g_lock);
            }
        }
        if (valid) {
            double la = nmea_deg(f[3], f[4]), lo = nmea_deg(f[5], f[6]);
            if (!isnan(la) && !isnan(lo)) {
                g_st.lat = la; g_st.lon = lo; g_st.fix = 1;
                latlon_to_grid(la, lo, g_st.grid);
            }
        } else g_st.fix = 0;
    } else if (!strcmp(type, "GGA") && n >= 8) {
        g_st.sats = atoi(f[7]);
    }
    pthread_mutex_unlock(&g_lock);
}

static int open_serial(const char *dev, int baud)
{
    int fd = open(dev, O_RDONLY | O_NOCTTY | O_NONBLOCK);
    if (fd < 0) {
        int e = errno;
        snprintf(g_err, sizeof g_err, "%s", e == EBUSY ? "in use by another program (gpsd? try GPS port: gpsd)"
                                         : e == EACCES ? "permission denied (dialout group?)"
                                         : e == ENOENT ? "not there (unplugged?)" : strerror(e));
        return -1;
    }
    struct termios t;
    tcgetattr(fd, &t);
    cfmakeraw(&t);
    speed_t sp = baud == 4800 ? B4800 : baud == 9600 ? B9600 : baud == 19200 ? B19200 : baud == 38400 ? B38400
               : baud == 57600 ? B57600 : B115200;
    cfsetispeed(&t, sp);
    cfsetospeed(&t, sp);
    t.c_cflag |= CLOCAL | CREAD;
    tcsetattr(fd, TCSANOW, &t);
    tcflush(fd, TCIFLUSH);
    return fd;
}

/* gpsd: the GPS shared with other programs (Meshtastic, Pat, ...). gpsd owns
 * the serial port; we ask it for the raw NMEA sentences ("nmea":true), which
 * go through the same parser and clock discipline as a serial GPS. */
static int gpsd_connect(const char *hostport)
{
    char host[80] = "127.0.0.1", port[16] = "2947";
    if (*hostport) {
        const char *c = strrchr(hostport, ':');
        if (c) { snprintf(host, sizeof host, "%.*s", (int)(c - hostport), hostport); snprintf(port, sizeof port, "%s", c + 1); }
        else snprintf(host, sizeof host, "%s", hostport);
    }
    struct addrinfo hint = {.ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM}, *res;
    if (getaddrinfo(host, port, &hint, &res)) return -1;
    int fd = -1;
    for (struct addrinfo *ai = res; ai && fd < 0; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype, 0);
        if (fd >= 0 && connect(fd, ai->ai_addr, ai->ai_addrlen)) { close(fd); fd = -1; }
    }
    freeaddrinfo(res);
    if (fd < 0) return -1;
    char w[200];
    if (g_gpsd_dev[0]) snprintf(w, sizeof w, "?WATCH={\"enable\":true,\"nmea\":true,\"device\":\"%s\"};\n", g_gpsd_dev);
    else snprintf(w, sizeof w, "?WATCH={\"enable\":true,\"nmea\":true};\n");
    if (write(fd, w, strlen(w)) != (ssize_t)strlen(w)) { close(fd); return -1; }
    fcntl(fd, F_SETFL, O_NONBLOCK);
    return fd;
}

static void *gps_thread(void *arg)
{
    (void)arg;
    char line[160];
    size_t ll = 0;
    double burst = 0, last_byte = 0, retry_at = 0, power_at = clk_mono();
    while (g_run) {
        if (gps_data() == GPS_DATA_NONE) {               /* silent: the last fix no longer stands */
            pthread_mutex_lock(&g_lock);
            g_st.fix = g_st.time_valid = g_st.sats = 0;
            pthread_mutex_unlock(&g_lock);
            if (g_cap && clk_mono() - power_at > 2 * gps_quiet_s) { power_at = clk_mono(); cap_power(" again"); }
        }
        if (g_fd < 0) {                                  /* gpsd went away: reconnect every 5 s */
            if (clk_mono() < retry_at) { usleep(200000); continue; }
            g_fd = gpsd_connect(g_gpsd);
            if (g_fd < 0) { retry_at = clk_mono() + 5; continue; }
            qlog("gps", "gpsd %s: connected again", g_gpsd[0] ? g_gpsd : "127.0.0.1:2947");
        }
        struct pollfd p = {.fd = g_fd, .events = POLLIN};
        if (poll(&p, 1, 200) <= 0) continue;
        char buf[256];
        ssize_t r = read(g_fd, buf, sizeof buf);
        double now = clk_mono();
        if (r == 0 && g_gpsd[0] && g_fd >= 0) {          /* gpsd closed the connection */
            qlog("gps", "gpsd closed the connection - retrying");
            close(g_fd);
            g_fd = -1;
            retry_at = clk_mono() + 5;
            ll = 0;
            continue;
        }
        if (r <= 0) continue;
        /* A gap of >300 ms means this read starts a new once-per-second burst. */
        if (now - last_byte > 0.3) { burst = now; g_burst_used = 0; }
        last_byte = now;
        pthread_mutex_lock(&g_lock);
        g_rx_at = now;
        pthread_mutex_unlock(&g_lock);
        for (ssize_t i = 0; i < r; ++i) {
            char c = buf[i];
            if (c == '\n' || c == '\r') {
                if (ll) { line[ll] = 0; gps_feed_line(line, burst); ll = 0; }
            } else if (ll < sizeof line - 1) line[ll++] = c;
        }
    }
    return NULL;
}

int gps_start(const char *dev, int baud, int latency_ms)
{
    g_latency = latency_ms / 1000.0;
    g_err[0] = 0;
    g_rx_at = g_ok_at = clk_mono();
    g_cap = is_cap_port(dev);
    if (g_cap) cap_power("");
    if (!strncmp(dev, "gpsd", 4) && (dev[4] == 0 || dev[4] == ':')) {
        /* "gpsd" (every GPS gpsd reads), "gpsd:/dev/ttyACM3" (just that one),
         * or "gpsd:host:port" (another gpsd) */
        g_gpsd_dev[0] = 0;
        if (dev[4] == ':' && dev[5] == '/') { snprintf(g_gpsd_dev, sizeof g_gpsd_dev, "%s", dev + 5); snprintf(g_gpsd, sizeof g_gpsd, "127.0.0.1:2947"); }
        else snprintf(g_gpsd, sizeof g_gpsd, "%s", dev[4] == ':' ? dev + 5 : "127.0.0.1:2947");
        g_fd = gpsd_connect(g_gpsd);
        if (g_fd < 0) {
            snprintf(g_err, sizeof g_err, "gpsd not answering on %s (is gpsd running?)", g_gpsd);
            qlog("gps", "%s", g_err);
            return -1;
        }
        qlog("gps", "reading NMEA from gpsd at %s%s%s (the GPS stays shared with other programs)", g_gpsd,
             g_gpsd_dev[0] ? ", only " : "", g_gpsd_dev);
        g_run = 1;
        if (pthread_create(&g_thr, NULL, gps_thread, NULL)) { close(g_fd); g_fd = -1; return -1; }
        return 0;
    }
    g_gpsd[0] = 0;
    g_fd = open_serial(dev, baud);
    if (g_fd < 0) { qlog("gps", "cannot open %s at %d baud: %s", dev, baud, g_err); return -1; }
    qlog("gps", "reading %s at %d baud", dev, baud);
    g_run = 1;
    if (pthread_create(&g_thr, NULL, gps_thread, NULL)) { close(g_fd); g_fd = -1; return -1; }
    return 0;
}

void gps_stop(void)
{
    if (!g_run) return;
    g_run = 0;
    pthread_join(g_thr, NULL);
    if (g_fd >= 0) close(g_fd);
    g_fd = -1;
    pthread_mutex_lock(&g_lock);
    memset(&g_st, 0, sizeof g_st);                       /* no fix until the next receiver says so */
    pthread_mutex_unlock(&g_lock);
}

/* the GPS units gpsd is reading right now (?DEVICES); short timeout, for Setup */
int gps_gpsd_devices(char paths[][64], char drivers[][32], int max)
{
    int fd = -1, n = 0;
    struct addrinfo hint = {.ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM}, *res;
    if (getaddrinfo("127.0.0.1", "2947", &hint, &res)) return 0;
    fd = socket(res->ai_family, res->ai_socktype, 0);
    if (fd >= 0) {
        fcntl(fd, F_SETFL, O_NONBLOCK);
        if (connect(fd, res->ai_addr, res->ai_addrlen) && errno != EINPROGRESS) { close(fd); fd = -1; }
    }
    freeaddrinfo(res);
    if (fd < 0) return 0;
    struct pollfd p = {.fd = fd, .events = POLLOUT};
    if (poll(&p, 1, 300) != 1) { close(fd); return 0; }
    const char *q = "?DEVICES;\n";
    if (write(fd, q, strlen(q)) != (ssize_t)strlen(q)) { close(fd); return 0; }
    char buf[4096];
    size_t got = 0;
    double t0 = clk_mono();
    while (got < sizeof buf - 1 && clk_mono() - t0 < 0.6) {
        p = (struct pollfd){.fd = fd, .events = POLLIN};
        if (poll(&p, 1, 100) != 1) continue;
        ssize_t r = read(fd, buf + got, sizeof buf - 1 - got);
        if (r <= 0) break;
        got += (size_t)r;
        buf[got] = 0;
        if (strstr(buf, "\"class\":\"DEVICES\"") && strstr(strstr(buf, "\"class\":\"DEVICES\""), "]}")) break;
    }
    close(fd);
    buf[got] = 0;
    const char *d = strstr(buf, "\"class\":\"DEVICES\"");
    for (const char *s = d; s && n < max && (s = strstr(s, "\"path\":\"")); ) {
        s += 8;
        size_t l = strcspn(s, "\"");
        snprintf(paths[n], 64, "%.*s", (int)(l < 63 ? l : 63), s);
        drivers[n][0] = 0;
        const char *e = strchr(s, '}'), *dr = strstr(s, "\"driver\":\"");
        if (dr && (!e || dr < e)) { dr += 10; size_t dl = strcspn(dr, "\""); snprintf(drivers[n], 32, "%.*s", (int)(dl < 31 ? dl : 31), dr); }
        ++n;
        s += l;
    }
    return n;
}

void gps_get(gps_state_t *out)
{
    pthread_mutex_lock(&g_lock);
    *out = g_st;
    pthread_mutex_unlock(&g_lock);
}
