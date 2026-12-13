/* fn_math.c - scalar/trig/discrete/random/fuzzy-atom functions
 * (the modularize split, 2026-12-13): the blocks moved VERBATIM
 * out of parse_primary; each owns a disjoint set of FN_ ids,
 * routed by parser.c's membership predicate. */
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <limits.h>
#include "cs.h"
#include "val.h"

/* ATAN2(y,x): the quadrant-aware angle (engineering batch A,
 * 2026-11-15).  x > 0: atan(y/x); x < 0: atan(y/x) +- pi by the sign
 * of y; x = 0: +-pi/2 by the sign of y; (0,0) is a domain error (the
 * C convention - the user's decision).  The result is in (-pi, pi]. */
static int eng_atan2(Csn *r, const Csn *y, const Csn *x)
{
    Csn zero, q, pi, two;
    int xs, ys, err;
    csn_zero(&zero);
    xs = csn_cmp(x, &zero);
    ys = csn_cmp(y, &zero);
    if (xs == 0 && ys == 0) return 1;           /* domain */
    if (xs > 0) {
        err = csn_div(&q, y, x);
        if (err) return err;
        return csn_atan(r, &q);
    }
    if (xs < 0) {
        err = csn_div(&q, y, x);
        if (err) return err;
        err = csn_atan(r, &q);
        if (err) return err;
        csn_pi(&pi);
        if (ys >= 0) return csn_add(r, r, &pi);
        return csn_sub(r, r, &pi);
    }
    /* x == 0: the vertical axis */
    csn_pi(&pi);
    csn_from_int(&two, 2);
    err = csn_div(r, &pi, &two);
    if (err) return err;
    if (ys < 0) csn_neg(r, r);
    return CSN_OK;
}

/* the PAIRED RANGE WALKER (engineering batch C, 2026-11-15): two
 * aligned ranges (the shapes must agree - the user's locked rule),
 * walked in row-major order.  The pairing policy differs by caller:
 * the statistics SKIP a pair when either side has no number, the
 * table functions treat a hole as an error - so the walker takes a
 * `holes` flag: 1 = skip text/empty pairs, 0 = Error 0.
 * Batch E splits the parse from the walk: DIFF/SPLINE take a
 * trailing scalar t that must be parsed BEFORE the walk. */

/* parse the two aligned ranges (and, with with_t, a trailing scalar
 * argument): 0 = ok, -1 = error (errp), -2 = shape mismatch */

/* ---- ISPRIME (engineering batch G, 2026-11-15): the deterministic
 * Miller-Rabin test with the 12 bases 2..37 - PROVEN exact for every
 * x < 3.3e24 (Sorenson-Webster), so within the 19-digit cap the
 * answer is not probabilistic.  The cap exists because modmul needs
 * the full product a*b to stay inside the 40-digit mantissa: with
 * m <= 1e19 the product reaches 1e38, at 20 digits it overflows.
 * x < 2 (including negatives) -> 0 (primality is a positive-integer
 * property); a fractional or unextractable x -> Error 0 (the EVEN/
 * ODD contract). ---- */
#define ISPRIME_MAXPOW10 "10000000000000000000"    /* 1e19: the cap */

/* t = (a*b) mod m, both a, b < m <= 1e19: the product is < 1e38,
 * inside the mantissa */
static int mr_modmul(Csn *r, const Csn *a, const Csn *b, const Csn *m)
{
    Csn t;
    int err;
    err = csn_mul(&t, a, b);
    if (err) return err;
    return csn_mod(r, &t, m);
}

/* r = a^e mod m, square-and-multiply; the exponent's bits are
 * extracted low-first (e <= 1e19 -> <= 64 bits) */
static int mr_modpow(Csn *r, const Csn *base, const Csn *e, const Csn *m)
{
    Csn bits[64], eb, two, t;
    int nb = 0, i, err;
    Csn acc;
    csn_copy(&eb, e);
    csn_from_int(&two, 2L);
    while (!csn_is_zero(&eb) && nb < 64) {
        if (csn_mod(&t, &eb, &two)) return CSN_ER_DOMAIN;
        csn_copy(&bits[nb++], &t);
        /* subtract the bit first: the remainder is EVEN, so the
         * division by 2 is exact - csn_div is the REAL quotient
         * (1/2 = 0.5), not the integer one */
        if (csn_sub(&eb, &eb, &t)) return CSN_ER_DOMAIN;
        if (csn_div(&eb, &eb, &two)) return CSN_ER_DOMAIN;
    }
    if (!csn_is_zero(&eb)) return CSN_ER_OVERFLOW;   /* > 64 bits */
    csn_from_int(&acc, 1L);
    for (i = nb - 1; i >= 0; i--) {
        err = mr_modmul(&acc, &acc, &acc, m);        /* square */
        if (err) return err;
        if (!csn_is_zero(&bits[i])) {
            err = mr_modmul(&acc, &acc, base, m);    /* multiply */
            if (err) return err;
        }
    }
    csn_copy(r, &acc);
    return CSN_OK;
}

