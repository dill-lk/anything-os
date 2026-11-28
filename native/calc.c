/*
 * Anything OS - the calculator engine. Implementation.
 *
 * Two evaluators live here and they are deliberately different, because a
 * calculator on a desk and a calculator in a maths book are not the same
 * machine:
 *
 *   calc_eval()  reads a whole expression with operator precedence. "2+3*4"
 *                is 14. This is what the user gets when they type an
 *                expression and press equals on a full keypad.
 *
 *   calc_key()   immediate execution, like a physical calculator. "2 + 3 * 4"
 *                pressed one key at a time is 20, because each operator
 *                completes the previous one. That is not a bug - it is how
 *                every desk calculator has behaved since 1961, and anyone who
 *                has used one expects it.
 *
 * Neither mode does any drawing, so both are testable without an X server,
 * a font, or a window. That is what makes "the calculator adds up" a claim
 * with evidence rather than a screenshot.
 */
#include "calc.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* --------------------------------------------------------------- formatting */

void calc_format(double v, char *out, size_t n) {
    if (!out || n == 0) return;

    if (!isfinite(v)) {
        snprintf(out, n, "Error");
        return;
    }

    /* Negative zero is mathematically fine and visually upsetting. */
    if (v == 0.0) {
        snprintf(out, n, "0");
        return;
    }

    double a = fabs(v);

    /* Very large and very small magnitudes are unreadable as digits, so they
     * switch to exponent form the way a calculator display does. */
    if (a >= 1e12 || a < 1e-9) {
        snprintf(out, n, "%.6e", v);
        return;
    }

    /* %.10g gives up to ten significant digits and drops trailing zeros, which
     * is exactly the display behaviour wanted: 0.1 stays 0.1 rather than
     * becoming 0.1000000000, and 1/3 shows as 0.3333333333. */
    snprintf(out, n, "%.10g", v);
}

const char *calc_status_text(CalcStatus st) {
    switch (st) {
    case CALC_OK:           return "";
    case CALC_ERR_SYNTAX:   return "Syntax error";
    case CALC_ERR_DIV_ZERO: return "Cannot divide by zero";
    case CALC_ERR_DOMAIN:   return "Undefined";
    case CALC_ERR_OVERFLOW: return "Number too large";
    case CALC_ERR_EMPTY:    return "Nothing to calculate";
    }
    return "Error";
}

/* ------------------------------------------------------------ expression */

/*
 * A recursive-descent parser over the string. The grammar:
 *
 *   expr    := term   (('+' | '-') term)*
 *   term    := unary  (('*' | '/') unary)*
 *   unary   := ('-' | '+') unary | power
 *   power   := postfix ('^' unary)?          right associative
 *   postfix := primary ('%')*
 *   primary := number | '(' expr ')'
 *
 * Percent is a postfix divide-by-100, so "50%" is 0.5 and "200*10%" is 20.
 * That is the only reading that composes: a percent that meant "of the left
 * operand" would need to know which operator preceded it, which is a desk
 * calculator rule, not an expression rule - and calc_key() implements that
 * one separately.
 */
typedef struct {
    const char *p;
    size_t      pos;
    CalcStatus  err;
    size_t      err_at;
} Parser;

static void perr(Parser *ps, CalcStatus st, size_t at) {
    if (ps->err == CALC_OK) {
        ps->err = st;
        ps->err_at = at;
    }
}

static void skip_ws(Parser *ps) {
    while (*ps->p && isspace((unsigned char)*ps->p)) {
        ps->p++;
        ps->pos++;
    }
}

static double parse_expr(Parser *ps);

static double parse_primary(Parser *ps) {
    skip_ws(ps);

    if (*ps->p == '(') {
        size_t open_at = ps->pos;
        ps->p++; ps->pos++;
        double v = parse_expr(ps);
        skip_ws(ps);
        if (*ps->p != ')') {
            perr(ps, CALC_ERR_SYNTAX, open_at);
            return 0.0;
        }
        ps->p++; ps->pos++;
        return v;
    }

    if (isdigit((unsigned char)*ps->p) || *ps->p == '.') {
        size_t start = ps->pos;
        const char *s = ps->p;
        char *end = NULL;
        double v = strtod(s, &end);
        if (end == s) {
            perr(ps, CALC_ERR_SYNTAX, start);
            return 0.0;
        }
        ps->pos += (size_t)(end - s);
        ps->p = end;
        return v;
    }

    /* Nothing at all is EMPTY; something that stopped mid-expression is a
     * syntax error. Telling a user "nothing to calculate" when they typed
     * "2+" would be unhelpful as well as wrong. */
    if (*ps->p == 0) perr(ps, ps->pos == 0 ? CALC_ERR_EMPTY : CALC_ERR_SYNTAX,
                          ps->pos);
    else            perr(ps, CALC_ERR_SYNTAX, ps->pos);
    return 0.0;
}

