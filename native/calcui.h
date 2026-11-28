/*
 * Anything OS - the calculator window's drawing.
 *
 * Separate from calc.c because the engine is arithmetic and this is paint.
 * The engine is tested without a display; this file needs a font and a canvas.
 */
#ifndef ANYTHING_CALCUI_H
#define ANYTHING_CALCUI_H

#include "calc.h"
#include "gfx.h"

/* Draw the calculator body inside (x, y, w, h). `hover_key` and `armed_key`
 * are keypad indices, or -1: hover lifts a key, armed shows it pressed. */
void calcui_draw(Canvas *c, int x, int y, int w, int h,
                 const CalcState *cs, int hover_key, int armed_key);

/* The keypad's rectangle inside the window. Shared by the painter and the
 * input handler, so a click lands where the key is visibly drawn. */
void calcui_pad_rect(int x, int y, int w, int h,
                     double *px, double *py, double *pw, double *ph);

#endif