/* the 12 deterministic bases */
static const int mr_bases[12] = { 2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37 };

/* 1 = prime, 0 = composite (deterministic under the cap); the
 * caller has validated the integer and the cap */
static int mr_test(const Csn *x)
{
    Csn one, d, m1, mm, t, base;
    int s, b;
    csn_from_int(&one, 1L);
    csn_copy(&mm, x);
    /* d = x-1, s = its 2-adic valuation */
    csn_sub(&d, &mm, &one);
    csn_copy(&m1, &d);                  /* x-1 */
    s = 0;
    {
        Csn two;
        csn_from_int(&two, 2L);
        for (;;) {
            Csn rem;
            if (csn_mod(&rem, &d, &two)) return 0;
            if (!csn_is_zero(&rem)) break;
            if (csn_div(&d, &d, &two)) return 0;
            s++;
        }
    }
    for (b = 0; b < 12; b++) {
        Csn acc;
        int j, ok = 0;
        csn_from_int(&base, (long) mr_bases[b]);
        if (csn_cmp(x, &base) == 0) return 1;        /* x IS the base */
        if (csn_mod(&t, x, &base)) return 0;
        if (csn_is_zero(&t)) return 0;               /* base | x */
        if (mr_modpow(&acc, &base, &d, &mm)) return 0;
        if (!csn_cmp(&acc, &one) || !csn_cmp(&acc, &m1))
            continue;                                /* this base passes */
        for (j = 0; j < s - 1; j++) {
            if (mr_modmul(&acc, &acc, &acc, &mm)) return 0;
            if (!csn_cmp(&acc, &m1)) { ok = 1; break; }
        }
        if (!ok) return 0;                           /* composite */
    }
    return 1;
}

/* ---- RAND / RANDF / SEED (engineering batch G, 2026-11-15): the

 * BCD linear congruential generator.  state = (state*a + c) mod
 * 10^40 with Hull-Dobell-complete constants (period exactly 10^40):
 * c coprime to 10, a == 1 (mod 20) - a-1 = ...460 is divisible by
 * 2, 5 and 4.  The update splits the state base 10^20 so every
 * product stays inside the 40-digit mantissa EXACTLY:
 *   lo = (s0*a + c) mod 10^20,  hi = (s1*a + carry) mod 10^20,
 * with s = s1*10^20 + s0.  The DRAW uses the HIGH digits (the low
 * digits of a decimal LCG are weak): hi20 = floor(state/10^20),
 * rejection-sampled against the range for perfect uniformity (the
 * rejection probability is below N/10^20 - practically never). ---- */
static Csn g_lcg;               /* the generator state */
static int g_lcg_seeded = 0;

#define LCG_A  "847562105789531461"          /* == 1 (mod 20) */
#define LCG_C  "1234567890123456789"         /* coprime to 10 */
#define LCG_P20 "100000000000000000000"      /* 10^20 */
#define LCG_P40 "10000000000000000000000000000000000000000"  /* 10^40 */

/* one update: state = (state*a + c) mod 10^40, exact */
static void lcg_update(void)
{
    Csn a, c, p20, p40, s1, s0, p0, p1, t, hi, lo, carry;
    csn_parse(LCG_A, &a);
    csn_parse(LCG_C, &c);
    csn_parse(LCG_P20, &p20);
    csn_parse(LCG_P40, &p40);
    /* the split: s1 = the HIGH digits (the floor - scale10 alone
     * would leave the fraction), s0 = state mod 10^20 */
    if (csn_scale10(&s1, &g_lcg, -20)) return;
    if (csn_floor(&s1, &s1)) return;
    if (csn_mod(&s0, &g_lcg, &p20)) return;
    /* the halves */
    if (csn_mul(&p0, &s0, &a)) return;          /* < 1e38 */
    if (csn_mul(&p1, &s1, &a)) return;          /* < 1e36 */
    if (csn_add(&t, &p0, &c)) return;           /* < 1.01e38 */
    if (csn_mod(&lo, &t, &p20)) return;
    if (csn_div(&carry, &t, &p20)) return;      /* exact: < 1.01e18 */
    if (csn_add(&hi, &p1, &carry)) return;      /* < 1.01e36 */
    if (csn_mod(&hi, &hi, &p20)) return;
    /* state = hi*10^20 + lo (< 10^40, no truncation) */
    if (csn_scale10(&hi, &hi, 20)) return;
    if (csn_add(&g_lcg, &hi, &lo)) return;
    if (csn_mod(&g_lcg, &g_lcg, &p40)) return;
}

