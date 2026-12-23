/* fn_stats.c - streaming aggregates, median/percentile, regression, correlation
 * (the modularize split, 2026-12-13): the blocks moved VERBATIM
 * out of parse_primary; each owns a disjoint set of FN_ ids,
 * routed by parser.c's membership predicate. */
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <limits.h>
#include "cs.h"
#include "val.h"

/* the CORR/RSQ accumulators (the TWO-PASS CENTERED form, the user's
 * report 2026-11-16: the raw n*sxx - sx^2 form cancels catastrophically
 * when the values have large offsets but small variations; the means
 * come first, then the centered deviations).  Pass 1: the means. */
struct corr_mean {
    Csn sx, sy;
    long n;
};

static int corr_mean_visit(void *ctx, const Csn *x, const Csn *y)
{
    struct corr_mean *cm = (struct corr_mean *) ctx;
    int err;
    err = csn_add(&cm->sx, &cm->sx, x);
    if (err) return 1;
    err = csn_add(&cm->sy, &cm->sy, y);
    if (err) return 1;
    cm->n++;
    return 0;
}

/* pass 2: the centered deviations from the means */
struct corr_cen {
    Csn mx, my;
    Csn sxy, sxx, syy;
    long n;
};

static int corr_cen_visit(void *ctx, const Csn *x, const Csn *y)
{
    struct corr_cen *cc = (struct corr_cen *) ctx;
    Csn dx, dy, t;
    int err;
    err = csn_sub(&dx, x, &cc->mx);
    if (err) return 1;
    err = csn_sub(&dy, y, &cc->my);
    if (err) return 1;
    err = csn_mul(&t, &dx, &dx);
    if (err) return 1;
    err = csn_add(&cc->sxx, &cc->sxx, &t);
    if (err) return 1;
    err = csn_mul(&t, &dy, &dy);
    if (err) return 1;
    err = csn_add(&cc->syy, &cc->syy, &t);
    if (err) return 1;
    err = csn_mul(&t, &dx, &dy);
    if (err) return 1;
    err = csn_add(&cc->sxy, &cc->sxy, &t);
    if (err) return 1;
    cc->n++;
    return 0;
}

/* the INTEG accumulator: the trapezoidal rule over consecutive
 * pairs; x must be STRICTLY increasing in walk order (the user's
 * locked rule) and every pair must be numeric (holes are errors) */
struct integ_acc {
    Csn total;
    Csn px, py;         /* the previous x, y */
    long n;
};

static int integ_visit(void *ctx, const Csn *x, const Csn *y)
{
    struct integ_acc *ia = (struct integ_acc *) ctx;
    Csn dx, sy2, t;
    int err;
    if (ia->n > 0) {
        err = csn_sub(&dx, x, &ia->px);
        if (err) return 1;
        if (csn_is_zero(&dx) || dx.sign) return 1;   /* not increasing */
        err = csn_add(&sy2, &ia->py, y);
        if (err) return 1;
        err = csn_mul(&t, &dx, &sy2);
        if (err) return 1;
        {
            Csn two;
            csn_from_int(&two, 2L);
            err = csn_div(&t, &t, &two);
            if (err) return 1;
        }
        err = csn_add(&ia->total, &ia->total, &t);
        if (err) return 1;
    }
    csn_copy(&ia->px, x);
    csn_copy(&ia->py, y);
    ia->n++;
    return 0;
}


/* the specialized folds live in their OWN frames (the stabilization
 * work order's stack investigation): agg_item's automatic storage
 * stays sized for the common SUM/MIN/MAX/CNT path, and the XOR/
 * HYPOT/PRODUCT temporaries exist only when those functions run.
 * Each returns -1 = ok, else the error code; the accumulator state
 * is the caller's CsAgg (nesting-safe - no shared statics). */

static int agg_xor(CsAgg *ag, const Csn *num)
{
    Csn one, na, nb, m1, m2;
    int err;
    if (csn_cmp(num, &cs_fuzzy_zero) < 0 ||
        csn_cmp(num, &cs_fuzzy_one) > 0) return 0;
    csn_from_int(&one, 1);
    err = csn_sub(&na, &one, &ag->sum);        /* 1 - acc */
    if (err) return 0;
    err = csn_sub(&nb, &one, num);             /* 1 - x */
    if (err) return 0;
    if (csn_cmp(&ag->sum, &nb) < 0) csn_copy(&m1, &ag->sum);
    else csn_copy(&m1, &nb);
    if (csn_cmp(&na, num) < 0) csn_copy(&m2, &na);
    else csn_copy(&m2, num);
    if (csn_cmp(&m1, &m2) > 0) csn_copy(&ag->sum, &m1);
    else csn_copy(&ag->sum, &m2);
    return -1;
}

static int agg_hypot(CsAgg *ag, const Csn *num)
{
    Csn t, q;
    int err;
    csn_copy(&t, num);
    t.sign = 0;                                /* |x| */
    /* THE SCALE (stabilized 2026-12-23): the FIRST NONZERO
     * contribution establishes it at ANY exponent sign - the old
     * zero-initialized ksc only ever grew from 0, so an
     * all-negative-exponent sequence (3E-501...) squared its
     * operands unscaled and underflowed to 0.  Leading zeros
     * establish nothing (their exp10 is 0); a larger exponent
     * rescales EXACTLY afterwards (a shift; k grows monotonically
     * so the shift never overflows). */
    if (!csn_is_zero(&t)) {
        if (csn_is_zero(&ag->sum)) {
            ag->u.ksc = t.exp10;
        } else if (t.exp10 > ag->u.ksc) {
            err = csn_scale10(&ag->sum, &ag->sum,
                              2 * (ag->u.ksc - t.exp10));
            if (err) return 0;
            ag->u.ksc = t.exp10;
        }
    }
    err = csn_scale10(&t, &t, -ag->u.ksc);     /* xs = |x|/10^k */
    if (err) return 0;                         /* overflow: |x|/10^k */
                                               /* > EMAX is the */
                                               /* true-result case */
    err = csn_mul(&q, &t, &t);                 /* xs^2 <= 1 */
    if (err) return 0;
    err = csn_add(&ag->sum, &ag->sum, &q);
    if (err) return 0;
    return -1;
}