static double parse_postfix(Parser *ps) {
    double v = parse_primary(ps);
    skip_ws(ps);
    while (*ps->p == '%') {
        v /= 100.0;
        ps->p++; ps->pos++;
        skip_ws(ps);
    }
    return v;
}

static double parse_unary(Parser *ps) {
    skip_ws(ps);
    if (*ps->p == '-') {
        ps->p++; ps->pos++;
        return -parse_unary(ps);
    }
    if (*ps->p == '+') {
        ps->p++; ps->pos++;
        return parse_unary(ps);
    }
    /* Power binds tighter than unary minus on its left but takes a unary
     * exponent, so -2^2 is -4 and 2^-1 is 0.5. */
    double base = parse_postfix(ps);
    skip_ws(ps);
    if (*ps->p == '^') {
        ps->p++; ps->pos++;
        double ex = parse_unary(ps);
        if (base == 0.0 && ex < 0.0) {
            perr(ps, CALC_ERR_DIV_ZERO, ps->pos);
            return 0.0;
        }
        double r = pow(base, ex);
        if (!isfinite(r)) perr(ps, CALC_ERR_OVERFLOW, ps->pos);
        return r;
    }
    return base;
}

static double parse_term(Parser *ps) {
    double v = parse_unary(ps);
    for (;;) {
        skip_ws(ps);
        char op = *ps->p;
        if (op != '*' && op != '/') break;
        size_t at = ps->pos;
        ps->p++; ps->pos++;
        double rhs = parse_unary(ps);
        if (op == '*') {
            v *= rhs;
        } else {
            if (rhs == 0.0) {
                perr(ps, CALC_ERR_DIV_ZERO, at);
                return 0.0;
            }
            v /= rhs;
        }
        if (!isfinite(v)) {
            perr(ps, CALC_ERR_OVERFLOW, at);
            return 0.0;
        }
    }
    return v;
}

static double parse_expr(Parser *ps) {
    double v = parse_term(ps);
    for (;;) {
        skip_ws(ps);
        char op = *ps->p;
        if (op != '+' && op != '-') break;
        size_t at = ps->pos;
        ps->p++; ps->pos++;
        double rhs = parse_term(ps);
        v = (op == '+') ? v + rhs : v - rhs;
        if (!isfinite(v)) {
            perr(ps, CALC_ERR_OVERFLOW, at);
            return 0.0;
        }
    }
    return v;
}

CalcStatus calc_eval(const char *expr, double *out, size_t *err_at) {
    if (err_at) *err_at = 0;
    if (!expr) return CALC_ERR_EMPTY;

    Parser ps;
    ps.p = expr;
    ps.pos = 0;
    ps.err = CALC_OK;
    ps.err_at = 0;

    skip_ws(&ps);
    if (*ps.p == 0) {
        if (err_at) *err_at = ps.pos;
        return CALC_ERR_EMPTY;
    }

    double v = parse_expr(&ps);
    if (ps.err != CALC_OK) {
        if (err_at) *err_at = ps.err_at;
        return ps.err;
    }

    /* Trailing junk is an error, not something to ignore: "2+3)" must not
     * silently evaluate to 5, or a typo would produce a confident wrong answer. */
    skip_ws(&ps);
    if (*ps.p != 0) {
        if (err_at) *err_at = ps.pos;
        return CALC_ERR_SYNTAX;
    }
    if (!isfinite(v)) {
        if (err_at) *err_at = ps.pos;
        return CALC_ERR_OVERFLOW;
    }

    if (out) *out = v;
    return CALC_OK;
}

/* --------------------------------------------------------- desk semantics */

void calc_init(CalcState *s) {
    if (!s) return;
    memset(s, 0, sizeof *s);
    s->fresh = 1;
    s->pending = 0;
    s->accumulator = 0.0;
    s->last_op = 0;
    s->last_rhs = 0.0;
    s->error = CALC_OK;
}

static double entry_value(const CalcState *s) {
    if (s->entry[0] == 0) return s->accumulator;
    return strtod(s->entry, NULL);
}

static void set_entry_from(CalcState *s, double v) {
    calc_format(v, s->entry, sizeof s->entry);
}

static CalcStatus apply_op(char op, double a, double b, double *out) {
    switch (op) {
    case '+': *out = a + b; break;
    case '-': *out = a - b; break;
    case '*': *out = a * b; break;
    case '/':
        if (b == 0.0) return CALC_ERR_DIV_ZERO;
        *out = a / b;
        break;
    default:
        return CALC_ERR_SYNTAX;
    }
    if (!isfinite(*out)) return CALC_ERR_OVERFLOW;
    return CALC_OK;
}

