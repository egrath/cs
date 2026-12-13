/* fn_eng.c - unit conversion, root finding, spline/differentiation
 * (the modularize split, 2026-12-13): the blocks moved VERBATIM
 * out of parse_primary; each owns a disjoint set of FN_ ids,
 * routed by parser.c's membership predicate. */
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>
#include <limits.h>
#include "cs.h"
#include "val.h"

/* the DIFF accumulator (engineering batch E, 2026-11-15): the slope
 * of the piecewise-LINEAR interpolant at t.  t at an interior knot
 * uses the segment to the RIGHT; at the last knot the last segment;
 * t outside the span is an error (checked after the walk). */
struct diff_acc {
    Csn t;
    Csn slope;
    Csn px, py;         /* the previous (last) pair */
    Csn qx, qy;         /* the pair before it */
    long n;
    int found;
};

static int diff_visit(void *ctx, const Csn *x, const Csn *y)
{
    struct diff_acc *da = (struct diff_acc *) ctx;
    Csn dx, dy;
    int err;
    if (da->n == 0) {
        csn_copy(&da->px, x);
        csn_copy(&da->py, y);
        da->n = 1;
        return 0;
    }
    err = csn_sub(&dx, x, &da->px);
    if (err) return 1;
    if (csn_is_zero(&dx) || dx.sign) return 1;   /* not increasing */
    if (!da->found && csn_cmp(&da->t, &da->px) >= 0 &&
        csn_cmp(&da->t, x) < 0) {
        err = csn_sub(&dy, y, &da->py);
        if (err) return 1;
        err = csn_div(&da->slope, &dy, &dx);
        if (err) return 1;
        da->found = 1;
    }
    csn_copy(&da->qx, &da->px);
    csn_copy(&da->qy, &da->py);
    csn_copy(&da->px, x);
    csn_copy(&da->py, y);
    da->n++;
    return 0;
}

/* the SPLINE table (engineering batch E, 2026-11-15): the knots
 * collected through the pair walk (holes are errors), then the
 * natural cubic spline: second derivatives M via the THOMAS

 * algorithm on the tridiagonal system (the system is strictly
 * diagonally dominant - 2(h1+h2) vs h1+h2 - so no zero pivots), and
 * the standard piecewise evaluation
 *   S = A*y1 + B*y2 + ((A^3-A)*M1 + (B^3-B)*M2)*h^2/6,
 * A = (x2-t)/h, B = (t-x1)/h.  M0 = M(n-1) = 0 (natural); n = 2
 * degenerates to the straight line.  The bound is the MED buffer's
 * same 512 bound as the median's buffer (MED_MAX, defined later);
 * the worst-case transient is 5 Csn arrays (~130 KB, flagged - each
 * allocation stays under 64 KB). */
#define SPLINE_MAX 512

struct spline_tab {
    Csn *xs, *ys;
    long n;
    int cap;
};

static int spline_visit(void *ctx, const Csn *x, const Csn *y)
{
    struct spline_tab *st = (struct spline_tab *) ctx;
    if (st->n >= st->cap) return 1;
    csn_copy(&st->xs[st->n], x);
    csn_copy(&st->ys[st->n], y);
    st->n++;
    return 0;
}

/* the COUNTING pass (the user's memory report, 2026-11-16): the
 * arrays were allocated at SPLINE_MAX regardless of the point count
 * (a two-point spline cost ~47 KB transient); the count comes first
 * and the allocation is exact */
static int spline_count_visit(void *ctx, const Csn *x, const Csn *y)
{
    struct spline_tab *st = (struct spline_tab *) ctx;
    (void) x; (void) y;
    if (st->n >= SPLINE_MAX) return 1;
    st->n++;
    return 0;
}

