#ifndef QSOZERO_VIEWS_H
#define QSOZERO_VIEWS_H

#include "core/app.h"
#include "gfx.h"
#include "input.h"

#define LARGE_W 640
#define LARGE_H 360
/* the decode line drawn at surface position x, y in the last frame, or -1 */
int ui_line_at(int x, int y);

void ui_render(app_t *a, surface_t *s);     /* picks layout from surface size */
void ui_key(app_t *a, const keyev_t *k);
/* At start-up: open Setup on the Radio line, so another radio is one press away. */
void ui_start(app_t *a);

#endif
