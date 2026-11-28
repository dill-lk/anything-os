/*
 * Anything OS - calculator tests.
 *
 * The engine is arithmetic, so the tests are arithmetic: known expressions
 * with known answers, driven through the same entry points the buttons use.
 * No pixels are involved, which means a failure here is a maths bug and not a
 * rendering one - useful, because those two failures look identical in a
 * screenshot.
 *
 * The desk-calculator section asserts the *immediate execution* rule on
 * purpose. "2 + 3 * 4" giving 20 from the keypad is correct behaviour, and a
 * test that expected 14 would be asserting the wrong machine.
 */
#include "calc.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int failures, checks;

static void ok(int cond, const char *what) {
    checks++;
    if (cond) printf("  ok   %s\n", what);
    else { printf("  FAIL %s\n", what); failures++; }
}

static void eval_is(const char *expr, double want, const char *what) {
    double v = 0;
    CalcStatus st = calc_eval(expr, &v, NULL);
    checks++;
    if (st == CALC_OK && fabs(v - want) <= 1e-9 * (fabs(want) > 1 ? fabs(want) : 1)) {
        printf("  ok   %-22s = %g   (%s)\n", expr, want, what);
    } else {
        printf("  FAIL %-22s wanted %g, got %g (status %d)   (%s)\n",
               expr, want, v, (int)st, what);
        failures++;
    }
}

static void eval_fails(const char *expr, CalcStatus want, const char *what) {
    double v = 0;
    CalcStatus st = calc_eval(expr, &v, NULL);
    checks++;
    if (st == want) printf("  ok   %-22s rejected as %s\n", expr, what);
    else {
        printf("  FAIL %-22s wanted status %d, got %d\n", expr, (int)want, (int)st);
        failures++;
    }
}

/* Press a string of keys, the way the keypad would. */
static void press(CalcState *s, const char *keys) {
    const char *k;
    for (k = keys; *k; k++) {
        if (*k == ' ') continue;
        calc_key(s, *k);
    }
}

static void shows(CalcState *s, const char *want, const char *what) {
    char buf[64];
    calc_display(s, buf, sizeof buf);
    checks++;
    if (!strcmp(buf, want)) printf("  ok   %-24s displays %-10s (%s)\n", "", buf, what);
    else {
        printf("  FAIL displays \"%s\", wanted \"%s\" (%s)\n", buf, want, what);
        failures++;
    }
}