/* the first-use seed: the wall clock mixed with the process CPU
 * clock - both ISO C89 (time/clock, <time.h>).  time_t's width is
 * implementation-defined, so the value enters through its DECIMAL
 * digit string (sprintf %lu of the unsigned magnitude), never
 * through a fixed-width integer. */
static void lcg_seed(void)
{
    time_t now = time(NULL);
    clock_t ck = clock();
    /* the clock magnitude as the seed.  NO negative-time branch: it
     * was unreachable paranoia, and Watcom's time_t is UNSIGNED
     * (W124 "comparison result always 0") - a pre-1970 clock would
     * wrap in the cast, which only perturbs an LCG seed. */
    unsigned long tu = (unsigned long) now;
    unsigned long ku = (unsigned long) (ck % 1000000L);
    char buf[32];
    Csn p20, p40, tt;
    sprintf(buf, "%lu", (unsigned long) tu);
    if (csn_parse(buf, &g_lcg) != CSN_OK) csn_from_int(&g_lcg, 1L);
    csn_parse(LCG_P20, &p20);
    csn_parse(LCG_P40, &p40);
    if (csn_scale10(&g_lcg, &g_lcg, 6)) return;         /* * 10^6 */
    csn_from_int(&tt, (long) ku);
    if (csn_add(&g_lcg, &g_lcg, &tt)) return;
    if (csn_mod(&g_lcg, &g_lcg, &p40)) return;
    lcg_update();                                       /* one stir */
    g_lcg_seeded = 1;
}

/* the uniform integer draw on [0, n-1] from the HIGH digits, with
 * rejection (n >= 1); 0 = ok */
static int lcg_draw(const Csn *n, Csn *out)
{
    Csn p20, q, lim, hi;
    int tries;
    csn_parse(LCG_P20, &p20);
    for (tries = 0; tries < 100; tries++) {
        lcg_update();
        if (csn_scale10(&hi, &g_lcg, -20)) return 1;
        if (csn_floor(&hi, &hi)) return 1;      /* the high 20 digits */
        if (csn_div(&q, &p20, n)) return 1;             /* floor */
        if (csn_mul(&lim, &q, n)) return 1;             /* <= 1e20 */
        if (csn_cmp(&hi, &lim) < 0) {
            if (csn_mod(out, &hi, n)) return 1;
            return 0;
        }
    }
    /* practically unreachable; the honest fallback */
    if (csn_mod(out, &hi, n)) return 1;
    return 0;
}

