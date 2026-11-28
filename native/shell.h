/*
 * Anything OS - shell surfaces.
 *
 * The pieces of the desktop that are not a window and not an app: the control
 * centre, Spotlight, and the notification stack.
 *
 * All three are drawn with the same Liquid Glass material as everything else,
 * and all three take their silhouettes from shapes.c so their geometry is a
 * design decision recorded in one place rather than numbers scattered here.
 *
 * State lives in this module and is read by the input handling in desktop.c.
 * That split keeps the hit-testing honest: the shape a click is tested against
 * is produced by the same function that draws it.
 */
#ifndef ANYTHING_SHELL_H
#define ANYTHING_SHELL_H

#include "gfx.h"

#define CC_COLS 2
#define CC_ROWS 3
#define CC_TILE_CONTROLS 0
#define CC_TILE_WIFI     1
#define CC_TILE_BT       2
#define CC_TILE_SOUND    3
#define CC_TILE_DISPLAY  4
#define CC_TILE_NIGHT    5
#define CC_TILES        (CC_COLS * CC_ROWS)

typedef struct {
    int   open;            /* control centre visible            */
    int   hover;           /* tile under the pointer, -1 none   */
    int   on[CC_TILES];    /* per-tile toggle state             */
    double bright;         /* brightness slider 0..1            */
    double volume;         /* volume slider 0..1                */
} ControlCentre;

typedef struct {
    int   open;
    char  query[96];
    int   selected;
} Spotlight;

typedef struct {
    int   used;
    char  title[64];
    char  body[128];
    int   age_ms;
} Notice;

#define MAX_NOTICE 4

typedef struct {
    Notice v[MAX_NOTICE];
    int    n;
} NoticeStack;

void cc_init(ControlCentre *cc);
void cc_rect(int sw, int sh, double *x, double *y, double *w, double *h);
void cc_draw(Canvas *c, const ControlCentre *cc, int sw, int sh);
/* Returns the tile index hit, or -1. Uses the same geometry as cc_draw. */
int  cc_hit(const ControlCentre *cc, int sw, int sh, int mx, int my);

void spotlight_init(Spotlight *sp);
void spotlight_rect(int sw, int sh, double *x, double *y,
                    double *w, double *h);
/* Not const: the draw clamps `selected` to the filtered result count, so the
 * highlight can never point past the last visible row. */
void spotlight_draw(Canvas *c, Spotlight *sp, int sw, int sh);
/* Filtered index (into the item list) of the highlighted row, or -1. */
int  spotlight_selected_item(const Spotlight *sp);
/* Fills `out` with matching item indices and returns how many. Exposed so
 * arrow-key navigation uses the same filter as the painter and the hit-test. */
int  spotlight_match_count(const Spotlight *sp, int *out);
/* Number of searchable items, so callers can size a buffer. */
int  spotlight_item_count(void);
/* Filtered row under the pointer, or -1. */
int  spotlight_hit(const Spotlight *sp, int sw, int sh, int mx, int my);
#define NOTICE_LIFE_MS 5200

/* Spotlight row metrics, shared by the painter and the hit-test so a click
 * lands on the row that is visibly highlighted. */
#define SPOT_ROW_H      34
#define SPOT_ROW_INSET  7
#define SPOT_TEXT_X     21

/* Notification stack metrics. Distinct from the search rows: a banner is a
 * card, so it gets its own width, height, radius and spacing. */
#define NOTICE_W        330
#define NOTICE_H        64
#define NOTICE_R        18
#define NOTICE_GAP      8
#define NOTICE_TOP      9
#define NOTICE_MARGIN   14

/* ---- menubar status cluster -------------------------------------------
 * Both the painting and the hit-testing call these, so a click lands exactly
 * where the glyph is drawn instead of on a guessed rectangle.
 */
enum { MB_NONE = 0, MB_SPOTLIGHT, MB_CONTROL_CENTRE };

void menubar_status_geom(int sw, int clock_w, int *spot_cx, int *cc_cx);
int  menubar_hit(int sw, int clock_w, int mx, int my);
void menubar_status_draw(Canvas *c, int sw, int clock_w,
                         int cc_open, int spot_open);

void notice_init(NoticeStack *ns);
void notice_push(NoticeStack *ns, const char *title, const char *body);
void notice_tick(NoticeStack *ns, double dt);
void notice_draw(Canvas *c, const NoticeStack *ns, int sw, int sh);

/* ====================================================== glass settings ==
 * The material editor. Nine rows, each a labelled float with its own range.
 * Geometry and hit-testing share one layout function, so a dragged slider
 * cannot diverge from the one that was drawn.
 */
#define GS_ROWS 9

enum {
    GS_BLUR_ITERS = 0, GS_BLUR_RADIUS, GS_BLUR_DOWNSCALE, GS_NOISE,
    GS_LENS_POWER, GS_LENS_A, GS_LENS_B, GS_LENS_C, GS_LENS_D
};
#define GS_GLOW_WEIGHT 9
#define GS_GLOW_BIAS   10
#define GS_GLOW_EDGE0  11
#define GS_GLOW_EDGE1  12
#define GS_VIBRANCY    13
#define GS_CONTRAST    14
#define GS_INNER_SHADOW 15
#define GS_BEVEL_ANISO 16
#define GS_FIELDS      17

/* Row metrics, shared by the painter and the hit-test. */
#define GS_ROW_H       38
#define GS_PAD_TOP     54
#define GS_PAD_BOTTOM  18
#define GS_SLIDER_X    176.0
#define GS_SLIDER_INSET_R 58.0

typedef struct {
    int dragging;      /* field currently under a held drag, -1 none */
    int hover;
    double scroll;     /* first visible row                      */
} GlassSettingsUI;

void gs_init(GlassSettingsUI *ui);
void gs_rect(int sw, int sh, double *x, double *y, double *w, double *h);
/* Which field the pointer is over, or -1. Accounts for the current scroll. */
int  gs_hit(const GlassSettingsUI *ui, int sw, int sh, int mx, int my);

/* How many rows fit in the sheet at this screen size. The panel grows with
 * the display, so a tall screen shows every control and a short one scrolls
 * instead of hiding rows behind the footer. */
int  gs_visible_rows(int sh);
/* Scroll by `delta` rows, clamped so the last row can always be reached and
 * the first row can always come back. Returns 1 if the offset changed. */
int  gs_scroll(GlassSettingsUI *ui, int sh, int delta);
/* Apply a pointer position to a field. Returns 1 if a value changed. */
int  gs_drag(GlassSettingsUI *ui, int sw, int sh, int mx, int my);
void gs_draw(Canvas *c, const GlassSettingsUI *ui, int sw, int sh);
/* Label and current value of a field, for the panel and for tests. */
const char *gs_label(int field);
double      gs_get(int field);
void        gs_set(int field, double v);
void        gs_range(int field, double *lo, double *hi, double *step);

#endif
