/*
 * Anything OS - the calculator engine.
 *
 * A real expression evaluator: recursive descent over a token stream, with the
 * usual precedence, unary minus, parentheses and the four operations plus
 * percent. It is deliberately not a pile of switch statements on button
 * presses: pressing "2 + 3 x" has to produce 5 the way a desk calculator does,
 * which is a different evaluation rule from "2 + 3 * 4 = 14".
 *
 * Two evaluation modes, because both are needed by the same app:
 *
 *   calc_eval()   full expression semantics: precedence, parentheses, the lot.
 *                 Used for the display when the user has typed a whole
 *                 expression.
 *   calc_apply()  immediate-execution semantics: feeding one operation at a
 *                 time, like a physical calculator, so the chain "2 + 3 + 4"
 *                 gives 9 whether or not the user presses equals.
 *
 * Kept free of any drawing so it can be tested exhaustively, which is the only
 * way to trust an arithmetic engine.
 */
#ifndef ANYTHING_CALC_H
#define ANYTHING_CALC_H

#include <stddef.h>

typedef enum {
    CALC_OK = 0,
    CALC_ERR_SYNTAX,      /* unbalanced parentheses, trailing operator  */
    CALC_ERR_DIV_ZERO,
    CALC_ERR_DOMAIN,      /* sqrt of a negative, log of zero            */
    CALC_ERR_OVERFLOW,    /* result is not finite                       */
    CALC_ERR_EMPTY
} CalcStatus;

/* Evaluate a complete expression. On success writes the value and returns
 * CALC_OK. `err_at` (optional) receives the character offset that failed. */
CalcStatus calc_eval(const char *expr, double *out, size_t *err_at);

/* Human-readable reason for a status, for the display. */
const char *calc_status_text(CalcStatus st);

/* Format a result the way a calculator displays it: integers without a
 * trailing .0, at most 10 significant decimals, and exponent form for very
 * large or very small magnitudes. */
void calc_format(double v, char *out, size_t n);

/* --------------------------------------------------------- desk semantics */
/*
 * A physical calculator's state: the accumulator, the pending operation, and
 * the digits being typed. This is what the buttons drive.
 */
typedef struct {
    char   entry[32];     /* digits currently being typed, "" = none      */
    double accumulator;   /* the value the pending op applies to          */
    char   pending;       /* '+', '-', '*', '/', or 0 for none            */
    double last_rhs;      /* right operand of the last op, for repeat "=" */
    char   last_op;
    int    error;         /* CalcStatus of the last failure, 0 when fine  */
    int    just_evaluated;
    int    fresh;         /* next digit starts a new number               */
} CalcState;

void   calc_init(CalcState *s);
/* Legacy-ish key names: '0'..'9', '.', '+', '-', '*', '/', '=', 'C', 'B'
 * (backspace), '%', 'S' (sign). Returns 1 if the display changed. */
int    calc_key(CalcState *s, char key);
/* The string to show. */
void   calc_display(const CalcState *s, char *out, size_t n);

/* ---------------------------------------------------------------- keypad */
/*
 * The keypad as data. The painter and the hit-test both walk this table, so a
 * button's label and its click target cannot drift apart - the class of bug
 * where a key is drawn in one place and responds in another.
 *
 * `span` is how many of the four columns the key occupies. Zero is two wide.
 */
typedef struct {
    const char *label;
    char        key;    /* the value passed to calc_key()  */
    int         span;   /* columns occupied, 1 or 2        */
} CalcKey;

#define CALC_COLS  4
#define CALC_ROWS  5
#define CALC_NKEYS 19

const CalcKey *calc_keypad(void);
int  calc_keypad_rows(void);

/* Rectangle of key `index` inside the keypad area (x,y,w,h). Shared by the
 * painter and the hit-test. */
void calc_key_rect(double x, double y, double w, double h, int index,
                   double *kx, double *ky, double *kw, double *kh);

/* Which key is under (mx,my), or -1. */
int  calc_key_at(double x, double y, double w, double h, int mx, int my);

#endif