/* ---- ROOT: the expression-based root finder (engineering batch F,
 * 2026-11-15).  ROOT(f, lo, hi) bisects f(X) = 0 on the bracket
 * [lo, hi]: the FIRST argument is captured as raw text (a comma at
 * the top level ends it) and re-evaluated per trial with the bare
 * word X (any case) bound to the trial value - the COLIDX
 * scoped-argument precedent.  X can never collide with a reference
 * (references are letter+digits) or a function name (functions need
 * '(').  The bracket must contain a sign change; the iteration
 * stops at the RELATIVE tolerance scale*1e-24 or 300 passes and
 * returns the interval's midpoint.  CAVEATS (flagged): every trial
 * is a fresh full parse, so side effects in the argument execute
 * once PER TRIAL (the dialog caveat, multiplied); a string result
 * is an error. ---- */
#define ROOT_MAX 240
#define ROOT_PASSES 300



/* the top-level position of `stop` in the argument text (quotes and
 * parentheses nest); NULL when the argument never closes */
static const char *root_arg_end(const char *p, char stop)
{
    int depth = 0;
    while (*p) {
        if (*p == '"') {
            p++;
            while (*p && *p != '"') p++;
            if (!*p) return NULL;
        } else if (*p == '(') {
            depth++;
        } else if (*p == ')') {
            if (depth == 0) return NULL;
            depth--;
        } else if (depth == 0 && *p == stop) {
            return p;
        }
        p++;
    }
    return NULL;
}

/* evaluate the captured text with X = xval: 0 = ok, 1 = any failure
 * (an evaluation error, a string result, an interrupt) */
static int root_eval(const char *text, const Csn *xval, Csn *out)
{
    int saved_on = g_bound_on;
    Csn saved_x;
    Csn val;
    char *sf = NULL;
    int e;
    csn_zero(&val);
    csn_copy(&saved_x, &g_bound_x);
    csn_copy(&g_bound_x, xval);
    g_bound_on = 1;
    e = cs_eval_formula(text, &val, &sf);
    g_bound_on = saved_on;
    csn_copy(&g_bound_x, &saved_x);
    if (sf) { free(sf); return 1; }     /* a string result is no root */
    if (e) return 1;
    csn_copy(out, &val);
    return 0;
}

/* ---- CONV: the unit conversion table (engineering batch D,
 * 2026-11-15).  Every factor is an EXACT RATIONAL num/den to the
 * canonical unit - psi = 44482216152605/6451600000 Pa and HP are
 * the exact DEFINING rationals.  7-bit-ASCII unit names from the
 * model's alphabet): mm2/cm2/m3, ohm/kohm, uF, km/h.  The bare "f"
 * is FAHRENHEIT - the farad is spelled "farad"/"uf" (the one name
 * clash in the table, flagged).  Lookup is case-insensitive. ---- */

/* dimension ids; TEMP is the special non-multiplicative one */
#define UDD_LEN   0     /* canonical m   */
#define UDD_AREA  1     /* m2            */
#define UDD_VOL   2     /* l             */
#define UDD_MASS  3     /* kg            */
#define UDD_PRES  4     /* Pa            */
#define UDD_TEMP  5     /* C (offsets)   */
#define UDD_ENER  6     /* J             */
#define UDD_POW   7     /* W             */
#define UDD_VOLT  8     /* V             */
#define UDD_CURR  9     /* A             */
#define UDD_OHM  10     /* ohm           */
#define UDD_FARD 11     /* farad         */
#define UDD_INDU 12     /* H             */
#define UDD_SPD  13     /* m/s           */
#define UDD_FREQ 14     /* Hz            */

struct conv_unit {
    const char *name;
    int dim;
    const char *num;    /* canonical = value * num/den */
    const char *den;
};

