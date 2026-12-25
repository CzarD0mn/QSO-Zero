#include "config.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>

void config_defaults(config_t *c)
{
    memset(c, 0, sizeof *c);
    strcpy(c->callsign, "N0CALL");
    strcpy(c->grid, "FN42");
    c->auto_grid = 1;
    strcpy(c->radio, "qmx");
    c->spawn_rigctld = 1;
    c->tx_level = 0.5f;
#ifdef QSOZERO_UCONSOLE
    c->gps_device[0] = 0;                 /* uConsole: none until chosen in Setup > GPS port */
    c->gps_baud = 9600;                   /* the usual rate for USB / serial NMEA GPS receivers */
#else
    strcpy(c->gps_device, "/dev/serial0"); /* Cap LoRa-1262 / LoRa868 GPS (ATGM336H) */
    c->gps_baud = 115200;
#endif
    c->gps_latency_ms = 50;
    strcpy(c->display, "auto");
    strcpy(c->keyboard, "auto");
    strcpy(c->jsc_path, "/usr/share/qso-zero/js8.jsc");
    c->wspr_dbm = 37;
    c->wspr_tx_pct = 20;
    c->js8_submode = 0;
    c->rx_offset = 1500;
    c->tx_offset = 1500;
    const char *home = getenv("HOME");
    if (!home || !*home) { struct passwd *pw = getpwuid(getuid()); home = pw && pw->pw_dir ? pw->pw_dir : "/tmp"; }
    snprintf(c->log_path, sizeof c->log_path, "%s/qso-zero/qso-zero.adi", home);   /* ADIF log; folder made on demand */
    c->js8_autoreply = 0;
    c->js8_hb_ack = 0;
    snprintf(c->inbox_path, sizeof c->inbox_path, "%s/qso-zero/js8/qso-zero-inbox.txt", home);   /* JS8 MSG inbox; folder made on demand */
    c->wspr_rx = 1;
    c->auto_qsy = 1;
    c->audio_in_level = c->audio_out_level = -1;
    c->wsprnet_upload = 1;
    strcpy(c->wsprnet_host, "wsprnet.org");
    c->pskreporter = 1;
    strcpy(c->pskreporter_host, "report.pskreporter.info");
    c->pskreporter_port = 4739;
    c->bcn_scan = 1;
    c->bcn_dwell = 3;
    c->bcn_cw = 1;
    c->bcn_pitch = 700;
    c->bcn_min_snr = 3;
    c->bcn_lines = 1;
    c->bcn_log = 1;
}

const char *config_default_path(void)
{
    static char p[256];
    const char *home = getenv("HOME");
    snprintf(p, sizeof p, "%s/.config/qso-zero.conf", home ? home : "/root");
    return p;
}

static char *trim(char *s)
{
    while (isspace((unsigned char)*s)) ++s;
    size_t n = strlen(s);
    while (n && isspace((unsigned char)s[n - 1])) s[--n] = 0;
    return s;
}

#define STR(k, f) else if (!strcmp(key, k)) snprintf(c->f, sizeof c->f, "%s", val)
#define INT(k, f) else if (!strcmp(key, k)) c->f = atoi(val)
#define FLT(k, f) else if (!strcmp(key, k)) c->f = (float)atof(val)

