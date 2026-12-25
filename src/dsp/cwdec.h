/* QSO-Zero - a small CW (Morse) decoder.
 * Works on a stretch of audio with one CW tone at a known pitch: the tone's
 * power over time (20 ms smoothing), keyed / not keyed by a threshold half
 * way (in dB) between the noise and the signal, then dots, dashes and gaps
 * by their length in Morse units. */
#ifndef QSOZERO_CWDEC_H
#define QSOZERO_CWDEC_H

#include <stdint.h>

/* Decode pcm (n samples at rate Hz), tone at pitch_hz. wpm > 0: the speed
 * is known (the NCDXF beacons send at 22); 0: worked out from the dots and
 * dashes. Writes the text (A-Z 0-9 / ? . , = and spaces between words, '*'
 * for a character it can't read) to out. Returns the number of characters,
 * 0 if the tone isn't strong enough to read. */
int cw_decode(const int16_t *pcm, int n, int rate, float pitch_hz, float wpm, char *out, int outsz);

/* Morse for one character ("" if none), and back (0 if not a character). */
const char *cw_morse(char c);
char cw_char(const char *morse);

#endif