static void fail(CalcState *s, CalcStatus st) {
    s->error = st;
    s->pending = 0;
    s->fresh = 1;
    s->just_evaluated = 0;
    snprintf(s->entry, sizeof s->entry, "%s", calc_status_text(st));
}

int calc_key(CalcState *s, char key) {
    if (!s) return 0;
    char before[32];
    snprintf(before, sizeof before, "%s", s->entry);
    double before_acc = s->accumulator;
    char before_pending = s->pending;
    int before_err = s->error;

    /* Any key clears a previous error except the digits, which would otherwise
     * append to the word "Error". */
    if (s->error != CALC_OK) {
        if (key >= '0' && key <= '9') { calc_init(s); }
        else if (key == 'C') { calc_init(s); }
        else if (key != '.' && key != 'B') { return 0; }
        else if (key == 'B') { calc_init(s); }
    }

    if (key >= '0' && key <= '9') {
        if (s->just_evaluated && s->pending == 0) {
            /* Typing a digit after "=" starts a new calculation. */
            calc_init(s);
        }
        if (s->fresh) {
            s->entry[0] = 0;
            s->fresh = 0;
        }
        /* An entry of nothing but zeros does not grow: "0007" is 7 written
         * wrongly, and a zero typed onto "0" changes the value by nothing.
         * The string is only cleared when the zeros lead into a real digit,
         * because "0." is the start of a fraction and keeps its zero. */
        {
            size_t zl = strspn(s->entry, "0");
            if (zl == strlen(s->entry) && s->entry[0] == '0') {
                if (key == '0') return strcmp(before, s->entry) != 0;
                s->entry[0] = 0;
            }
        }
        if (strlen(s->entry) + 1 < sizeof s->entry) {
            size_t n = strlen(s->entry);
            s->entry[n] = key;
            s->entry[n + 1] = 0;
        }
        s->error = CALC_OK;
    } else if (key == '.') {
        if (s->just_evaluated && s->pending == 0) calc_init(s);
        if (s->fresh) {
            snprintf(s->entry, sizeof s->entry, "0");
            s->fresh = 0;
        }
        if (!strchr(s->entry, '.') && strlen(s->entry) + 2 < sizeof s->entry) {
            size_t n = strlen(s->entry);
            if (n == 0) { s->entry[0] = '0'; n = 1; }
            s->entry[n] = '.';
            s->entry[n + 1] = 0;
        }
    } else if (key == '+' || key == '-' || key == '*' || key == '/') {
        /* Pressing an operator twice replaces it rather than using the number
         * on screen as a right operand against itself. */
        if (s->pending && s->entry[0] == 0 && !s->just_evaluated) {
            s->pending = key;
        } else if (s->pending) {
            double r = 0;
            CalcStatus st = apply_op(s->pending, s->accumulator,
                                     entry_value(s), &r);
            if (st != CALC_OK) { fail(s, st); return 1; }
            s->accumulator = r;
            set_entry_from(s, r);
            s->entry[0] = 0;    /* consumed by the new pending operation */
            s->pending = key;
            s->fresh = 1;
            s->just_evaluated = 0;
        } else {
            s->accumulator = entry_value(s);
            s->pending = key;
            /* The number has been taken into the accumulator, so the entry
             * must be emptied. Leaving it in place is what made a second
             * operator apply the value to itself. */
            s->entry[0] = 0;
            s->fresh = 1;
            s->just_evaluated = 0;
        }
        s->error = CALC_OK;
    } else if (key == '=') {
        if (s->pending) {
            double rhs = s->entry[0] ? entry_value(s) : s->last_rhs;
            double r = 0;
            char op = s->pending;
            CalcStatus st = apply_op(op, s->accumulator, rhs, &r);
            if (st != CALC_OK) { fail(s, st); return 1; }
            s->last_op = op;
            s->last_rhs = rhs;
            s->accumulator = r;
            set_entry_from(s, r);
            s->pending = 0;
            s->just_evaluated = 1;
            s->fresh = 1;
        } else if (s->just_evaluated && s->last_op) {
            /* Repeated "=" repeats the last operation, the way every desk
             * calculator does. */
            double r = 0;
            CalcStatus st = apply_op(s->last_op, s->accumulator,
                                     s->last_rhs, &r);
            if (st != CALC_OK) { fail(s, st); return 1; }
            s->accumulator = r;
            set_entry_from(s, r);
            s->fresh = 1;
        }
    } else if (key == 'C') {
        calc_init(s);
    } else if (key == 'B') {
        if (s->just_evaluated) { calc_init(s); }
        else {
            size_t n = strlen(s->entry);
            if (n > 0) s->entry[n - 1] = 0;
            if (s->entry[0] == 0) s->fresh = 1;
        }
    } else if (key == '%') {
        /* Contextual percent, which is what a physical calculator does:
         * "200 + 10 %" is 220, because the 10% is of the 200. With a multiply
         * or divide pending it is a plain divide-by-100. */
        double v = entry_value(s);
        double r;
        if (s->pending == '+' || s->pending == '-') {
            r = s->accumulator * v / 100.0;
            set_entry_from(s, r);
            s->fresh = 1;
        } else {
            r = v / 100.0;
            set_entry_from(s, r);
            s->fresh = 1;
        }
        s->just_evaluated = 0;
    } else if (key == 'S') {
        if (s->entry[0] == '-') {
            memmove(s->entry, s->entry + 1, strlen(s->entry));
        } else if (s->entry[0]) {
            size_t n = strlen(s->entry);
            if (n + 2 < sizeof s->entry) {
                memmove(s->entry + 1, s->entry, n + 1);
                s->entry[0] = '-';
            }
        } else {
            /* Negating nothing shows zero, not a bare minus sign: the entry
             * buffer is what gets parsed, and "-" on its own does not parse. */
            snprintf(s->entry, sizeof s->entry, "0");
        }
        s->fresh = 0;
        s->just_evaluated = 0;
    } else {
        return 0;
    }

    return strcmp(before, s->entry) != 0 ||
           before_acc != s->accumulator ||
           before_pending != s->pending ||
           before_err != s->error;
}