static const struct conv_unit conv_units[] = {
    /* length */
    {"mm",   UDD_LEN,  "1", "1000"},
    {"cm",   UDD_LEN,  "1", "100"},
    {"m",    UDD_LEN,  "1", "1"},
    {"km",   UDD_LEN,  "1000", "1"},
    {"inch", UDD_LEN,  "254", "10000"},
    {"ft",   UDD_LEN,  "3048", "10000"},
    {"mile", UDD_LEN,  "1609344", "1000"},
    /* area */
    {"mm2",  UDD_AREA, "1", "1000000"},
    {"cm2",  UDD_AREA, "1", "10000"},
    {"dm2",  UDD_AREA, "1", "100"},
    {"m2",   UDD_AREA, "1", "1"},
    {"hectare", UDD_AREA, "10000", "1"},
    /* volume (US gallon = 231 in^3); the SI cubic prefixes are the
     * DEFINED liter equivalences (1 cm3 = 1 ml, 1 dm3 = 1 l) */
    {"mm3",  UDD_VOL,  "1", "1000000"},
    {"cm3",  UDD_VOL,  "1", "1000"},
    {"dm3",  UDD_VOL,  "1", "1"},
    {"ml",   UDD_VOL,  "1", "1000"},
    {"l",    UDD_VOL,  "1", "1"},
    {"m3",   UDD_VOL,  "1000", "1"},
    {"km3",  UDD_VOL,  "1000000000000", "1"},
    {"gallon", UDD_VOL, "3785411784", "1000000000"},
    /* mass */
    {"mg",   UDD_MASS, "1", "1000000"},
    {"g",    UDD_MASS, "1", "1000"},
    {"kg",   UDD_MASS, "1", "1"},
    {"tonne", UDD_MASS, "1000", "1"},
    {"lb",   UDD_MASS, "45359237", "100000000"},
    /* pressure (psi = lbf/in^2, the exact rational) */
    {"pa",   UDD_PRES, "1", "1"},
    {"kpa",  UDD_PRES, "1000", "1"},
    {"mpa",  UDD_PRES, "1000000", "1"},
    {"bar",  UDD_PRES, "100000", "1"},
    {"mbar", UDD_PRES, "100", "1"},
    {"psi",  UDD_PRES, "44482216152605", "6451600000"},
    /* temperature (special) */
    {"c",    UDD_TEMP, "0", "0"},
    {"f",    UDD_TEMP, "0", "0"},
    {"k",    UDD_TEMP, "0", "0"},
    /* energy (cal = 4.184 J, ISO) */
    {"j",    UDD_ENER, "1", "1"},
    {"kj",   UDD_ENER, "1000", "1"},
    {"wh",   UDD_ENER, "3600", "1"},
    {"kwh",  UDD_ENER, "3600000", "1"},
    {"cal",  UDD_ENER, "4184", "1000"},
    /* power (HP = 550 ft*lbf/s, the exact rational) */
    {"w",    UDD_POW,  "1", "1"},
    {"kw",   UDD_POW,  "1000", "1"},
    {"hp",   UDD_POW,  "745699871582270220", "1000000000000000"},
    /* electrical: each quantity its own dimension */
    {"v",    UDD_VOLT, "1", "1"},
    {"mv",   UDD_VOLT, "1", "1000"},
    {"a",    UDD_CURR, "1", "1"},
    {"ma",   UDD_CURR, "1", "1000"},
    {"ohm",  UDD_OHM,  "1", "1"},
    {"kohm", UDD_OHM,  "1000", "1"},
    {"farad", UDD_FARD, "1", "1"},
    {"uf",   UDD_FARD, "1", "1000000"},
    {"h",    UDD_INDU, "1", "1"},
    /* speed */
    {"m/s",  UDD_SPD,  "1", "1"},
    {"km/h", UDD_SPD,  "5", "18"},
    {"mph",  UDD_SPD,  "44704", "100000"},
    /* frequency */
    {"hz",   UDD_FREQ, "1", "1"},
    {"khz",  UDD_FREQ, "1000", "1"},
    {"mhz",  UDD_FREQ, "1000000", "1"},
    {"ghz",  UDD_FREQ, "1000000000", "1"}
};

