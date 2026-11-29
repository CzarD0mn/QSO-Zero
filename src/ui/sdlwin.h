/* QSO-Zero - uConsole SDL2 window extras (the display and keyboard themselves
 * go through fb.h and input.h, which sdlwin.c implements on the uConsole). */
#ifndef QSOZERO_SDLWIN_H
#define QSOZERO_SDLWIN_H

#include <stdint.h>
#include "input.h"

/* map one raw SDL_Event to a key; sets *quit for SDL_QUIT. 1 = ev filled */
int sdlwin_translate(const uint8_t *sdl_event, keyev_t *ev, int *quit);
int sdlwin_take_redraw(void);          /* the desktop asked for a repaint */
int sdlwin_quit_requested(void);       /* the window was closed */
int sdlwin_push(const uint8_t *sdl_event);   /* tests */

#endif
