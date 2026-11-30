/* QSO-Zero - NMEA GPS reader. Feeds the disciplined clock and the Maidenhead
 * grid. Cardputer Zero: the Cap LoRa-1262 / LoRa868 GPS (ATGM336H, UART
 * 115200 8N1 on /dev/serial0). uConsole: any USB or serial NMEA GPS, port and
 * baud chosen in Setup (4800 / 9600 / 19200 / 38400 / 57600 / 115200). */
#ifndef QSOZERO_GPS_H
#define QSOZERO_GPS_H

typedef struct {
    int    fix;          /* 0 none, 1 2D/3D */
    int    sats;
    double lat, lon;
    char   grid[7];      /* 6-char Maidenhead */
    double last_utc;     /* last GPS time seen */
    int    time_valid;
} gps_state_t;

/* Start the reader thread. latency_ms is the typical delay between the UTC
 * second edge and the first byte of the NMEA burst (ATGM336H ~ 30-80 ms). */
/* dev "gpsd": read through gpsd on 127.0.0.1:2947 (every GPS it reads),
 * "gpsd:/dev/ttyACM3" (only that GPS), or "gpsd:host:port"; the GPS stays
 * shared with other programs, and baud is not used. */
int  gps_start(const char *dev, int baud, int latency_ms);
void gps_stop(void);
const char *gps_error(void);          /* why the last gps_start failed (busy, permission ...) */
/* GPS units gpsd is reading now (paths like /dev/ttyACM3, driver names);
 * dev "gpsd:/dev/ttyACM3" then follows just that one. Returns the count. */
int  gps_gpsd_devices(char paths[][64], char drivers[][32], int max);
void gps_get(gps_state_t *out);

/* Exposed for tests: feed one NMEA line with its burst-start timestamp. */
void gps_feed_line(const char *line, double mono_burst_start);
void latlon_to_grid(double lat, double lon, char out[7]);

#endif