static int agg_product(CsAgg *ag, const Csn *num)
{
    Csn factor;
    int err, ae, fe;
    /* the STABLE streaming product (stabilized 2026-12-23; the FINAL
     * correction 2026-12-23): BOTH multiplication operands are
     * normalized to their own mantissas (exact decimal shifts) and
     * BOTH exponents bank in u.pexp - the old code pre-scaled only
     * the accumulator, so an operand at the LOWER exponent boundary
     * (0.1E-999: the smallest representable value is 0.1*10^-999)
     * pulled the product below -999 inside csn_mul and the lost
     * mantissa could never be recovered.  With both operands in
     * [0.1, 1) the product stays in [0.01, 1) - no intermediate
     * exponent event at all.  The true running product is
     * acc * 10^pexp at all times.  The identity 1 start makes a
     * no-numeric range give 1 (the user's call).  A zero factor
     * zeroes the accumulator and LATER operands keep evaluating. */
    if (csn_is_zero(num)) { csn_zero(&ag->sum); return -1; }
    if (!csn_is_zero(&ag->sum)) {
        csn_copy(&factor, num);        /* never in place: num may be a
                                        * cell's own numeric storage */
        ae = ag->sum.exp10;
        fe = factor.exp10;
        err = csn_scale10(&ag->sum, &ag->sum, -ae);
        if (err) return 0;
        err = csn_scale10(&factor, &factor, -fe);
        if (err) return 0;
        ag->u.pexp += (long) ae + (long) fe;
        err = csn_mul(&ag->sum, &ag->sum, &factor);
        if (err) return 0;
    }
    return -1;
}

/* -1 = ok, else the error code (0 = the value-range class) */
static int agg_item(CsAgg *ag, int f, const Csn *num)
{
    int err;
    Csn t, nn, delta, adj, d2;
    switch (f) {
    case FN_SUM:
    case FN_AVG:
        err = csn_add(&ag->sum, &ag->sum, num);
        if (err) return 0;
        break;
    case FN_MAX:
        if (!ag->started || csn_cmp(num, &ag->ext) > 0)
            csn_copy(&ag->ext, num);
        break;
    case FN_MIN:
        if (!ag->started || csn_cmp(num, &ag->ext) < 0)
            csn_copy(&ag->ext, num);
        break;
    case FN_FAND:
        /* the fuzzy conjunction: MIN with the [0,1] domain check
         * (the threshold is NEVER applied here, 2026-11-15) */
        if (csn_cmp(num, &cs_fuzzy_zero) < 0 ||
            csn_cmp(num, &cs_fuzzy_one) > 0) return 0;
        if (!ag->started || csn_cmp(num, &ag->ext) < 0)
            csn_copy(&ag->ext, num);
        break;
    case FN_FOR:
        /* the fuzzy disjunction: MAX with the [0,1] domain check */
        if (csn_cmp(num, &cs_fuzzy_zero) < 0 ||
            csn_cmp(num, &cs_fuzzy_one) > 0) return 0;
        if (!ag->started || csn_cmp(num, &ag->ext) > 0)
            csn_copy(&ag->ext, num);
        break;
    case FN_GCD:
        /* the running GCD (variadic; stabilized 2026-12-23): EVERY
         * operand validates first - including the first one, single
         * operands, range cells and zeros (the old first-operand
         * copy path skipped the check: GCD(1.5) returned 1.5,
         * GCD(1000000000000) returned a value).  Zero operands are
         * VALID but skip the math; the all-zero domain rule applies
         * at finalization (GCD(0) = 0, GCD(0,0) = Error 0,
         * GCD(0,0,6) = 6). */
        if (csn_gcd_ok(num)) return 0;
        if (csn_is_zero(num)) break;
        if (!ag->started) {
            csn_copy(&t, num);
            t.sign = 0;
            csn_copy(&ag->sum, &t);
            break;
        }
        err = csn_gcd(&ag->sum, &ag->sum, num);
        if (err) return 0;
        break;
    case FN_LCM:
        /* the running LCM: the identity 1 start (the no-data rule -
         * the user's PRODUCT decision generalized); a zero operand
         * zeroes the whole LCM (the existing convention); the
         * |a|/g*b rule keeps intermediates small and the 12-digit
         * cap fires per step */
        err = csn_lcm(&ag->sum, &ag->sum, num);
        if (err) return 0;
        break;
    case FN_PRODUCT:
        /* the stable streaming product (the details in agg_product) */
        err = agg_product(ag, num);
        if (err >= 0) return err;
        break;
    case FN_FXOR:
        /* the variadic Zadeh XOR: the binary op applied successively,
         * left to right; the identity 0 (XOR(0,x) = x); every operand
         * in [0,1] - a late violation is still Error 0 (the stream
         * keeps evaluating; no threshold conversion) */
        err = agg_xor(ag, num);
        if (err >= 0) return err;
        break;
    case FN_HYPOT:
        /* the n-arg hypot: the POWER-OF-TEN scaled sum of squares
         * (the details in agg_hypot) */
        err = agg_hypot(ag, num);
        if (err >= 0) return err;
        break;
        /* NOTE: the helper results RETURN THROUGH THE TAIL - the
         * cnt/started bookkeeping below must run for every mode
         * (an early return here made the finalizer see cnt == 0:
         * XOR/HYPOT answered 0 and PRODUCT answered 1 - the
         * refactor's own regression, caught by the pins). */
    case FN_SUMSQ:
    case FN_RMS:
        /* the running sum of squares (engineering batch B) */
        err = csn_mul(&t, num, num);
        if (err) return 0;
        err = csn_add(&ag->sumsq, &ag->sumsq, &t);
        if (err) return 0;
        break;
    case FN_SUMABS:
    case FN_SUMPOS:
    case FN_SUMNEG:
    case FN_MAXABS:
    case FN_MINABS:
        /* the abs family (user spec 2026-11-17): the |x| transform is
         * a sign-bit clear on a local copy - one accumulator field
         * per mode, no arrays */
        csn_copy(&t, num);
        t.sign = 0;                      /* |x| */
        if (f == FN_SUMPOS && csn_cmp(num, &cs_fuzzy_zero) <= 0)
            break;                       /* zeros add nothing */
        if (f == FN_SUMNEG && csn_cmp(num, &cs_fuzzy_zero) >= 0)
            break;                       /* the magnitudes only */
        if (f == FN_SUMABS || f == FN_SUMPOS || f == FN_SUMNEG) {
            err = csn_add(&ag->sum, &ag->sum, &t);
            if (err) return 0;
        } else if (f == FN_MAXABS) {
            if (!ag->started || csn_cmp(&t, &ag->ext) > 0)
                csn_copy(&ag->ext, &t);
        } else {                         /* FN_MINABS */
            if (!ag->started || csn_cmp(&t, &ag->ext) < 0)
                csn_copy(&ag->ext, &t);
        }
        break;
    case FN_VAR:
    case FN_VARP:
    case FN_STDEV:
    case FN_STDEVP:
        /* Welford's single pass: mean += (x-mean)/n;
         * M2 += (x-mean_old)*(x-mean_new) - numerically stable and
         * streaming (no buffer, no second walk).  An intermediate
         * overflow/underflow is the family's Error 0. */
        csn_from_int(&nn, (long) ag->cnt + 1);
        err = csn_sub(&delta, num, &ag->mean);
        if (err) return 0;
        err = csn_div(&adj, &delta, &nn);
        if (err) return 0;
        err = csn_add(&ag->mean, &ag->mean, &adj);
        if (err) return 0;
        err = csn_sub(&adj, num, &ag->mean);
        if (err) return 0;
        err = csn_mul(&d2, &delta, &adj);
        if (err) return 0;
        err = csn_add(&ag->m2, &ag->m2, &d2);
        if (err) return 0;
        break;
    default:
        break;                      /* CNT counts only */
    }
    ag->cnt++;
    ag->started = 1;
    return -1;
}