/* case-insensitive 7-bit compare for the unit names */
static int conv_eq(const char *a, const char *b)
{
    while (*a && *b) {
        if (tolower((unsigned char) *a) != tolower((unsigned char) *b))
            return 0;
        a++; b++;
    }
    return *a == '\0' && *b == '\0';
}

/* find a unit: 1 = ok (dim out, num/den parsed), 0 = unknown */
static int conv_lookup(const char *name, int *dimp, Csn *num, Csn *den)
{
    size_t i;
    for (i = 0; i < sizeof(conv_units) / sizeof(conv_units[0]); i++) {
        if (conv_eq(conv_units[i].name, name)) {
            *dimp = conv_units[i].dim;
            if (csn_parse(conv_units[i].num, num) != CSN_OK)
                return 0;
            if (csn_parse(conv_units[i].den, den) != CSN_OK)
                return 0;
            return 1;
        }
    }
    return 0;
}

/* a unit ARGUMENT: an expression that derefs to a String
 * (a literal or a text cell); 1 = ok, 0 = wrong type (Error 6) */
static int conv_unit_arg(P *ps, char *out, int outn)
{
    Val v;
    int e;
    memset(&v, 0, sizeof(v));
    csn_zero(&v.num);
    v = parse_condexpr(ps);
    if (!v.good) { val_free(&v); return -1; }
    e = val_deref(&v);
    if (e >= 0) { val_free(&v); return -1; }
    if (v.type != VT_STR || !v.str) { val_free(&v); return 0; }
    strncpy(out, v.str, (size_t) outn - 1);
    out[outn - 1] = '\0';
    val_free(&v);
    return 1;
}

/* the streaming aggregation for SUM/CNT/AVG/MAX/MIN (2026-11-14): no
 * value array at all - running aggregates only.  The function id
 * selects the mode; the caller owns the error reporting. */


