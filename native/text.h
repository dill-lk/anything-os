/*
 * Anything OS - text drawing.
 *
 * Thin, cached wrappers over Xft. Every string is rasterised once into a
 * coverage mask and reused, which matters because the shell redraws the whole
 * screen on every input event.
 */
#ifndef ANYTHING_TEXT_H
#define ANYTHING_TEXT_H

#include "gfx.h"
#include <X11/Xft/Xft.h>

void gfx_text_topleft(Canvas *c, XftFont *font, const char *text,
                      int x, int y, uint32_t rgb, double alpha);

int  gfx_text_width(XftFont *font, const char *text);

/* Open a font by family and pixel size, with a sane fallback so the desktop
 * still renders if the requested family is missing from the image. */
XftFont *gfx_font_open(Display *dpy, const char *family, double px, int bold);

#endif