/* stream the argument list: Numbers (also dereferenced References) and
 * Bool values aggregate, Strings are rejected (Error 6 - the strict
 * mixing rule), a Range walks its numeric cells (an error cell in the
 * range is Error 0).  -1 = ok. */

static int parse_stream(P *ps, int f, CsAgg *ag)
{
    for (;;) {
        Val v;
        int e;
        memset(&v, 0, sizeof(v));
        csn_zero(&v.num);
        v = parse_condexpr(ps);
        if (!v.good) { e = v.err; val_free(&v); return e ? e : 0; }
        if (v.type == VT_RANGE) {
            int c, r;
            for (r = v.rng.start.row; r <= v.rng.end.row; r++)
                for (c = v.rng.start.col; c <= v.rng.end.col; c++) {
                    Cell *cl = cs_getcell(c, r);
                    if (!cl) continue;
                    /* a string-result formula cell is a TEXT value in
                     * the range: skipped like text (2026-11-13) */
                    if (cl->type == CE_NUM && !cl->iserr && !cl->strres) {
                        e = agg_item(ag, f, &cl->val);
                        if (e >= 0) { val_free(&v); return e; }
                    } else if (cl->iserr && !cl->strres) {
                        val_free(&v); return 0;
                    }
                }
        } else {
            e = val_deref(&v);
            if (e >= 0) { val_free(&v); return e; }
            /* the STRICT mixing rule (user-refined 2026-11-13): a
             * directly-entered String argument in a numeric list is an
             * error (ranges SKIP their non-numerics instead - the
             * documented MED/SUM semantics) */
            if (v.type == VT_STR) { val_free(&v); return 6; }
            e = agg_item(ag, f, &v.num);
            if (e >= 0) { val_free(&v); return e; }
        }
        val_free(&v);
        skip_ws(&ps->p);
        if (*ps->p == ',') { ps->p++; continue; }
        break;
    }
    return -1;
}

/* MED's collector: a bounded heap buffer (MED_MAX values).  A range
 * beyond the bound is an ERROR (Error 0) - never a silently truncated
 * median (user spec 2026-11-14). */
#define MED_MAX 512
/* collect ONE argument (a range's numerics, or a scalar) into the
 * bounded buffer: -1 = ok, else the error code.  The buffer grows to
 * MED_MAX; beyond the bound is Error 0 (a silently truncated result
 * would be a lie).  Shared by MED, PCT and QUART. */

static int med_collect_val(Val *v, Csn **bufp, int *capp, int *cnt);

static int med_collect_arg(P *ps, Csn **bufp, int *capp, int *cnt)
{
    Val v;
    int e;
    memset(&v, 0, sizeof(v));
    csn_zero(&v.num);
    v = parse_condexpr(ps);
    if (!v.good) { e = v.err; val_free(&v); return e ? e : 0; }
    e = med_collect_val(&v, bufp, capp, cnt);
    val_free(&v);
    return e;
}

/* collect ONE PARSED argument (a range's numerics or a scalar) into
 * the bounded buffer: -1 = ok, else the error code.  The caller owns
 * *v on every path (frees it).  Shared by MED, PCT and QUART - the
 * PCT/QUART trailing-parameter loop needs the argument PARSED so the
 * following delimiter can decide its role (the stabilization batch:
 * the old blind collection could not tell the last syntactic
 * argument from the last numeric). */
static int med_collect_val(Val *v, Csn **bufp, int *capp, int *cnt)
{
    int n = *cnt;
    int e;
    if (v->type == VT_RANGE) {
        int c, r;
        for (r = v->rng.start.row; r <= v->rng.end.row; r++)
            for (c = v->rng.start.col; c <= v->rng.end.col; c++) {
                Cell *cl = cs_getcell(c, r);
                if (!cl) continue;
                if (cl->type == CE_NUM && !cl->iserr && !cl->strres) {
                    Csn *ne;
                    if (n == *capp) {
                        *capp *= 2;
                        if (*capp > MED_MAX) *capp = MED_MAX;
                        if (n >= *capp) return 0;
                        ne = (Csn *) realloc(*bufp,
                                (size_t) *capp * sizeof(Csn));
                        if (!ne) return 0;
                        *bufp = ne;
                    }
                    csn_copy(&(*bufp)[n++], &cl->val);
                } else if (cl->iserr && !cl->strres) {
                    return 0;
                }
            }
    } else {
        e = val_deref(v);
        if (e >= 0) return e;
        if (v->type == VT_STR) return 6;
        {
            Csn *ne;
            if (n == *capp) {
                *capp *= 2;
                if (*capp > MED_MAX) *capp = MED_MAX;
                if (n >= *capp) return 0;
                ne = (Csn *) realloc(*bufp, (size_t) *capp * sizeof(Csn));
                if (!ne) return 0;
                *bufp = ne;
            }
            csn_copy(&(*bufp)[n++], &v->num);
        }
    }
    *cnt = n;
    return -1;
}

/* the argument LIST (MED): every argument collected in order */

static int parse_med_collect(P *ps, Csn **bufp, int *capp, int *cnt)
{
    for (;;) {
        int e = med_collect_arg(ps, bufp, capp, cnt);
        if (e >= 0) return e;
        skip_ws(&ps->p);
        if (*ps->p == ',') { ps->p++; continue; }
        break;
    }
    return -1;
}