void calc_display(const CalcState *s, char *out, size_t n) {
    if (!s || !out || n == 0) return;
    if (s->error != CALC_OK) {
        snprintf(out, n, "%s", calc_status_text(s->error));
        return;
    }
    if (s->entry[0]) {
        snprintf(out, n, "%s", s->entry);
        return;
    }
    calc_format(s->accumulator, out, n);
}

/* ------------------------------------------------------------- keypad ---- */

/*
 * The keypad is described as data so the painter and the hit-test read the
 * same table. A button whose label and whose click target come from two
 * different places is a button that eventually stops matching its own
 * rectangle, and that bug is invisible until someone aims at the edge.
 *
 * `span` is how many of the four columns the key occupies: zero is two wide.
 */
static const CalcKey CALC_KEYPAD[CALC_NKEYS] = {
    { "AC",  'C', 1 }, { "+/-", 'S', 1 }, { "%",  '%', 1 }, { "/", '/', 1 },
    { "7",   '7', 1 }, { "8",   '8', 1 }, { "9",  '9', 1 }, { "*", '*', 1 },
    { "4",   '4', 1 }, { "5",   '5', 1 }, { "6",  '6', 1 }, { "-", '-', 1 },
    { "1",   '1', 1 }, { "2",   '2', 1 }, { "3",  '3', 1 }, { "+", '+', 1 },
    { "0",   '0', 2 }, { ".",   '.', 1 }, { "=",  '=', 1 },
};

const CalcKey *calc_keypad(void) { return CALC_KEYPAD; }

/* How many rows the table actually fills. 19 keys with one double-wide key
 * is four rows of four plus a final row of three. */
int calc_keypad_rows(void) { return CALC_ROWS; }

void calc_key_rect(double x, double y, double w, double h, int index,
                   double *kx, double *ky, double *kw, double *kh) {
    if (kx) *kx = x;
    if (ky) *ky = y;
    if (kw) *kw = w / CALC_COLS;
    if (kh) *kh = h / CALC_ROWS;
    if (index < 0 || index >= CALC_NKEYS) return;

    int col = 0, row = 0;
    int i;
    for (i = 0; i < index; i++) {
        col += CALC_KEYPAD[i].span;
        if (col >= CALC_COLS) { col -= CALC_COLS; row++; }
    }
    /* If this key does not fit on the current row, wrap it. */
    if (col + CALC_KEYPAD[index].span > CALC_COLS) { row++; col = 0; }

    double cw = w / CALC_COLS;
    double ch = h / CALC_ROWS;
    if (kx) *kx = x + col * cw;
    if (ky) *ky = y + row * ch;
    if (kw) *kw = cw * CALC_KEYPAD[index].span;
    if (kh) *kh = ch;
}

int calc_key_at(double x, double y, double w, double h, int mx, int my) {
    int i;
    for (i = 0; i < CALC_NKEYS; i++) {
        double kx, ky, kw, kh;
        calc_key_rect(x, y, w, h, i, &kx, &ky, &kw, &kh);
        if (mx >= kx && mx < kx + kw && my >= ky && my < ky + kh)
            return i;
    }
    return -1;
}