/* ---- CONV: the unit conversion table (engineering batch D,
 * 2026-11-15).  Every factor is an EXACT RATIONAL num/den to the
 * dimension's canonical unit; psi and HP are the exact defining
 * rationals (lbf and the foot-pound-second definitions), not the
 * rounded 16-digit standards.  Names are 7-bit ASCII (the string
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



Val cs_fn_math(int f, P *ps)
{
    Val v;
    memset(&v, 0, sizeof(v));

            if (f == FN_INVFACT) {
                /* INVFACT(y): the inverse factorial - exact integers
                 * walk, the rest solves ln Gamma(x+1) = ln y with
                 * Newton (the full BCD precision) */
                Val a = parse_numarg(ps);
                int err;
                if (!a.good) return a;
                skip_ws(&ps->p);
                if (*ps->p != ')') { val_err(&v, 3); val_free(&a); return v; }
                ps->p++;
                val_free(&v);
                err = csn_invfact(&v.num, &a.num);
                val_free(&a);
                if (err) { val_err(&v, 0); return v; }
                v.good = 1;
                return v;
            }

            if (f == FN_EVEN || f == FN_ODD) {
                /* EVEN(x)/ODD(x): 1 if the integer x is even/odd,
                 * 0 otherwise (user request 2026-11-15).  A
                 * fractional argument is Error 0 (the CHR contract).
                 * The PARITY is the parity of the LAST DIGIT - no
                 * native conversion at all, exact for any integer
                 * magnitude (the portability audit: the old path
                 * converted through long, wrong on 32-bit hosts) */
                Val a = parse_numarg(ps);
                Csn t;
                int last;
                if (!a.good) return a;
                skip_ws(&ps->p);
                if (*ps->p != ')') { val_err(&v, 3); val_free(&a); return v; }
                ps->p++;
                if (!csn_integer_part(&a.num, &t)) {
                    val_free(&a); val_err(&v, 0); return v;
                }
                last = (t.exp10 > t.ndig)
                           ? 0      /* the value ends in mantissa
                                     * zeros (1E+500: even!) */
                           : ((t.ndig > 0) ? t.nd[t.ndig - 1] : 0);
                val_free(&a);
                csn_from_int(&v.num,
                             f == FN_EVEN ? (long) (last % 2 == 0)
                                          : (long) (last % 2 != 0));
                v.good = 1;
                return v;
            }

            if (f == FN_ISPRIME) {
                /* ISPRIME(x): 1 for a prime, 0 otherwise (engineering
                 * batch G, 2026-11-15).  A fractional or oversized
                 * argument is Error 0 (the EVEN/ODD contract); more
                 * than 19 digits is Error 0 (the modmul cap); x < 2
                 * (including negatives) is 0. */
                Val a = parse_numarg(ps);
                Csn t, cap;
                if (!a.good) return a;
                skip_ws(&ps->p);
                if (*ps->p != ')') { val_err(&v, 3); val_free(&a); return v; }
                ps->p++;
                val_free(&v);
                csn_zero(&v.num);
                if (!csn_integer_part(&a.num, &t) ||
                    csn_cmp(&t, &a.num) != 0) {
                    val_free(&a); val_err(&v, 0); return v;
                }
                csn_parse(ISPRIME_MAXPOW10, &cap);
                if (csn_cmp(&t, &cap) >= 0) {
                    val_free(&a); val_err(&v, 0); return v;
                }
                val_free(&a);
                {
                    Csn two, tt;
                    /* the checks stay in BCD: a 19-digit value can
                     * exceed LONG_MAX (the csn_to_long_val round trip
                     * overflows) - mr_test consumes the Csn directly */
                    csn_from_int(&two, 2L);
                    if (csn_cmp(&t, &two) < 0) { v.good = 1; return v; }
                    if (csn_cmp(&t, &two) == 0) {
                        csn_from_int(&v.num, 1L);
                        v.good = 1;
                        return v;
                    }
                    if (!csn_mod(&tt, &t, &two) && csn_is_zero(&tt)) {
                        v.good = 1;                   /* even */
                        return v;
                    }
                }
                csn_from_int(&v.num, (long) mr_test(&t));
                v.good = 1;
                return v;
            }

            if (f == FN_CEIL || f == FN_FLOOR || f == FN_DB ||
                f == FN_DBM || f == FN_DBW || f == FN_LIN ||
                f == FN_STEP) {
                /* the one-argument engineering family (batch A,
                 * 2026-11-15).  DB/DBM/DBW require a POSITIVE argument
                 * (log of nonpositive is a domain); LIN is 10^(dB/20)
                 * and accepts any dB; STEP(0) = 1 (Heaviside at the
                 * origin - flagged convention). */
                Val a = parse_numarg(ps);
                Csn t, k, zero;
                int err = 0;
                if (!a.good) return a;
                skip_ws(&ps->p);
                if (*ps->p != ')') { val_err(&v, 3); val_free(&a); return v; }
                ps->p++;
                val_free(&v);
                csn_zero(&v.num);
                csn_zero(&zero);
                switch (f) {
                case FN_CEIL:
                    err = csn_ceil(&v.num, &a.num);
                    break;
                case FN_FLOOR:
                    err = csn_floor(&v.num, &a.num);
                    break;
                case FN_STEP:
                    csn_from_int(&v.num,
                                 csn_cmp(&a.num, &zero) < 0 ? 0L : 1L);
                    break;
                case FN_DB:
                case FN_DBM:
                case FN_DBW:
                    if (csn_cmp(&a.num, &zero) <= 0) { err = 1; break; }
                    err = csn_log10(&t, &a.num);
                    if (!err) {
                        csn_from_int(&k, f == FN_DB ? 20L : 10L);
                        err = csn_mul(&v.num, &k, &t);
                        if (!err && f == FN_DBM) {
                            csn_from_int(&k, 30L);
                            err = csn_add(&v.num, &v.num, &k);
                        }
                    }
                    break;
                case FN_LIN:
                    csn_from_int(&k, 20L);
                    err = csn_div(&t, &a.num, &k);
                    if (!err) {
                        csn_from_int(&k, 10L);
                        err = csn_pow(&v.num, &k, &t);
                    }
                    break;
                }
                val_free(&a);
                if (err) { val_err(&v, 0); return v; }
                v.good = 1;
                return v;
            }

            if (f == FN_CLAMP || f == FN_LERP || f == FN_UNLERP) {
                /* the three-argument engineering family (batch A):
                 * CLAMP(x,lo,hi) with lo > hi a domain error;
                 * LERP(a,b,t) = a + (b-a)*t (t outside [0,1]
                 * extrapolates - flagged); UNLERP(a,b,x) = (x-a)/(b-a)
                 * (b = a is a domain error). */
                Val a, b, c;
                Csn t, t2;
                int err;
                a = parse_numarg(ps);
                if (!a.good) return a;
                skip_ws(&ps->p);
                if (*ps->p != ',') { val_err(&v, 3); val_free(&a); return v; }
                ps->p++;
                b = parse_numarg(ps);
                if (!b.good) { val_free(&a); return b; }
                skip_ws(&ps->p);
                if (*ps->p != ',') {
                    val_err(&v, 3); val_free(&a); val_free(&b); return v;
                }
                ps->p++;
                c = parse_numarg(ps);
                if (!c.good) { val_free(&a); val_free(&b); return c; }
                skip_ws(&ps->p);
                if (*ps->p != ')') {
                    val_err(&v, 3);
                    val_free(&a); val_free(&b); val_free(&c);
                    return v;
                }
                ps->p++;
                val_free(&v);
                csn_zero(&v.num);
                err = 0;
                switch (f) {
                case FN_CLAMP:
                    if (csn_cmp(&b.num, &c.num) > 0) { err = 1; break; }
                    if (csn_cmp(&a.num, &b.num) < 0)
                        csn_copy(&v.num, &b.num);
                    else if (csn_cmp(&a.num, &c.num) > 0)
                        csn_copy(&v.num, &c.num);
                    else
                        csn_copy(&v.num, &a.num);
                    break;
                case FN_LERP:
                    err = csn_sub(&t, &b.num, &a.num);
                    if (!err) err = csn_mul(&t, &t, &c.num);
                    if (!err) err = csn_add(&v.num, &a.num, &t);
                    break;
                case FN_UNLERP:
                    err = csn_sub(&t, &b.num, &a.num);
                    if (!err) err = csn_sub(&t2, &c.num, &a.num);
                    if (!err) err = csn_div(&v.num, &t2, &t);
                    break;
                }
                val_free(&a); val_free(&b); val_free(&c);
                if (err) { val_err(&v, 0); return v; }
                v.good = 1;
                return v;
            }

            if (f == FN_DIST) {
                /* DIST(x1,y1,x2,y2): the point distance through the
                 * scaled hypot (batch A, 2026-11-15) */
                Val a, b, c, d;
                Csn dx, dy;
                int err;
                a = parse_numarg(ps);
                if (!a.good) return a;
                skip_ws(&ps->p);
                if (*ps->p != ',') { val_err(&v, 3); val_free(&a); return v; }
                ps->p++;
                b = parse_numarg(ps);
                if (!b.good) { val_free(&a); return b; }
                skip_ws(&ps->p);
                if (*ps->p != ',') {
                    val_err(&v, 3); val_free(&a); val_free(&b); return v;
                }
                ps->p++;
                c = parse_numarg(ps);
                if (!c.good) { val_free(&a); val_free(&b); return c; }
                skip_ws(&ps->p);
                if (*ps->p != ',') {
                    val_err(&v, 3);
                    val_free(&a); val_free(&b); val_free(&c); return v;
                }
                ps->p++;
                d = parse_numarg(ps);
                if (!d.good) {
                    val_free(&a); val_free(&b); val_free(&c); return d;
                }
                skip_ws(&ps->p);
                if (*ps->p != ')') {
                    val_err(&v, 3);
                    val_free(&a); val_free(&b); val_free(&c); val_free(&d);
                    return v;
                }
                ps->p++;
                val_free(&v);
                csn_zero(&v.num);
                err = csn_sub(&dx, &c.num, &a.num);       /* x2-x1 */
                if (!err) err = csn_sub(&dy, &d.num, &b.num);  /* y2-y1 */
                if (!err) err = csn_hypot(&v.num, &dx, &dy);
                val_free(&a); val_free(&b); val_free(&c); val_free(&d);
                if (err) { val_err(&v, 0); return v; }
                v.good = 1;
                return v;
            }

            if (f == FN_FNOT) {
                /* NOT(x): the Zadeh negation 1-x (fuzzy Boolean
                 * algebra, user request 2026-11-15).  The operand
                 * must be in [0,1]; outside is Error 0. */
                Val a = parse_numarg(ps);
                Csn one;
                int err;
                if (!a.good) return a;
                skip_ws(&ps->p);
                if (*ps->p != ')') { val_err(&v, 3); val_free(&a); return v; }
                ps->p++;
                if (csn_cmp(&a.num, &cs_fuzzy_zero) < 0 ||
                    csn_cmp(&a.num, &cs_fuzzy_one) > 0) {
                    val_free(&a); val_err(&v, 0); return v;
                }
                csn_from_int(&one, 1);
                err = csn_sub(&v.num, &one, &a.num);
                val_free(&a);
                if (err) { val_err(&v, 0); return v; }
                v.good = 1;
                return v;
            }

            if (f == FN_FXOR) {
                /* XOR(x,y): the Zadeh exclusive-or
                 * MAX(MIN(x,1-y),MIN(1-x,y)) - exactly two arguments
                 * (2026-11-15) */
                Val a = parse_numarg(ps);
                Val b;
                Csn one, na, nb, m1, m2;
                int err;
                if (!a.good) return a;
                skip_ws(&ps->p);
                if (*ps->p != ',') { val_err(&v, 3); val_free(&a); return v; }
                ps->p++;
                b = parse_numarg(ps);
                if (!b.good) { val_free(&a); return b; }
                skip_ws(&ps->p);
                if (*ps->p != ')') { val_err(&v, 3); val_free(&a); val_free(&b); return v; }
                ps->p++;
                if (csn_cmp(&a.num, &cs_fuzzy_zero) < 0 ||
                    csn_cmp(&a.num, &cs_fuzzy_one) > 0 ||
                    csn_cmp(&b.num, &cs_fuzzy_zero) < 0 ||
                    csn_cmp(&b.num, &cs_fuzzy_one) > 0) {
                    val_free(&a); val_free(&b); val_err(&v, 0); return v;
                }
                csn_from_int(&one, 1);
                err = csn_sub(&na, &one, &a.num);
                if (!err) err = csn_sub(&nb, &one, &b.num);
                /* m1 = MIN(x, 1-y), m2 = MIN(1-x, y) (the exact BCD min) */
                if (!err) {
                    if (csn_cmp(&a.num, &nb) < 0) csn_copy(&m1, &a.num);
                    else csn_copy(&m1, &nb);
                    if (csn_cmp(&na, &b.num) < 0) csn_copy(&m2, &na);
                    else csn_copy(&m2, &b.num);
                    if (csn_cmp(&m1, &m2) > 0) csn_copy(&v.num, &m1);
                    else csn_copy(&v.num, &m2);
                }
                val_free(&a); val_free(&b);
                if (err) { val_err(&v, 0); return v; }
                v.good = 1;
                return v;
            }

            if (f == FN_MOD || f == FN_POWER || f == FN_COMBIN ||
                f == FN_PERMUT || f == FN_GCD || f == FN_LCM ||
                f == FN_ROUND || f == FN_TRUNC ||
                f == FN_NCR || f == FN_NPR ||
                f == FN_HYPOT || f == FN_ATAN2) {
                Val a2;
                int err;
                Val a = parse_numarg(ps);
                if (!a.good) return a;
                skip_ws(&ps->p);
                if (*ps->p != ',') { val_err(&v, 3); val_free(&a); return v; }
                ps->p++;
                a2 = parse_numarg(ps);
                if (!a2.good) { val_free(&a); val_free(&a2); return a2; }
                skip_ws(&ps->p);
                if (*ps->p != ')') { val_err(&v, 3); val_free(&a); val_free(&a2); return v; }
                ps->p++;
                val_free(&v);
                switch (f) {
                case FN_MOD:
                    err = csn_mod(&v.num, &a.num, &a2.num);
                    break;
                case FN_POWER:
                    err = csn_pow(&v.num, &a.num, &a2.num);
                    break;
                case FN_COMBIN:
                case FN_NCR:
                    err = csn_comb(&v.num, &a.num, &a2.num);
                    break;
                case FN_PERMUT:
                case FN_NPR:
                    err = csn_perm(&v.num, &a.num, &a2.num);
                    break;
                case FN_GCD:
                    err = csn_gcd(&v.num, &a.num, &a2.num);
                    break;
                case FN_LCM:
                    err = csn_lcm(&v.num, &a.num, &a2.num);
                    break;
                case FN_ROUND:
                    err = csn_round(&v.num, &a.num, &a2.num);
                    break;
                case FN_HYPOT:
                    err = csn_hypot(&v.num, &a.num, &a2.num);
                    break;
                case FN_ATAN2:
                    err = eng_atan2(&v.num, &a.num, &a2.num);
                    break;
                default:
                    err = csn_trunc(&v.num, &a.num, &a2.num);
                    break;
                }
                val_free(&a); val_free(&a2);
                if (err) {
                    /* div by zero (MOD 0) and overflow use Error 0;
                     * domain errors (fact limits) also map to Error 0 */
                    val_err(&v, 0);
                    return v;
                }
                v.good = 1;
                return v;
            }

            /* SQRT LOG LN ABS EXP first */
            if (f == FN_SQRT || f == FN_LOG || f == FN_LN ||
                f == FN_ABS || f == FN_EXP ||
                f == FN_SIN || f == FN_COS || f == FN_TAN ||
                f == FN_ASIN || f == FN_ACOS || f == FN_ATAN ||
                f == FN_SIGN || f == FN_SGN || f == FN_DEGREES ||
                f == FN_DEG || f == FN_RADIANS ||
                f == FN_RAD || f == FN_FACT ||
                f == FN_INTG || f == FN_FRAC) {
                int err;
                Val a = parse_numarg(ps);
                if (!a.good) return a;
                skip_ws(&ps->p);
                if (*ps->p != ')') { val_err(&v, 3); val_free(&a); return v; }
                ps->p++;
                val_free(&v);
                switch (f) {
                case FN_SQRT:
                    if (a.num.sign && !csn_is_zero(&a.num)) { val_err(&v, 0); val_free(&a); return v; }
                    err = csn_sqrt(&v.num, &a.num);
                    break;
                case FN_LOG:
                    if (csn_is_zero(&a.num) || a.num.sign) { val_err(&v, 0); val_free(&a); return v; }
                    err = csn_log10(&v.num, &a.num);
                    break;
                case FN_LN:
                    if (csn_is_zero(&a.num) || a.num.sign) { val_err(&v, 0); val_free(&a); return v; }
                    err = csn_ln(&v.num, &a.num);
                    break;
                case FN_ABS:
                    csn_abs(&v.num, &a.num);
                    err = CSN_OK;
                    break;
                case FN_SIGN:
                case FN_SGN:
                    err = csn_sign(&v.num, &a.num);
                    break;
                case FN_DEGREES:
                case FN_DEG:
                    err = csn_degrees(&v.num, &a.num);
                    break;
                case FN_RADIANS:
                case FN_RAD:
                    err = csn_radians(&v.num, &a.num);
                    break;
                case FN_FACT:
                    err = csn_fact(&v.num, &a.num);
                    break;
                case FN_INTG:
                    /* the integer part: truncate toward zero (the
                     * manual's truncate rule) */
                    {
                        Csn zero;
                        csn_zero(&zero);
                        err = csn_trunc(&v.num, &a.num, &zero);
                    }
                    break;
                case FN_FRAC:
                    /* the fractional part, sign-preserving:
                     * FRAC(x) = x - INTG(x)  (-3.5 -> -0.5) */
                    {
                        Csn zero, t;
                        csn_zero(&zero);
                        err = csn_trunc(&t, &a.num, &zero);
                        if (!err) err = csn_sub(&v.num, &a.num, &t);
                    }
                    break;
                case FN_SIN:
                    err = csn_sin(&v.num, &a.num);
                    break;
                case FN_COS:
                    err = csn_cos(&v.num, &a.num);
                    break;
                case FN_TAN:
                    err = csn_tan(&v.num, &a.num);
                    break;
                case FN_ASIN:
                    err = csn_asin(&v.num, &a.num);
                    break;
                case FN_ACOS:
                    err = csn_acos(&v.num, &a.num);
                    break;
                case FN_ATAN:
                    err = csn_atan(&v.num, &a.num);
                    break;
                default:
                    err = csn_exp(&v.num, &a.num);   /* overflow -> range error */
                    break;
                }
                val_free(&a);
                if (err) { val_err(&v, 0); return v; }
                v.good = 1;
                return v;
            }

            /* RAND(min,max) / RANDF(min,max) / SEED(x) (engineering
             * batch G, 2026-11-15).  RAND: a uniform INTEGER on
             * [min,max] - the bounds truncate OUTWARD (floor/ceil)
             * so the interval stays covered, min > max swaps.  RANDF:
             * a uniform real on [min,max) (the max is excluded by
             * construction - flagged).  SEED: sets the state, returns
             * the value; entries calling any of the three are
             * volatile-flagged at commit. */
            if (f == FN_RAND || f == FN_RANDF) {
                Val a, b;
                Csn mnl, mxl, n, r, diff;
                int err;
                a = parse_numarg(ps);
                if (!a.good) return a;
                skip_ws(&ps->p);
                if (*ps->p != ',') { val_err(&v, 3); val_free(&a); return v; }
                ps->p++;
                b = parse_numarg(ps);
                if (!b.good) { val_free(&a); return b; }
                skip_ws(&ps->p);
                if (*ps->p != ')') {
                    val_err(&v, 3); val_free(&a); val_free(&b);
                    return v;
                }
                ps->p++;
                val_free(&v);
                csn_zero(&v.num);
                if (!g_lcg_seeded) lcg_seed();
                err = 0;
                if (f == FN_RAND) {
                    /* truncate outward: floor(min), ceil(max) */
                    if (csn_floor(&mnl, &a.num) ||
                        csn_ceil(&mxl, &b.num)) err = 1;
                    if (!err && csn_cmp(&mnl, &mxl) > 0) {
                        csn_copy(&r, &mnl);
                        csn_copy(&mnl, &mxl);
                        csn_copy(&mxl, &r);
                    }
                    if (!err) err = csn_sub(&n, &mxl, &mnl);
                    if (!err) {
                        Csn one;
                        csn_from_int(&one, 1L);
                        if (csn_add(&n, &n, &one)) err = 1;
                    }
                    /* N == 1 draws r = 0 -> the fixed value */
                    if (!err) {
                        if (lcg_draw(&n, &r)) err = 1;
                        if (!err && csn_add(&v.num, &mnl, &r)) err = 1;
                    }
                } else {
                    /* RANDF: the raw bounds, [min, max) */
                    if (csn_cmp(&a.num, &b.num) > 0) {
                        csn_copy(&r, &a.num);
                        csn_copy(&mnl, &b.num);
                        csn_copy(&mxl, &r);
                    } else {
                        csn_copy(&mnl, &a.num);
                        csn_copy(&mxl, &b.num);
                    }
                    if (csn_cmp(&mnl, &mxl) == 0) {
                        csn_copy(&v.num, &mnl);
                    } else {
                        Csn frac, hi;
                        if (csn_sub(&diff, &mxl, &mnl)) err = 1;
                        if (!err) {
                            lcg_update();
                            if (csn_scale10(&hi, &g_lcg, -20)) err = 1;
                            if (!err && csn_floor(&hi, &hi)) err = 1;
                            /* frac = hi20 * 10^-20, in [0,1) - the
                             * HIGH digits, like the integer draw */
                            if (!err &&
                                csn_scale10(&frac, &hi, -20)) err = 1;
                        }
                        if (!err && csn_mul(&r, &diff, &frac)) err = 1;
                        if (!err && csn_add(&v.num, &mnl, &r)) err = 1;
                    }
                }
                val_free(&a); val_free(&b);
                if (err) { val_err(&v, 0); return v; }
                v.good = 1;
                return v;
            }

            if (f == FN_SEED) {
                Val a = parse_numarg(ps);
                Csn p40;
                if (!a.good) return a;
                skip_ws(&ps->p);
                if (*ps->p != ')') { val_err(&v, 3); val_free(&a); return v; }
                ps->p++;
                val_free(&v);
                csn_copy(&v.num, &a.num);           /* returns the value */
                csn_parse(LCG_P40, &p40);
                if (!csn_mod(&g_lcg, &a.num, &p40) &&
                    g_lcg.sign) {
                    Csn tt;
                    csn_copy(&tt, &g_lcg);
                    csn_sub(&g_lcg, &tt, &p40);     /* negative state
                                                       wraps positive */
                    csn_neg(&g_lcg, &g_lcg);
                }
                g_lcg_seeded = 1;
                val_free(&a);
                v.good = 1;
                return v;
            }

    val_err(&v, 4);     /* unreachable: the predicate gates */
    return v;
}