int config_load(config_t *c, const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        /* strip inline comments: '#' at line start or preceded by whitespace */
        for (char *h = line; *h; ++h)
            if (*h == '#' && (h == line || isspace((unsigned char)h[-1]))) { *h = 0; break; }
        char *s = trim(line);
        if (!*s || *s == ';' || *s == '[') continue;
        char *eq = strchr(s, '=');
        if (!eq) continue;
        *eq = 0;
        char *key = trim(s), *val = trim(eq + 1);
        if (0) {}
        STR("callsign", callsign); STR("grid", grid); INT("auto_grid", auto_grid);
        STR("radio", radio); STR("rig_device", rig_device); INT("rig_baud", rig_baud);
        STR("ptt", ptt); STR("ptt_device", ptt_device); INT("spawn_rigctld", spawn_rigctld);
        STR("audio_in", audio_in); STR("audio_out", audio_out); FLT("tx_level", tx_level);
        STR("gps_device", gps_device); INT("gps_baud", gps_baud); INT("gps_latency_ms", gps_latency_ms);
        STR("display", display); STR("keyboard", keyboard); STR("jsc_path", jsc_path);
        INT("wspr_dbm", wspr_dbm); INT("wspr_tx_pct", wspr_tx_pct); INT("js8_submode", js8_submode);
        INT("auto_qsy", auto_qsy); INT("audio_in_level", audio_in_level); INT("audio_out_level", audio_out_level); STR("bands", bands);
        INT("rx_offset", rx_offset); INT("tx_offset", tx_offset); STR("log_path", log_path);
        INT("ghostnet", ghostnet); STR("cq_mod", cq_mod); INT("cq_only", cq_only); INT("js8_autoreply", js8_autoreply); INT("js8_hb_ack", js8_hb_ack);
        STR("js8_info", js8_info); STR("js8_status", js8_status); STR("inbox_path", inbox_path);
        INT("wspr_rx", wspr_rx); INT("wsprnet_upload", wsprnet_upload); STR("wsprnet_host", wsprnet_host);
        INT("pskreporter", pskreporter); STR("pskreporter_host", pskreporter_host); INT("pskreporter_port", pskreporter_port);
        STR("pskreporter_antenna", pskreporter_antenna);
        INT("bcn_scan", bcn_scan); INT("bcn_dwell", bcn_dwell); INT("bcn_pitch", bcn_pitch); INT("bcn_cw", bcn_cw);
        INT("bcn_min_snr", bcn_min_snr); INT("bcn_lines", bcn_lines); INT("bcn_log", bcn_log);
    }
    fclose(f);
    if (c->bcn_dwell < 3 || c->bcn_dwell > 60) c->bcn_dwell = 3;
    if (c->bcn_pitch < 300 || c->bcn_pitch > 1500) c->bcn_pitch = 700;
    if (c->bcn_min_snr < 0 || c->bcn_min_snr > 20) c->bcn_min_snr = 3;
    for (char *p = c->callsign; *p; ++p) *p = (char)toupper((unsigned char)*p);
    {   /* settings saved before the inbox moved into ~/qso-zero/js8/ carry the
         * previous default: use the current default instead */
        config_t def;
        config_defaults(&def);
        char prev[200];
        size_t n = strlen(def.inbox_path) - strlen("/qso-zero/js8/qso-zero-inbox.txt");
        snprintf(prev, sizeof prev, "%.*s/qso-zero-inbox.txt", (int)n, def.inbox_path);
        if (!strcmp(c->inbox_path, prev)) snprintf(c->inbox_path, sizeof c->inbox_path, "%s", def.inbox_path);
    }
    return 0;
}