int main(void) {
    printf("calculator engine tests\n\n");

    printf("expression precedence\n");
    eval_is("1+1",        2,    "addition");
    eval_is("2+3*4",      14,   "multiplication binds tighter than addition");
    eval_is("2*3+4",      10,   "and on the left too");
    eval_is("10-2-3",     5,    "subtraction is left associative");
    eval_is("100/5/2",    10,   "division is left associative");
    eval_is("2*(3+4)",    14,   "parentheses override precedence");
    eval_is("((1+2)*3)",  9,    "nested parentheses");
    eval_is("-5+8",       3,    "unary minus");
    eval_is("-(2+3)",     -5,   "unary minus applies to a group");
    eval_is("3*-2",       -6,   "unary minus after an operator");
    eval_is("2^3",        8,    "exponent");
    eval_is("2^3^2",      512,  "exponent is right associative");
    eval_is("-2^2",       -4,   "unary minus binds looser than exponent");
    eval_is("2^-1",       0.5,  "a negative exponent");

    printf("\npercent\n");
    eval_is("50%",        0.5,  "a bare percent is a fraction");
    eval_is("200*10%",    20,   "percent after multiply");
    eval_is("1+50%",      1.5,  "percent is still a postfix fraction");

    printf("\nwhitespace and notation\n");
    eval_is("  1 +  2 ",  3,    "spaces are ignored");
    eval_is(".5+.5",      1,    "leading decimal point");
    eval_is("1e3+1",      1001, "exponent notation in a literal");

    printf("\nerrors are reported, not hidden\n");
    eval_fails("",            CALC_ERR_EMPTY,     "empty input");
    eval_fails("   ",         CALC_ERR_EMPTY,     "only whitespace");
    eval_fails("1/0",         CALC_ERR_DIV_ZERO,  "division by zero");
    eval_fails("2+",          CALC_ERR_SYNTAX,    "trailing operator");
    eval_fails("(1+2",        CALC_ERR_SYNTAX,    "unbalanced parenthesis");
    eval_fails("1+2)",        CALC_ERR_SYNTAX,    "trailing junk is not ignored");
    eval_fails("abc",         CALC_ERR_SYNTAX,    "not a number");
    eval_fails("1e400",       CALC_ERR_OVERFLOW,  "overflow");

    {
        size_t at = 99;
        double v;
        CalcStatus st = calc_eval("12+/", &v, &at);
        ok(st == CALC_ERR_SYNTAX && at == 3,
           "the failing offset is reported");
    }

    printf("\nformatting for a display\n");
    {
        char s[32];
        calc_format(0.0, s, sizeof s);        ok(!strcmp(s, "0"),        "zero, not -0");
        calc_format(-0.0, s, sizeof s);       ok(!strcmp(s, "0"),        "negative zero collapses");
        calc_format(7.0, s, sizeof s);        ok(!strcmp(s, "7"),        "integers have no .0");
        calc_format(0.1 + 0.2, s, sizeof s);  ok(!strcmp(s, "0.3"),      "float noise is hidden");
        calc_format(1.0 / 3.0, s, sizeof s);  ok(!strcmp(s, "0.3333333333"), "ten significant digits");
        calc_format(1e15, s, sizeof s);       ok(strchr(s, 'e') != NULL, "large values use exponent form");
        calc_format(1e-12, s, sizeof s);      ok(strchr(s, 'e') != NULL, "small values use exponent form");
    }

    printf("\ndesk calculator: immediate execution\n");
    {
        CalcState s;
        calc_init(&s);
        {
            char buf[16];
            calc_display(&s, buf, sizeof buf);
            ok(!strcmp(buf, "0"), "a fresh calculator displays zero");
        }

        calc_init(&s);
        press(&s, "2");
        shows(&s, "2", "typing a digit");

        press(&s, "3");
        shows(&s, "23", "digits append");

        press(&s, "C");
        shows(&s, "0", "AC clears");

        calc_init(&s);
        press(&s, "2+3=");
        shows(&s, "5", "2 + 3 = 5");

        calc_init(&s);
        press(&s, "2+3*4=");
        shows(&s, "20", "2 + 3 * 4 = 20 (immediate execution, not precedence)");

        calc_init(&s);
        press(&s, "9/3=");
        shows(&s, "3", "9 / 3 = 3");

        calc_init(&s);
        press(&s, "2+3=+4=");
        shows(&s, "9", "the result is the next accumulator");
    }

    printf("\nrepeated equals repeats the operation\n");
    {
        CalcState s;
        calc_init(&s);
        press(&s, "5+2==");
        shows(&s, "9", "5 + 2 = = adds 2 again");
    }

    printf("\noperator replacement\n");
    {
        CalcState s;
        calc_init(&s);
        press(&s, "8+*2=");
        shows(&s, "16", "a second operator replaces the pending one");
    }

    printf("\npercent and sign on the keypad\n");
    {
        CalcState s;
        calc_init(&s);
        press(&s, "200+10%=");
        shows(&s, "220", "200 + 10% adds ten percent of 200");

        calc_init(&s);
        press(&s, "200*10%=");
        shows(&s, "20", "200 x 10% multiplies by a tenth");

        calc_init(&s);
        press(&s, "5");
        press(&s, "S");
        shows(&s, "-5", "+/- negates the entry");

        press(&s, "S");
        shows(&s, "5", "+/- negates back");
    }

    printf("\ndecimal entry\n");
    {
        CalcState s;
        calc_init(&s);
        press(&s, ".");
        shows(&s, "0.", "a leading point becomes 0.");

        press(&s, "5");
        shows(&s, "0.5", "and then a fraction");

        press(&s, ".");
        shows(&s, "0.5", "a second point is refused");

        calc_init(&s);
        press(&s, "007");
        shows(&s, "7", "leading zeros do not accumulate");
    }

    printf("\nbackspace\n");
    {
        CalcState s;
        calc_init(&s);
        press(&s, "123");
        press(&s, "B");
        shows(&s, "12", "backspace removes the last digit");
        press(&s, "BB");
        shows(&s, "0", "backspacing the entry empty falls back to zero");
    }

    printf("\ndivision by zero is caught, and recoverable\n");
    {
        CalcState s;
        calc_init(&s);
        press(&s, "5/0=");
        {
            char buf[64];
            calc_display(&s, buf, sizeof buf);
            ok(s.error == CALC_ERR_DIV_ZERO, "the state records the error");
            ok(!strcmp(buf, "Cannot divide by zero"),
               "the display says why, not \"Error\"");
        }
        calc_key(&s, '7');
        shows(&s, "7", "typing a digit after an error starts fresh");
    }

    printf("\nkeypad geometry\n");
    {
        const CalcKey *kp = calc_keypad();
        ok(kp[0].key == 'C', "the first key is AC");
        ok(kp[CALC_NKEYS - 1].key == '=', "the last key is equals");

        /* Every key must have a distinct rectangle: if two overlapped, one
         * would be unreachable. */
        int i, j, overlaps = 0, outside = 0;
        for (i = 0; i < CALC_NKEYS; i++) {
            double ax, ay, aw, ah;
            calc_key_rect(100, 200, 320, 400, i, &ax, &ay, &aw, &ah);
            if (ax < 100 - 0.01 || ay < 200 - 0.01 ||
                ax + aw > 420 + 0.01 || ay + ah > 600 + 0.01) outside++;
            for (j = i + 1; j < CALC_NKEYS; j++) {
                double bx, by, bw, bh;
                calc_key_rect(100, 200, 320, 400, j, &bx, &by, &bw, &bh);
                if (ax < bx + bw - 0.5 && bx < ax + aw - 0.5 &&
                    ay < by + bh - 0.5 && by < ay + ah - 0.5) overlaps++;
            }
        }
        ok(overlaps == 0, "no two keys share a pixel");
        ok(outside == 0, "every key stays inside the keypad area");

        /* A click at each key's own centre must resolve back to that key. */
        int mismatched = 0;
        for (i = 0; i < CALC_NKEYS; i++) {
            double ax, ay, aw, ah;
            calc_key_rect(100, 200, 320, 400, i, &ax, &ay, &aw, &ah);
            int hit = calc_key_at(100, 200, 320, 400,
                                  (int)(ax + aw / 2), (int)(ay + ah / 2));
            if (hit != i) mismatched++;
        }
        ok(mismatched == 0, "each key's centre hit-tests to that key");

        ok(calc_key_at(100, 200, 320, 400, 5, 5) == -1,
           "a click outside the keypad hits nothing");
    }

    printf("\n%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
