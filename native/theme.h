/*
 * Anything OS - theme.
 *
 * Layout metrics and palette, in one place. The desktop shell and the app
 * interiors both include this, so a metric like the title bar height cannot
 * mean two different things in two files.
 */
#ifndef ANYTHING_THEME_H
#define ANYTHING_THEME_H

/* --- shell metrics ----------------------------------------------------- */
#define MENUBAR_H   26
#define DOCK_H      84
#define DOCK_ICON   54
#define DOCK_GAP    14
#define DOCK_PAD    18
#define TITLEBAR_H  32
#define MAX_WIN     8

/* --- palette ----------------------------------------------------------- */
#define C_TEXT      0x1C1C1E
#define C_DIM       0x8A8A8E
#define C_FAINT     0xB0B0B6
#define C_ACCENT    0x0A84FF
#define C_RED       0xFF5F57
#define C_YELLOW    0xFEBC2E
#define C_GREEN     0x30D158
#define C_PANEL     0xF2F2F6
#define C_WHITE     0xFFFFFF
#define C_BLACK     0x000000

/* Text drawn on glass needs to stay legible over whatever the wallpaper
 * contributes. These are the two opacities the shell relies on. */
#define A_TEXT_STRONG 0.94
#define A_TEXT_BODY   0.90
#define A_TEXT_WEAK   0.74

#endif