Val cs_fn_stats(int f, P *ps)
{
    Val v;
    memset(&v, 0, sizeof(v));

            if (f == FN_SLOPE) {
                if (*ps->p == ')') ps->p++;
                else { val_err(&v, 6); return v; }
                if (!g_reg_ok) { val_err(&v, 9); return v; }
                val_free(&v);
                csn_copy(&v.num, &g_reg_slope); v.good = 1;
                return v;
            }

            if (f == FN_PROJ || f == FN_DEPD) {
                Val a = parse_numarg(ps);
                Val t;
                int err;
                if (!a.good) return a;
                skip_ws(&ps->p);
                if (*ps->p != ')') { val_err(&v, 3); val_free(&a); return v; }
                ps->p++;
                if (!g_reg_ok) { val_err(&v, 9); return v; }
                val_free(&v);
                if (f == FN_PROJ) {
                    err = csn_mul(&t.num, &g_reg_slope, &a.num);
                    if (err) { val_free(&a); val_err(&v, 255); return v; }
                    err = csn_add(&v.num, &g_reg_icept, &t.num);
                    if (err) { val_free(&a); val_err(&v, 255); return v; }
                } else {
                    if (csn_is_zero(&g_reg_slope)) { val_free(&a); val_err(&v, 255); return v; }
                    err = csn_sub(&t.num, &a.num, &g_reg_icept);
                    if (err) { val_free(&a); val_err(&v, 255); return v; }
                    err = csn_div(&v.num, &t.num, &g_reg_slope);
                    if (err) { val_free(&a); val_err(&v, 255); return v; }
                }
                val_free(&a);
                v.good = 1;
                return v;
            }

            if (f == FN_REGR) {
                Val a = parse_condexpr(ps);
                Val b;
                int c1, r1, c2, r2, c3, r3;
                /* the attempt RESETS the regression state (the user's
                 * report, 2026-11-16): a failed REGR must not leave
                 * the previous result available to SLOPE()/PROJ()/
                 * DEPD() - the state rebuilds from the sums on
                 * success */
                cs_reg_reset();
                if (!a.good) return a;
                if (a.type != VT_RANGE) { val_free(&a); val_err(&v, 2); return v; }
                c1 = a.rng.start.col; r1 = a.rng.start.row;
                c2 = a.rng.end.col;   r2 = a.rng.end.row;
                val_free(&a);
                skip_ws(&ps->p);
                if (*ps->p != ',') { val_err(&v, 3); return v; }
                ps->p++;
                memset(&b, 0, sizeof(b));
                csn_zero(&b.num);
                b = parse_condexpr(ps);
                if (!b.good) { val_free(&b); return b; }
                /* the dependency anchor: exactly one Reference */
                if (b.type == VT_REF) {
                    c3 = b.ref.col; r3 = b.ref.row;
                } else {
                    val_free(&b);
                    val_err(&v, 2);
                    return v;
                }
                val_free(&b);
                skip_ws(&ps->p);
                if (*ps->p != ')') { val_err(&v, 3); return v; }
                ps->p++;
                if (c1 != c2 && r1 != r2) { val_err(&v, 2); return v; }   /* straight line */
                if (c3 >= CS_MAXCOL || r3 >= CS_MAXROW) { val_err(&v, 255); return v; }
                {
                    int vertical = (c1 == c2);
                    int alen = vertical ? (r2 - r1 + 1) : (c2 - c1 + 1);
                    Csn sx, sy, mx, my, sxx, sxy, ncs;
                    int i, n = 0, err;
                    csn_zero(&sx); csn_zero(&sy);
                    csn_zero(&sxx); csn_zero(&sxy);
                    csn_zero(&ncs);
                    for (i = 0; i < alen; i++) {
                        int cc = vertical ? c1 : c1 + i;
                        int rr = vertical ? r1 + i : r1;
                        int dc = vertical ? c3 : c3 + i;
                        int dr = vertical ? r3 + i : r3;
                        Cell *x = cs_getcell(cc, rr);
                        Cell *y = cs_getcell(dc, dr);
                        if (!x || !y || x->type != CE_NUM || x->iserr ||
                            y->type != CE_NUM || y->iserr) { val_err(&v, 9); return v; }
                        /* EVERY observation feeds the sums - the old
                         * REGR_MAX 512-cap truncated the regression
                         * silently (the user's report, 2026-11-16) */
                        n++;
                        err = csn_add(&sx, &sx, &x->val); if (err) { val_err(&v, 255); return v; }
                        err = csn_add(&sy, &sy, &y->val); if (err) { val_err(&v, 255); return v; }
                    }
                    if (n == 0) { val_err(&v, 255); return v; }
                    csn_from_int(&ncs, n);
                    if (csn_div(&mx, &sx, &ncs) ||
                        csn_div(&my, &sy, &ncs)) { val_err(&v, 255); return v; }
                    /* pass 2: the centered deviations */
                    csn_zero(&sxx); csn_zero(&sxy);
                    for (i = 0; i < alen; i++) {
                        int cc = vertical ? c1 : c1 + i;
                        int rr = vertical ? r1 + i : r1;
                        int dc = vertical ? c3 : c3 + i;
                        int dr = vertical ? r3 + i : r3;
                        Cell *x = cs_getcell(cc, rr);
                        Cell *y = cs_getcell(dc, dr);
                        Csn dx, dy, px;
                        if (!x || !y || x->type != CE_NUM || x->iserr ||
                            y->type != CE_NUM || y->iserr) { val_err(&v, 9); return v; }
                        err = csn_sub(&dx, &x->val, &mx);
                        if (err) { val_err(&v, 255); return v; }
                        err = csn_sub(&dy, &y->val, &my);
                        if (err) { val_err(&v, 255); return v; }
                        err = csn_mul(&px, &dx, &dx);
                        if (err) { val_err(&v, 255); return v; }
                        err = csn_add(&sxx, &sxx, &px); if (err) { val_err(&v, 255); return v; }
                        err = csn_mul(&px, &dx, &dy);
                        if (err) { val_err(&v, 255); return v; }
                        err = csn_add(&sxy, &sxy, &px); if (err) { val_err(&v, 255); return v; }
                    }
                    /* slope = Sxy / Sxx; icept = my - slope*mx */
                    if (csn_is_zero(&sxx)) { val_err(&v, 9); return v; }
                    err = csn_div(&g_reg_slope, &sxy, &sxx);
                    if (err) { val_err(&v, 255); return v; }
                    err = csn_mul(&v.num, &g_reg_slope, &mx);
                    if (err) { val_err(&v, 255); return v; }
                    err = csn_sub(&g_reg_icept, &my, &v.num);
                    if (err) { val_err(&v, 255); return v; }
                    csn_copy(&g_reg_meany, &my);
                    g_reg_ok = 1;
                    val_free(&v);
                    csn_copy(&v.num, &g_reg_meany); v.good = 1;
                    return v;
                }
            }

            /* CORR/RSQ: the paired statistics (engineering batch C,
             * 2026-11-15).  Two aligned ranges; a pair with no number
             * on either side is SKIPPED (the user's locked rule);
             * r = (n*sxy - sx*sy) / sqrt((n*sxx-sx^2)*(n*syy-sy^2)).
             * Zero variance on either side or fewer than 2 pairs is
             * an error.  RSQ = r*r, computed as num^2/denom. */
            if (f == FN_CORR || f == FN_RSQ) {
                struct corr_mean cm;
                struct corr_cen cc;
                int c1, r1, d1, e1, sw, sh, werr, wr;
                Csn ncs, dd, t;
                int err;
                memset(&cm, 0, sizeof(cm));
                csn_zero(&cm.sx); csn_zero(&cm.sy);
                wr = cs_pair_parse(ps, 0, &t, &werr,
                                &c1, &r1, &d1, &e1, &sw, &sh);
                if (wr != 0) {
                    if (werr >= 0) { val_err(&v, werr); return v; }
                    val_err(&v, 0); return v;
                }
                /* pass 1: the means */
                if (cs_pair_walk(c1, r1, d1, e1, sw, sh, 1, &werr,
                              &cm, corr_mean_visit)) {
                    val_err(&v, 0); return v;
                }
                val_free(&v);
                csn_zero(&v.num);
                if (cm.n < 2) { val_err(&v, 0); return v; }
                csn_from_int(&ncs, cm.n);
                memset(&cc, 0, sizeof(cc));
                csn_zero(&cc.sxy); csn_zero(&cc.sxx); csn_zero(&cc.syy);
                if (csn_div(&cc.mx, &cm.sx, &ncs) ||
                    csn_div(&cc.my, &cm.sy, &ncs)) {
                    val_err(&v, 0); return v;
                }
                /* pass 2: the centered deviations */
                if (cs_pair_walk(c1, r1, d1, e1, sw, sh, 1, &werr,
                              &cc, corr_cen_visit)) {
                    val_err(&v, 0); return v;
                }
                /* r = Sxy / sqrt(Sxx * Syy) - no cancellation */
                err = csn_mul(&dd, &cc.sxx, &cc.syy);
                if (err) { val_err(&v, 0); return v; }
                if (csn_is_zero(&dd)) { val_err(&v, 0); return v; }
                if (f == FN_RSQ) {
                    err = csn_mul(&t, &cc.sxy, &cc.sxy);
                    if (!err) err = csn_div(&v.num, &t, &dd);
                } else {
                    err = csn_sqrt(&t, &dd);
                    if (!err) err = csn_div(&v.num, &cc.sxy, &t);
                }
                if (err) { val_err(&v, 0); return v; }
                v.good = 1;
                return v;
            }

            /* INTEG: the trapezoidal rule over a paired table
             * (engineering batch C, 2026-11-15).  x strictly
             * increasing in walk order; a hole in the table is an
             * ERROR (the table IS the function - the user's locked
             * rule, unlike the statistics' skip). */
            if (f == FN_INTEG) {
                struct integ_acc ia;
                int c1, r1, d1, e1, sw, sh, werr, wr;
                Csn t;
                memset(&ia, 0, sizeof(ia));
                csn_zero(&ia.total);
                csn_zero(&ia.px); csn_zero(&ia.py);
                wr = cs_pair_parse(ps, 0, &t, &werr,
                                &c1, &r1, &d1, &e1, &sw, &sh);
                if (wr != 0) {
                    if (werr >= 0) { val_err(&v, werr); return v; }
                    val_err(&v, 0); return v;
                }
                if (cs_pair_walk(c1, r1, d1, e1, sw, sh, 0, &werr,
                              &ia, integ_visit)) {
                    val_err(&v, 0); return v;
                }
                val_free(&v);
                csn_zero(&v.num);
                if (ia.n < 2) { val_err(&v, 0); return v; }
                csn_copy(&v.num, &ia.total);
                v.good = 1;
                return v;
            }

            /* PCT/QUART: the PERCENTILE.INC family (engineering
             * batch B, 2026-11-15).  One range/scalar argument
             * collected into the bounded buffer, then the p / q
             * argument.  Empty or p out of [0,1] is an error (unlike
             * MED's empty -> 0: a rank of nothing is undefined). */
            if (f == FN_PCT || f == FN_QUART) {
                Csn *mbuf = NULL;
                int mcap = 16, mcnt = 0, e2, err = 0, dargs = 0;
                Csn p, zero, one, lo, fr, t, ncs, wa, wb;
                long loi, i, j;
                mbuf = (Csn *) malloc((size_t) mcap * sizeof(Csn));
                if (!mbuf) { val_err(&v, 0); return v; }
                /* the arguments are parsed ONE at a time; the
                 * FOLLOWING delimiter decides the role (the
                 * stabilization batch, 2026-12-23): ',' = data (the
                 * med_collect semantics), ')' = the trailing scalar
                 * parameter - a RANGE there is Error 6, even empty
                 * or single-cell (the old blind collection popped
                 * the LAST NUMERIC: PCT(10,20,0.5,Z1>Z2) over an
                 * empty range silently took 0.5 as data).  The
                 * parameter stays OUT of the buffer: the full
                 * 512-value data capacity works with a trailing
                 * scalar.  Each argument is evaluated exactly once,
                 * left to right.  The SYNTACTIC data-argument count
                 * is tracked separately from the collected numerics
                 * (the final batch, 2026-12-23): data SUPPLIED but
                 * no numeric values is the ESTABLISHED Error 0 ("a
                 * rank of nothing is undefined" - the batch-B
                 * decision); NO data argument at all is Error 3 (a
                 * missing required argument) - the stabilization
                 * batch's Error 3 for both was wrong. */
                csn_zero(&p);
                dargs = 0;
                for (;;) {
                    Val a;
                    int ce;
                    memset(&a, 0, sizeof(a));
                    csn_zero(&a.num);
                    a = parse_condexpr(ps);
                    if (!a.good) {
                        e2 = a.err ? a.err : 0;
                        val_free(&a);
                        break;
                    }
                    skip_ws(&ps->p);
                    if (*ps->p == ',') {
                        ps->p++;
                        dargs++;
                        ce = med_collect_val(&a, &mbuf, &mcap, &mcnt);
                        val_free(&a);
                        if (ce >= 0) { e2 = ce; break; }
                        continue;
                    }
                    if (a.type == VT_RANGE) {
                        e2 = 6;                /* not a scalar */
                        val_free(&a);
                        break;
                    }
                    ce = val_deref(&a);
                    if (ce >= 0) { e2 = ce; val_free(&a); break; }
                    if (a.type == VT_STR) {
                        e2 = 6;                /* the strict rule */
                        val_free(&a);
                        break;
                    }
                    csn_copy(&p, &a.num);
                    val_free(&a);
                    e2 = -1;
                    break;
                }
                if (e2 >= 0) { free(mbuf); val_err(&v, e2); return v; }
                skip_ws(&ps->p);
                if (*ps->p != ')') {
                    free(mbuf); val_err(&v, 3); return v;
                }
                ps->p++;
                val_free(&v);
                csn_zero(&v.num);
                if (mcnt == 0) {
                    free(mbuf);
                    val_err(&v, dargs > 0 ? 0 : 3);
                    return v;
                }
                /* QUART's q: an exact integer 0..4 -> p = q/4 */
                if (f == FN_QUART) {
                    Csn qi;
                    if (!csn_integer_part(&p, &qi) ||
                        csn_cmp(&qi, &p) != 0) {
                        free(mbuf);
                        val_err(&v, 0); return v;
                    }
                    csn_from_int(&t, 4L);
                    err = csn_div(&p, &qi, &t);
                }
                csn_zero(&zero);
                csn_from_int(&one, 1L);
                if (!err && (csn_cmp(&p, &zero) < 0 ||
                             csn_cmp(&p, &one) > 0))
                    err = 1;
                /* sort ascending (the MED insertion sort) */
                for (i = 1; !err && i < mcnt; i++) {
                    t = mbuf[i];
                    for (j = i - 1;
                         j >= 0 && csn_cmp(&mbuf[j], &t) > 0; j--)
                        mbuf[j + 1] = mbuf[j];
                    mbuf[j + 1] = t;
                }
                /* (the old `if (!err && mcnt == 0) err = 1` here was
                 * unreachable: the empty-data case is handled at the
                 * argument-collection exit above) */
                if (!err) {
                    /* rank = p*(n-1); lo = floor(rank);
                     * result = v[lo] + fr*(v[lo+1]-v[lo]) */
                    csn_from_int(&ncs, (long) mcnt - 1);
                    err = csn_mul(&t, &p, &ncs);
                    if (!err) err = csn_floor(&lo, &t);
                    if (!err) err = csn_sub(&fr, &t, &lo);
                    if (!err) {
                        loi = csn_to_long_val(&lo);
                        if (loi >= mcnt - 1 || csn_is_zero(&fr))
                            csn_copy(&v.num, &mbuf[loi]);
                        else {
                            /* the numerically stable interpolation
                             * (the final percentile batch, 2026-12-23):
                             * both neighbors are COPIED and scaled UP
                             * by a common power of ten when either
                             * sits at the lower exponent boundary -
                             * the small weighted terms otherwise
                             * underflow silently ((1-0.5)*-0.1E-999 =
                             * -0.5*10^-1000 became 0 and biased the
                             * result).  The window: the smaller
                             * operand rises to exp10 -997 (2-3 of
                             * headroom for the fraction multiply)
                             * while the larger stays below the
                             * overflow ceiling; an EMPTY window
                             * (operands thousands of orders apart)
                             * leaves the tiny term's underflow
                             * honest - negligible next to the large
                             * one.  The sign-aware forms run on the
                             * copies: same signs keep the established
                             * a + f*(b-a) (its small term underflows
                             * the same way); opposite signs keep the
                             * weighted (1-f)*a + f*b (the (b-a)
                             * intermediate overflows near the
                             * ceiling).  The result scales back down
                             * exactly; the engine's own conventions
                             * apply to the final value. */
                            int kk = 0, mn, mx;
                            csn_copy(&wa, &mbuf[loi]);
                            csn_copy(&wb, &mbuf[loi + 1]);
                            /* THE SCALE (the portability batch,
                             * 2026-12-23): the old -997 window gave
                             * only ~2 orders of headroom - closely
                             * spaced operands (b-a several orders
                             * below the operands) and fractions near
                             * 0/1 still underflowed their small
                             * terms.  The MAXIMUM-HEADROOM rule: any
                             * negative exponent triggers the scaling
                             * and the SMALLER operand rises to
                             * exp10 ~= 0 - the full CSN_EMAX range
                             * below it for the differences and the
                             * weighted products (0.1E-999 becomes
                             * 0.1; its 1E-1004 difference becomes
                             * 1E-4).  The larger operand is capped
                             * by CSN_EMAX (never scaled into
                             * overflow); an empty window (operands
                             * the full range apart) leaves the tiny
                             * term's underflow honest - negligible
                             * next to the large one.  The thresholds
                             * derive from CSN_EMAX and the operand
                             * exponents alone - no hardcoded
                             * -997/996 constants.  Safe on a 16-bit
                             * int: |kk| <= EMAX = 999. */
                            if (wa.exp10 < 0 || wb.exp10 < 0) {
                                mn = (wa.exp10 < wb.exp10)
                                         ? wa.exp10 : wb.exp10;
                                mx = (wa.exp10 > wb.exp10)
                                         ? wa.exp10 : wb.exp10;
                                kk = -mn;
                                if (mx + kk > CSN_EMAX)
                                    kk = CSN_EMAX - mx;
                                if (kk < 0) kk = 0;
                            }
                            if (kk > 0) {
                                err = csn_scale10(&wa, &wa, kk);
                                if (!err)
                                    err = csn_scale10(&wb, &wb, kk);
                                if (err) {
                                    val_err(&v, 0);
                                    free(mbuf);
                                    return v;
                                }
                            }
                            if ((wa.sign == 0) == (wb.sign == 0)) {
                                err = csn_sub(&t, &wb, &wa);
                                if (!err) err = csn_mul(&t, &t, &fr);
                                if (!err) err = csn_add(&v.num, &wa, &t);
                            } else {
                                err = csn_sub(&t, &one, &fr);
                                if (!err) err = csn_mul(&t, &t, &wa);
                                if (!err) err = csn_mul(&ncs, &fr, &wb);
                                if (!err) err = csn_add(&v.num, &t, &ncs);
                            }
                            if (!err && kk > 0)
                                err = csn_scale10(&v.num, &v.num, -kk);
                            if (err) {
                                val_err(&v, 0);
                                free(mbuf);
                                return v;
                            }
                        }
                    }
                }
                free(mbuf);
                if (err) { val_err(&v, 0); return v; }
                v.good = 1;
                return v;
            }

            /* SUMPRODUCT (user spec 2026-11-17): variadic element-wise
             * products over ranges/single cells, summed - the
             * coordinates are collected locally (no arrays of
             * values, no product array, no temporary cells) */
            if (f == FN_SUMPRODUCT) {
                CsRng rngs[16];
                int nrng = 0, i, k, mcnt = -1, err = 0;
                int e2 = 0;
                Csn acc, prod, t;
                memset(&acc, 0, sizeof(acc));
                csn_zero(&acc);
                skip_ws(&ps->p);
                if (*ps->p == ')') { val_err(&v, 3); return v; }
                for (;;) {
                    Val a;
                    memset(&a, 0, sizeof(a));
                    csn_zero(&a.num);
                    a = parse_condexpr(ps);
                    if (!a.good) {
                        val_free(&a);
                        /* a silent parse failure (err 0) is the
                         * value-range class, like everywhere */
                        if (a.err) e2 = a.err;
                        else err = -2;
                        break;
                    }
                    if (a.type == VT_RANGE) {
                        if (nrng >= 16) { val_free(&a); e2 = 3; break; }
                        rngs[nrng++] = a.rng;
                        val_free(&a);
                    } else if (a.type == VT_REF) {
                        /* a single cell: a one-element range; NO
                         * broadcast (the user spec 6) */
                        if (nrng >= 16) { val_free(&a); e2 = 3; break; }
                        rngs[nrng].start = a.ref;
                        rngs[nrng].end = a.ref;
                        nrng++;
                        val_free(&a);
                    } else {
                        /* a direct Number/String/Bool is neither a
                         * range nor a cell: invalid argument type */
                        val_free(&a);
                        e2 = 6;
                        break;
                    }
                    skip_ws(&ps->p);
                    if (*ps->p == ',') { ps->p++; continue; }
                    break;
                }
                if (err) { val_err(&v, 0); return v; }
                if (e2 == 0 && nrng == 0) e2 = 3;   /* no arguments */
                if (e2 == 0) {
                    skip_ws(&ps->p);
                    if (*ps->p != ')') { val_err(&v, 3); return v; }
                    ps->p++;
                }
                if (e2 == 0) {
                    /* the element counts must all match (the user
                     * spec 6: the COUNT, not the shape - flagged) */
                    for (i = 0; i < nrng && e2 == 0; i++) {
                        int n = (rngs[i].end.col - rngs[i].start.col + 1) *
                                (rngs[i].end.row - rngs[i].start.row + 1);
                        if (i == 0) mcnt = n;
                        else if (n != mcnt) e2 = 2;   /* the dims error */
                    }
                }
                if (e2 == 0) {
                    /* the element walk: the products accumulate
                     * immediately (the user spec 7 - no product
                     * array) */
                    csn_zero(&acc);
                    for (k = 0; k < mcnt && err == 0; k++) {
                        csn_from_int(&prod, 1);
                        for (i = 0; i < nrng && err == 0; i++) {
                            int w = rngs[i].end.col - rngs[i].start.col + 1;
                            int c = rngs[i].start.col + k % w;
                            int r = rngs[i].start.row + k / w;
                            Cell *cl = cs_getcell(c, r);
                            csn_zero(&t);
                            if (cl && cl->type == CE_NUM && !cl->iserr &&
                                !cl->strres)
                                csn_copy(&t, &cl->val);
                            /* absent/empty/allocated -> 0 (the user
                             * spec 8); text/derived -> skipped = 0;
                             * an ERROR cell -> the range abort */
                            else if (cl && cl->type == CE_NUM && cl->iserr)
                                err = -2;        /* the value-range */
                            if (!err) {
                                err = csn_mul(&prod, &prod, &t);
                                if (err) err = -2;
                            }
                        }
                        if (!err) {
                            err = csn_add(&acc, &acc, &prod);
                            if (err) err = -2;
                        }
                    }
                    if (err) { val_err(&v, 0); return v; }
                    val_free(&v);
                    csn_copy(&v.num, &acc);
                    v.good = 1;
                    v.type = VT_NUM;
                    return v;
                }
                val_err(&v, e2);
                return v;
            }

            /* SUM/CNT/AVG/MAX/MIN stream; MED uses a bounded buffer
             * (no value array for the streaming four - 2026-11-14) */
            if (f == FN_SUM || f == FN_CNT || f == FN_AVG ||
                f == FN_MAX || f == FN_MIN || f == FN_MED ||
                f == FN_FAND || f == FN_FOR ||
                f == FN_SUMSQ || f == FN_RMS ||
                f == FN_SUMABS || f == FN_SUMPOS || f == FN_SUMNEG ||
                f == FN_MAXABS || f == FN_MINABS ||
                f == FN_VAR || f == FN_VARP ||
                f == FN_STDEV || f == FN_STDEVP ||
                f == FN_GCD || f == FN_LCM || f == FN_HYPOT ||
                f == FN_FXOR || f == FN_PRODUCT) {
                CsAgg ag;
                Csn *mbuf = NULL;
                int mcap = 16, mcnt = 0, e2;
                if (f == FN_MED) {
                    mbuf = (Csn *) malloc((size_t) mcap * sizeof(Csn));
                    if (!mbuf) { val_err(&v, 0); return v; }
                    e2 = parse_med_collect(ps, &mbuf, &mcap, &mcnt);
                } else {
                    memset(&ag, 0, sizeof(ag));
                    csn_zero(&ag.sum);
                    /* the multiplicative identities start at 1: a
                     * no-numeric range gives 1 (the user's PRODUCT
                     * call - 0 would destroy the whole expression) */
                    if (f == FN_PRODUCT || f == FN_LCM)
                        csn_from_int(&ag.sum, 1L);
                    e2 = parse_stream(ps, f, &ag);
                }
                if (e2 >= 0) {
                    if (mbuf) free(mbuf);
                    val_err(&v, e2);
                    return v;
                }
                skip_ws(&ps->p);
                if (*ps->p != ')') {
                    if (mbuf) free(mbuf);
                    val_err(&v, 3);
                    return v;
                }
                ps->p++;
                val_free(&v);
                v.good = 1;
                if (f == FN_MED) {
                    /* the median (user-ext 2026-11-13): the numbers
                     * sorted ascending; odd count -> the middle
                     * element, even count -> the average of the two
                     * middle elements (Excel-style); empty -> 0 like
                     * AVG */
                    int i, j;
                    Csn t;
                    for (i = 1; i < mcnt; i++) {
                        t = mbuf[i];
                        for (j = i - 1; j >= 0 && csn_cmp(&mbuf[j], &t) > 0; j--)
                            mbuf[j + 1] = mbuf[j];
                        mbuf[j + 1] = t;
                    }
                    if (mcnt == 0) {
                        csn_zero(&v.num);
                    } else if (mcnt % 2 == 1) {
                        csn_copy(&v.num, &mbuf[mcnt / 2]);
                    } else {
                        Csn two, sum;
                        int err;
                        err = csn_add(&sum, &mbuf[mcnt / 2 - 1],
                                      &mbuf[mcnt / 2]);
                        if (err) { val_err(&v, 0); free(mbuf); return v; }
                        csn_from_int(&two, 2);
                        err = csn_div(&v.num, &sum, &two);
                        if (err) { val_err(&v, 0); free(mbuf); return v; }
                    }
                    free(mbuf);
                    return v;
                }
                /* the variance family and RMS have NO empty form
                 * (the user's edge table: n = 0 -> Error 0; VARP/
                 * STDEVP at n = 1 are 0 below) - unlike SUM/AVG's 0 */
                if ((f == FN_RMS || f == FN_VAR || f == FN_VARP ||
                     f == FN_STDEV || f == FN_STDEVP) && ag.cnt == 0) {
                    val_err(&v, 0);
                    return v;
                }
                if (ag.cnt == 0) {
                    /* the no-numeric convention: SUM/MAX/MIN/GCD/
                     * HYPOT/XOR -> 0 (their identities); PRODUCT and
                     * LCM -> 1 (the multiplicative identity - the
                     * user's call, 2026-12-23) */
                    if (f == FN_PRODUCT || f == FN_LCM)
                        csn_from_int(&v.num, 1L);
                    else
                        csn_zero(&v.num);
                    return v;
                }
                if (f == FN_FAND || f == FN_FOR) {
                    csn_copy(&v.num, &ag.ext);
                } else if (f == FN_SUMSQ) {
                    csn_copy(&v.num, &ag.sumsq);
                } else if (f == FN_RMS) {
                    Csn ncs;
                    int derr;
                    csn_from_int(&ncs, ag.cnt);
                    derr = csn_div(&v.num, &ag.sumsq, &ncs);
                    if (!derr) derr = csn_sqrt(&v.num, &v.num);
                    if (derr) { val_err(&v, 0); return v; }
                } else if (f == FN_VAR || f == FN_STDEV) {
                    Csn ncs;
                    int derr;
                    if (ag.cnt < 2) { val_err(&v, 0); return v; }
                    csn_from_int(&ncs, ag.cnt - 1);
                    derr = csn_div(&v.num, &ag.m2, &ncs);
                    if (!derr && f == FN_STDEV)
                        derr = csn_sqrt(&v.num, &v.num);
                    if (derr) { val_err(&v, 0); return v; }
                } else if (f == FN_VARP || f == FN_STDEVP) {
                    Csn ncs;
                    int derr;
                    csn_from_int(&ncs, ag.cnt);
                    derr = csn_div(&v.num, &ag.m2, &ncs);
                    if (!derr && f == FN_STDEVP)
                        derr = csn_sqrt(&v.num, &v.num);
                    if (derr) { val_err(&v, 0); return v; }
                } else if (f == FN_SUM) {
                    csn_copy(&v.num, &ag.sum);
                } else if (f == FN_SUMABS || f == FN_SUMPOS ||
                           f == FN_SUMNEG) {
                    csn_copy(&v.num, &ag.sum);
                } else if (f == FN_GCD) {
                    /* the all-zero domain rule: >= 2 numeric operands
                     * and every one of them zero -> Error 0 (the
                     * binary GCD(0,0) refusal, generalized); one zero
                     * or none -> 0 */
                    if (ag.cnt >= 2 && csn_is_zero(&ag.sum)) {
                        val_err(&v, 0);
                        return v;
                    }
                    csn_copy(&v.num, &ag.sum);
                } else if (f == FN_LCM || f == FN_FXOR) {
                    csn_copy(&v.num, &ag.sum);
                } else if (f == FN_PRODUCT) {
                    /* the banked exponent applies HERE, in LONG
                     * arithmetic, validated BEFORE any narrowing (the
                     * final batch, 2026-12-23: the old (int) cast
                     * wrapped on a 16-bit-int platform - 40 cells x
                     * 998 = 39,920 already exceeds 32767).  The
                     * engine's own conventions: beyond +999 is the
                     * true overflow -> Error 0; beyond -999 the
                     * honest underflow -> 0. */
                    if (csn_is_zero(&ag.sum)) {
                        csn_zero(&v.num);      /* a zero factor */
                    } else {
                        long fexp = ag.u.pexp + (long) ag.sum.exp10;
                        if (fexp > (long) CSN_EMAX) {
                            val_err(&v, 0);
                            free(mbuf);
                            return v;
                        }
                        if (fexp < -(long) CSN_EMAX) {
                            csn_zero(&v.num);
                        } else {
                            csn_copy(&v.num, &ag.sum);
                            v.num.exp10 = (int) fexp;   /* validated */
                        }
                    }
                } else if (f == FN_HYPOT) {
                    if (csn_is_zero(&ag.sum)) {
                        csn_zero(&v.num);      /* all operands zero */
                    } else {
                        int derr;
                        derr = csn_sqrt(&v.num, &ag.sum);
                        if (!derr)
                            derr = csn_scale10(&v.num, &v.num,
                                               ag.u.ksc);
                        if (derr) { val_err(&v, 0); return v; }
                    }
                } else if (f == FN_CNT) {
                    csn_from_int(&v.num, ag.cnt);
                } else if (f == FN_AVG) {
                    Csn ncs;
                    int derr;
                    csn_from_int(&ncs, ag.cnt);
                    derr = csn_div(&v.num, &ag.sum, &ncs);
                    if (derr) { val_err(&v, 0); return v; }
                } else {
                    csn_copy(&v.num, &ag.ext);
                }
                return v;
            }

    val_err(&v, 4);     /* unreachable: the predicate gates */
    return v;
}