Val cs_fn_eng(int f, P *ps)
{
    Val v;
    memset(&v, 0, sizeof(v));

            /* CONV(value, from, to): the unit conversion
             * (engineering batch D, 2026-11-15).  Exact rationals:
             * canonical = value*num1/den1, result = canonical*den2/
             * num2.  Temperature stages through Celsius (the
             * non-multiplicative dimension).  Unknown unit or
             * dimension mismatch -> Error 0; a non-string unit
             * argument -> Error 6. */
            if (f == FN_CONV) {
                Val a;
                char un1[24], un2[24];
                int d1, d2, r;
                Csn num1, den1, num2, den2, canon, t;
                int err;
                a = parse_numarg(ps);
                if (!a.good) return a;
                skip_ws(&ps->p);
                if (*ps->p != ',') { val_err(&v, 3); val_free(&a); return v; }
                ps->p++;
                r = conv_unit_arg(ps, un1, (int) sizeof(un1));
                if (r < 0) { val_free(&a); val_err(&v, 0); return v; }
                if (r == 0) { val_free(&a); val_err(&v, 6); return v; }
                skip_ws(&ps->p);
                if (*ps->p != ',') {
                    val_err(&v, 3); val_free(&a); return v;
                }
                ps->p++;
                r = conv_unit_arg(ps, un2, (int) sizeof(un2));
                if (r < 0) { val_free(&a); val_err(&v, 0); return v; }
                if (r == 0) { val_free(&a); val_err(&v, 6); return v; }
                skip_ws(&ps->p);
                if (*ps->p != ')') { val_err(&v, 3); val_free(&a); return v; }
                ps->p++;
                val_free(&v);
                csn_zero(&v.num);
                err = 0;
                if (!conv_lookup(un1, &d1, &num1, &den1) ||
                    !conv_lookup(un2, &d2, &num2, &den2))
                    err = 1;                        /* unknown unit */
                else if (d1 != d2)
                    err = 1;                        /* dimensions differ */
                else if (d1 == UDD_TEMP) {
                    /* stage through Celsius: F -> (x-32)*5/9;
                     * K -> x-273.15; back by the inverse */
                    Csn five, nine, tt;
                    csn_from_int(&five, 5L);
                    csn_from_int(&nine, 9L);
                    if (conv_eq(un1, "f")) {
                        csn_from_int(&t, 32L);
                        err = csn_sub(&tt, &a.num, &t);
                        if (!err) err = csn_mul(&canon, &tt, &five);
                        if (!err) err = csn_div(&canon, &canon, &nine);
                    } else if (conv_eq(un1, "k")) {
                        csn_parse("273.15", &tt);
                        err = csn_sub(&canon, &a.num, &tt);
                    } else {
                        csn_copy(&canon, &a.num);
                    }
                    if (!err) {
                        if (conv_eq(un2, "f")) {
                            err = csn_mul(&t, &canon, &nine);
                            if (!err) err = csn_div(&t, &t, &five);
                            if (!err) {
                                Csn tt2;
                                csn_from_int(&tt2, 32L);
                                err = csn_add(&v.num, &t, &tt2);
                            }
                        } else if (conv_eq(un2, "k")) {
                            csn_parse("273.15", &t);
                            err = csn_add(&v.num, &canon, &t);
                        } else {
                            csn_copy(&v.num, &canon);
                        }
                    }
                } else {
                    /* the multiplicative dimensions */
                    err = csn_mul(&canon, &a.num, &num1);
                    if (!err) err = csn_div(&canon, &canon, &den1);
                    if (!err) err = csn_mul(&t, &canon, &den2);
                    if (!err) err = csn_div(&v.num, &t, &num2);
                }
                val_free(&a);
                if (err) { val_err(&v, 0); return v; }
                v.good = 1;
                return v;
            }

            /* ROOT(f, lo, hi): the bisection (engineering batch F,
             * 2026-11-15).  The argument is CAPTURED as text; X is
             * bound per trial.  The bracket must contain a sign
             * change (or an endpoint root); the stop is the relative
             * tolerance scale*1e-24 or 300 passes; the answer is the
             * interval's midpoint. */
            if (f == FN_ROOT) {
                char fbuf[ROOT_MAX];
                const char *q;
                int flen, iter, werr = 0;
                Val lo, hi;
                Csn a, b, fa, fb, m, fm, two;
                csn_zero(&a); csn_zero(&b);
                csn_zero(&fa); csn_zero(&fb);
                csn_zero(&m); csn_zero(&fm);
                skip_ws(&ps->p);
                q = root_arg_end(ps->p, ',');
                if (!q) { val_err(&v, 3); return v; }
                flen = (int) (q - ps->p);
                if (flen >= ROOT_MAX) { val_err(&v, 0); return v; }
                memcpy(fbuf, ps->p, (size_t) flen);
                fbuf[flen] = '\0';
                ps->p = q + 1;              /* past the ',' */
                skip_ws(&ps->p);
                lo = parse_numarg(ps);
                if (!lo.good) return lo;
                skip_ws(&ps->p);
                if (*ps->p != ',') { val_err(&v, 3); val_free(&lo); return v; }
                ps->p++;
                hi = parse_numarg(ps);
                if (!hi.good) { val_free(&lo); return hi; }
                skip_ws(&ps->p);
                if (*ps->p != ')') {
                    val_err(&v, 3); val_free(&lo); val_free(&hi);
                    return v;
                }
                ps->p++;
                val_free(&v);
                csn_zero(&v.num);
                /* the normalized bracket: a < b */
                if (csn_cmp(&lo.num, &hi.num) > 0) {
                    csn_copy(&a, &hi.num);
                    csn_copy(&b, &lo.num);
                } else {
                    csn_copy(&a, &lo.num);
                    csn_copy(&b, &hi.num);
                }
                val_free(&lo);
                val_free(&hi);
                if (csn_cmp(&a, &b) == 0) {
                    /* a degenerate "bracket": a root only if f = 0 */
                    if (root_eval(fbuf, &a, &fa)) { val_err(&v, 0); return v; }
                    if (csn_is_zero(&fa)) {
                        csn_copy(&v.num, &a);
                        v.good = 1;
                        return v;
                    }
                    val_err(&v, 0); return v;
                }
                if (root_eval(fbuf, &a, &fa) || root_eval(fbuf, &b, &fb)) {
                    val_err(&v, 0); return v;
                }
                /* the endpoint roots are returned directly */
                if (csn_is_zero(&fa)) {
                    csn_copy(&v.num, &a);
                    v.good = 1;
                    return v;
                }
                if (csn_is_zero(&fb)) {
                    csn_copy(&v.num, &b);
                    v.good = 1;
                    return v;
                }
                if (fa.sign == fb.sign) {
                    val_err(&v, 0); return v;   /* no sign change */
                }
                csn_from_int(&two, 2L);
                for (iter = 0; iter < ROOT_PASSES; iter++) {
                    Csn diff, sc, tol;
                    if (csn_add(&m, &a, &b) ||
                        csn_div(&m, &m, &two)) { werr = 1; break; }
                    if (root_eval(fbuf, &m, &fm)) { werr = 1; break; }
                    if (csn_is_zero(&fm)) break;    /* the exact root */
                    if (fm.sign == fa.sign) {
                        csn_copy(&a, &m);
                        csn_copy(&fa, &fm);
                    } else {
                        csn_copy(&b, &m);
                        csn_copy(&fb, &fm);
                    }
                    /* the relative tolerance: |b-a| <= max(|a|,|b|)*1e-24 */
                    if (csn_sub(&diff, &b, &a)) { werr = 1; break; }
                    csn_abs(&sc, &b);
                    csn_abs(&fm, &a);
                    if (csn_cmp(&fm, &sc) > 0) csn_copy(&sc, &fm);
                    if (csn_scale10(&tol, &sc, -24)) { werr = 1; break; }
                    if (csn_cmp(&diff, &tol) <= 0) break;
                }
                if (werr) { val_err(&v, 0); return v; }
                /* the interval's midpoint (also the cap exit) */
                if (csn_add(&m, &a, &b) || csn_div(&m, &m, &two)) {
                    val_err(&v, 0); return v;
                }
                csn_copy(&v.num, &m);
                v.good = 1;
                return v;
            }

            /* DIFF(xr, yr, t): the slope of the piecewise-linear
             * interpolant at t (engineering batch E, 2026-11-15).
             * x strictly increasing in walk order; t at an interior
             * knot takes the segment to the RIGHT, at the last knot
             * the last segment; outside the span -> Error 0. */
            if (f == FN_DIFF) {
                struct diff_acc da;
                int c1, r1, d1, e1, sw, sh, werr, wr;
                Csn t;
                memset(&da, 0, sizeof(da));
                csn_zero(&da.t); csn_zero(&da.slope);
                csn_zero(&da.px); csn_zero(&da.py);
                csn_zero(&da.qx); csn_zero(&da.qy);
                wr = cs_pair_parse(ps, 1, &t, &werr,
                                &c1, &r1, &d1, &e1, &sw, &sh);
                if (wr != 0) {
                    if (werr >= 0) { val_err(&v, werr); return v; }
                    val_err(&v, 0); return v;
                }
                csn_copy(&da.t, &t);
                if (cs_pair_walk(c1, r1, d1, e1, sw, sh, 0, &werr,
                              &da, diff_visit)) {
                    val_err(&v, 0); return v;
                }
                val_free(&v);
                csn_zero(&v.num);
                if (da.n < 2) { val_err(&v, 0); return v; }
                if (!da.found) {
                    /* t at the LAST knot: the last segment */
                    Csn dx, dy;
                    if (csn_cmp(&t, &da.px) != 0) {
                        val_err(&v, 0); return v;
                    }
                    if (csn_sub(&dx, &da.px, &da.qx) ||
                        csn_sub(&dy, &da.py, &da.qy) ||
                        csn_div(&da.slope, &dy, &dx)) {
                        val_err(&v, 0); return v;
                    }
                }
                csn_copy(&v.num, &da.slope);
                v.good = 1;
                return v;
            }

            /* SPLINE(xr, yr, t): the natural cubic spline through the
             * table (engineering batch E, 2026-11-15).  x strictly
             * increasing; t inside the knot span; the knots through
             * the pair walk (holes are errors); M by the Thomas
             * algorithm; n = 2 is the straight line. */
            if (f == FN_SPLINE) {
                struct spline_tab st;
                int c1, r1, d1, e1, sw, sh, werr, wr;
                Csn t;
                Csn *h = NULL, *cpr = NULL, *dpr = NULL;
                long n, m, i, j, seg;
                int err = 0;
                memset(&st, 0, sizeof(st));
                wr = cs_pair_parse(ps, 1, &t, &werr,
                                &c1, &r1, &d1, &e1, &sw, &sh);
                if (wr != 0) {
                    if (werr >= 0) { val_err(&v, werr); return v; }
                    val_err(&v, 0); return v;
                }
                /* the counting pass, then the EXACT allocation
                 * (the user's memory report, 2026-11-16) */
                st.cap = 0;
                st.n = 0;
                if (cs_pair_walk(c1, r1, d1, e1, sw, sh, 0, &werr,
                              &st, spline_count_visit)) {
                    val_err(&v, 0); return v;
                }
                st.cap = (int) st.n;
                st.n = 0;
                st.xs = st.n || st.cap
                    ? (Csn *) malloc((size_t) st.cap * sizeof(Csn))
                    : NULL;
                st.ys = st.cap
                    ? (Csn *) malloc((size_t) st.cap * sizeof(Csn))
                    : NULL;
                if (st.cap && (!st.xs || !st.ys)) {
                    free(st.xs); free(st.ys);
                    val_err(&v, 0); return v;
                }
                if (cs_pair_walk(c1, r1, d1, e1, sw, sh, 0, &werr,
                              &st, spline_visit)) {
                    free(st.xs); free(st.ys);
                    val_err(&v, 0); return v;
                }
                val_free(&v);
                csn_zero(&v.num);
                n = st.n;
                if (n < 2) err = 1;                     /* no table */
                for (i = 0; !err && i < n - 1; i++)
                    if (csn_cmp(&st.xs[i + 1], &st.xs[i]) <= 0)
                        err = 1;                        /* not growing */
                if (!err && (csn_cmp(&t, &st.xs[0]) < 0 ||
                             csn_cmp(&t, &st.xs[n - 1]) > 0))
                    err = 1;                            /* outside */
                if (!err) {
                    h = (Csn *) malloc((size_t)(n - 1) *
                                       sizeof(Csn));
                    if (h) {
                        for (j = 0; j < n - 1; j++)
                            if (csn_sub(&h[j], &st.xs[j + 1],
                                        &st.xs[j])) { err = 1; break; }
                    } else
                        err = 1;
                }
                /* the Thomas solve for the interior M (m = n-2
                 * unknowns; the sub/super are the h values
                 * themselves) */
                m = n - 2;
                if (!err && m > 0) {
                    cpr = (Csn *) malloc((size_t) m * sizeof(Csn));
                    dpr = (Csn *) malloc((size_t) m * sizeof(Csn));
                    if (!cpr || !dpr) err = 1;
                }
                for (i = 0; !err && i < m; i++) {
                    Csn bi, di, s1, s2, den, six;
                    csn_from_int(&six, 6L);
                    csn_from_int(&bi, 2L);
                    /* b_i = 2*(h_i + h_i+1) */
                    if (csn_add(&den, &h[i], &h[i + 1])) { err = 1; break; }
                    if (csn_mul(&bi, &bi, &den)) { err = 1; break; }
                    /* d_i = 6*(s_k - s_k-1), s_j = (y[j+1]-y[j])/h[j] */
                    if (csn_sub(&s1, &st.ys[i + 2], &st.ys[i + 1]) ||
                        csn_div(&s1, &s1, &h[i + 1]) ||
                        csn_sub(&s2, &st.ys[i + 1], &st.ys[i]) ||
                        csn_div(&s2, &s2, &h[i]) ||
                        csn_sub(&di, &s1, &s2) ||
                        csn_mul(&di, &di, &six)) { err = 1; break; }
                    if (i == 0) {
                        if (csn_div(&cpr[0], &h[1], &bi) ||
                            csn_div(&dpr[0], &di, &bi)) { err = 1; break; }
                    } else {
                        if (csn_mul(&den, &h[i], &cpr[i - 1]) ||
                            csn_sub(&den, &bi, &den)) { err = 1; break; }
                        if (csn_is_zero(&den)) { err = 1; break; }
                        if (csn_div(&cpr[i], &h[i + 1], &den) ||
                            csn_mul(&s1, &h[i], &dpr[i - 1]) ||
                            csn_sub(&s1, &di, &s1) ||
                            csn_div(&dpr[i], &s1, &den)) { err = 1; break; }
                    }
                }
                /* the back substitution in place (dpr becomes M) */
                for (i = m - 2; !err && i >= 0; i--) {
                    Csn tt;
                    if (csn_mul(&tt, &cpr[i], &dpr[i + 1]) ||
                        csn_sub(&dpr[i], &dpr[i], &tt)) { err = 1; break; }
                }
                /* the evaluation: find the segment */
                if (!err) {
                    seg = n - 2;                    /* t at the last knot */
                    for (i = 0; i < n - 1; i++)
                        if (csn_cmp(&t, &st.xs[i + 1]) <= 0) {
                            seg = i; break;
                        }
                    {
                        Csn A, B, Mi, Mj, a3, b3, tt, six, one;
                        csn_from_int(&six, 6L);
                        csn_from_int(&one, 1L);
                        if (csn_sub(&A, &st.xs[seg + 1], &t) ||
                            csn_div(&A, &A, &h[seg]) ||
                            csn_sub(&B, &t, &st.xs[seg]) ||
                            csn_div(&B, &B, &h[seg])) err = 1;
                        /* M_seg: 0 at the first knot, else dpr[seg-1];
                         * M_seg+1: 0 at the last, else dpr[seg] */
                        csn_zero(&Mi);
                        csn_zero(&Mj);
                        if (!err && seg > 0)
                            csn_copy(&Mi, &dpr[seg - 1]);
                        if (!err && seg < n - 2)
                            csn_copy(&Mj, &dpr[seg]);
                        if (!err) {
                            /* A^3 - A and B^3 - B */
                            if (csn_mul(&a3, &A, &A) ||
                                csn_mul(&a3, &a3, &A) ||
                                csn_sub(&a3, &a3, &A) ||
                                csn_mul(&b3, &B, &B) ||
                                csn_mul(&b3, &b3, &B) ||
                                csn_sub(&b3, &b3, &B)) err = 1;
                        }
                        if (!err) {
                            if (csn_mul(&a3, &a3, &Mi) ||
                                csn_mul(&b3, &b3, &Mj) ||
                                csn_add(&tt, &a3, &b3) ||
                                csn_mul(&tt, &tt, &h[seg]) ||
                                csn_mul(&tt, &tt, &h[seg]) ||
                                csn_div(&tt, &tt, &six)) err = 1;
                        }
                        if (!err) {
                            if (csn_mul(&A, &A, &st.ys[seg]) ||
                                csn_mul(&B, &B, &st.ys[seg + 1]) ||
                                csn_add(&v.num, &A, &B) ||
                                csn_add(&v.num, &v.num, &tt)) err = 1;
                        }
                    }
                }
                free(st.xs); free(st.ys); free(h);
                free(cpr); free(dpr);
                if (err) { val_err(&v, 0); return v; }
                v.good = 1;
                return v;
            }

    val_err(&v, 4);     /* unreachable: the predicate gates */
    return v;
}