int config_save(const config_t *c, const char *path)
{
    char dir[256];
    snprintf(dir, sizeof dir, "%s", path);
    char *sl = strrchr(dir, '/');
    if (sl) { *sl = 0; mkdir(dir, 0755); }
    FILE *f = fopen(path, "w");
    if (!f) return -1;
    fprintf(f, "# QSO-Zero configuration\n");
    fprintf(f, "callsign = %s\ngrid = %s\nauto_grid = %d\n", c->callsign, c->grid, c->auto_grid);
    fprintf(f, "\n# radio: qmx | qmxplus | g90 | x6100 | x6200 | ic705 | ft891\nradio = %s\n", c->radio);
    fprintf(f, "rig_device = %s\nrig_baud = %d\nptt = %s\nptt_device = %s\nspawn_rigctld = %d\n",
            c->rig_device, c->rig_baud, c->ptt, c->ptt_device, c->spawn_rigctld);
    fprintf(f, "\n# blank = auto-detect from the radio profile\naudio_in = %s\naudio_out = %s\ntx_level = %.2f\n",
            c->audio_in, c->audio_out, c->tx_level);
    fprintf(f, "\ngps_device = %s\ngps_baud = %d\ngps_latency_ms = %d\n", c->gps_device, c->gps_baud, c->gps_latency_ms);
    fprintf(f, "\ndisplay = %s\nkeyboard = %s\njsc_path = %s\n", c->display, c->keyboard, c->jsc_path);
    fprintf(f, "\nwspr_dbm = %d\nwspr_tx_pct = %d\njs8_submode = %d\nrx_offset = %d\ntx_offset = %d\n",
            c->wspr_dbm, c->wspr_tx_pct, c->js8_submode, c->rx_offset, c->tx_offset);
    {   /* only a custom log location is saved; the default stays ~/qso-zero/qso-zero.adi */
        config_t def;
        config_defaults(&def);
        if (strcmp(c->log_path, def.log_path)) fprintf(f, "log_path = %s\n", c->log_path);
    }
    fprintf(f, "\n# FT8 CQ modifier (CQ POTA ...): 1-4 letters or 3 digits, blank for plain CQ\ncq_mod = %s\n", c->cq_mod);
    fprintf(f, "\n# FT8/FT4: show only CQ calls in the decode list (/cqonly)\ncq_only = %d\n", c->cq_only);
    fprintf(f, "\n# GHOSTNET: JS8 on 3.575 / 7.107 / 14.107 MHz USB-D instead of the usual JS8 frequencies\nghostnet = %d\n", c->ghostnet);
    fprintf(f, "\n# JS8 automatic replies (only to messages addressed to you)\njs8_autoreply = %d\njs8_hb_ack = %d\n"
               "js8_info = %s\njs8_status = %s\nwspr_rx = %d\n",
            c->js8_autoreply, c->js8_hb_ack, c->js8_info, c->js8_status, c->wspr_rx);
    {   /* only a custom inbox location is saved; the default stays ~/qso-zero/js8/qso-zero-inbox.txt */
        config_t def;
        config_defaults(&def);
        if (strcmp(c->inbox_path, def.inbox_path)) fprintf(f, "inbox_path = %s\n", c->inbox_path);
    }
    fprintf(f, "wsprnet_upload = %d\nwsprnet_host = %s\n", c->wsprnet_upload, c->wsprnet_host);
    fprintf(f, "\n# PSKReporter: FT8 / FT4 / JS8 (not GHOSTNET) / WSPR stations heard, sent every 5 min; internet checked every 2 min, nothing kept offline\n"
               "pskreporter = %d\npskreporter_antenna = %s\n", c->pskreporter, c->pskreporter_antenna);
    {   /* only a custom server is saved */
        config_t def;
        config_defaults(&def);
        if (strcmp(c->pskreporter_host, def.pskreporter_host)) fprintf(f, "pskreporter_host = %s\n", c->pskreporter_host);
        if (c->pskreporter_port != def.pskreporter_port) fprintf(f, "pskreporter_port = %d\n", c->pskreporter_port);
    }
    fprintf(f, "\n# sound card levels in %% (-1 = leave as they are); set in Setup\naudio_in_level = %d\naudio_out_level = %d\n",
            c->audio_in_level, c->audio_out_level);
    fprintf(f, "\n# auto_qsy: tune the radio to each mode's standard frequency automatically\nauto_qsy = %d\nbands = %s\n",
            c->auto_qsy, c->bands);
    fprintf(f, "\n# BCN (NCDXF / IARU beacons): scan 20-10 m or hold one band, minutes per band, radio in CW mode (1)\n"
               "# or USB-D (0), CW pitch Hz, dash threshold dB, map lines, log to ~/qso-zero/beacons.csv\n"
               "bcn_scan = %d\nbcn_dwell = %d\nbcn_cw = %d\nbcn_pitch = %d\nbcn_min_snr = %d\nbcn_lines = %d\nbcn_log = %d\n",
            c->bcn_scan, c->bcn_dwell, c->bcn_cw, c->bcn_pitch, c->bcn_min_snr, c->bcn_lines, c->bcn_log);
    fclose(f);
    return 0;
}
