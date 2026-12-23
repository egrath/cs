/* parser.c - CalcStar expression tokenizer, parser and evaluator.
 *
 * All arithmetic is BCD decimal through num.c - no floating point
 * anywhere, matching the original CalcStar engine. */
#include <stdlib.h>
#include <stdio.h>
#include <limits.h>
#include <string.h>
#include <ctype.h>
#include <time.h>
#include "cs.h"
#include "val.h"

#define MAXDEPTH 12

/* Val.good == 0 : error, .err holds the CalcStar evaluation error code
   (0 = value range error, 1 illegal coord, 2 bad range, 3 missing paren,
   4 unknown function, 6 illegal terminal expr, 7 trailing junk,
   8 bad number, 9 regression error, 12 paren depth, 255 regr value) */

void val_free(Val *v)
{
    if (v->str) { free(v->str); v->str = NULL; }
}

void val_err(Val *v, int code)
{
    val_free(v);
    v->str = NULL;
    v->type = VT_NUM;
    v->err = code; v->good = 0;
    csn_zero(&v->num);
}

/* dereference a Reference where a value is consumed (option-3
 * semantics, user-ext 2026-11): numeric cell -> its number, TEXT cell
 * -> its content as a string (today's behavior), empty/allocated/
 * error cell -> Error 1 (cellnum's convention - never silently 0).
 * Returns -1 when *v holds a value afterwards, else the error code. */
/* the evaluation context: WHICH cell a formula is being evaluated
 * for.  Set by the recalculation, the commit and the copy (ROW()/
 * COL() then answer the cell's own position); clear for the
 * context-free evaluations (the ?-calculator, the dialogs) where the
 * current cursor answers. */
int cs_eval_ctx_on = 0;
int cs_eval_ctx_col = 0, cs_eval_ctx_row = 0;

/* the Zadeh fuzzy algebra (2026-11-15): the BCD constants for the
 * domain [0,1] and the single Boolean-interpretation threshold
 * (FUZZY_TRUE_THRESHOLD = 0.7 - the ONLY place the threshold value
 * is written) */
#define FUZZY_TRUE_THRESHOLD "0.7"
Csn cs_fuzzy_zero, cs_fuzzy_one, cs_fuzzy_true;
static int cs_fuzzy_init = 0;
void cs_fuzzy_consts(void)
{
    if (!cs_fuzzy_init) {
        csn_parse("0", &cs_fuzzy_zero);
        csn_parse("1", &cs_fuzzy_one);
        csn_parse(FUZZY_TRUE_THRESHOLD, &cs_fuzzy_true);
        cs_fuzzy_init = 1;
    }
}

/* restore the genuine cold-start state (the BSS zeros + the unset
 * guard): the regression battery's initialization-order tests call
 * this; production never does (no overhead anywhere) */
void cs_fuzzy_reset(void)
{
    memset(&cs_fuzzy_zero, 0, sizeof(Csn));
    memset(&cs_fuzzy_one, 0, sizeof(Csn));
    memset(&cs_fuzzy_true, 0, sizeof(Csn));
    cs_fuzzy_init = 0;
}

int cs_empty_strict = 0;    /* 1 = an empty reference is Error 1 (the
                             * factorial entry's "?n? until filled"
                             * semantics); 0 = the manual's empty-is-
                             * zero arithmetic rule */

int val_deref(Val *v)
{
    Cell *cl;
    if (v->type == VT_NUM || v->type == VT_BOOL || v->type == VT_STR)
        return -1;
    if (v->type != VT_REF) return 6;    /* a Range is not a value here */
    cl = cs_getcell(v->ref.col, v->ref.row);
    /* a formula whose current result is a string IS a text value
     * (the derived type, user report 2026-11-13) */
    if (cl && cl->strres && !cl->iserr) {
        v->str = cs_strdup(cl->strres);
        if (!v->str) { val_err(v, 0); return 0; }
        v->type = VT_STR;
        return -1;
    }
    if (cl && cl->type == CE_TEXT && cl->cont && !cl->iserr) {
        v->str = cs_strdup(cl->cont);
        if (!v->str) { val_err(v, 0); return 0; }
        v->type = VT_STR;
        return -1;
    }
    v->type = VT_NUM;
    csn_zero(&v->num);
    if (cl && cl->type == CE_NUM && !cl->iserr) {
        csn_copy(&v->num, &cl->val);
        return -1;
    }
    /* an EMPTY (or allocated-empty) referenced cell is ZERO in
     * arithmetic - the manual's rule, restored 2026-11-14 (the user's
     * copy traces: a relative copy across empty cells must yield
     * numbers, not ?n?).  The strict "never silently 0" contract
     * lives in VAL(), the explicit typed accessor, and in the
     * factorial entry's prefix (cs_empty_strict: "?n? until filled").
     * An ERROR cell stays Error 1. */
    if ((!cl || cl->type == CE_EMPTY || cl->type == CE_ALLOC) &&
        !cs_empty_strict)
        return -1;                      /* the zeroed value stands:
                                         * absent = empty = 0 */
    return 1;                           /* an error / strict-empty cell */
}

static int is_coord_ahead(const char *p, int *cl, int *nd)
{
    int l = 0, d = 0;
    const char *q = p;
    while ((*q >= 'A' && *q <= 'Z') || (*q >= 'a' && *q <= 'z')) { l++; q++; }
    while (*q >= '0' && *q <= '9') { d++; q++; }
    *cl = l; *nd = d;
    return l >= 1 && l <= 2 && d >= 1;
}

static const char *parse_coord_tok(const char *p, int *col, int *row,
                                   int *exit_err, char *out)
{
    char word[16];
    int i = 0, l = 0, d = 0;
    const char *q = p;
    while ((*q >= 'A' && *q <= 'Z') || (*q >= 'a' && *q <= 'z')) { q++; l++; }
    while (*q >= '0' && *q <= '9') { q++; d++; }
    if (l < 1 || l > 2 || d < 1 || l + d > 13) { *exit_err = 1; return NULL; }
    for (i = 0; i < l; i++) word[i] = (char) toupper((unsigned char) p[i]);
    for (i = 0; i < d; i++) word[l + i] = p[l + i];
    word[l + d] = '\0';
    if (!cs_parse_coord(word, col, row)) { *exit_err = 1; return NULL; }
    if (out) strcpy(out, word);
    return (*q == '!') ? q + 1 : q;
}

static const char *parse_num(const char *p, Val *v)
{
    const char *q = p;
    char buf[96];
    int n = 0, dots = 0, ee = 0;
    int pr;
    while (((*q >= '0' && *q <= '9') || *q == '.') && n < 44) {
        if (*q == '.') dots++;
        buf[n++] = *q++;
    }
    if ((*q == 'E' || *q == 'e') && (q[1] == '+' || q[1] == '-' ||
        (q[1] >= '0' && q[1] <= '9'))) {
        buf[n++] = 'E'; q++;
        if (*q == '+' || *q == '-') buf[n++] = *q++;
        while (*q >= '0' && *q <= '9' && ee < 10) { buf[n++] = *q++; ee++; }
    }
    buf[n] = '\0';
    if (n == 0 || dots > 1 || (n == 1 && buf[0] == '.')) { val_err(v, 8); return NULL; }
    pr = csn_parse(buf, &v->num);
    if (pr == CSN_ER_SYNTAX) { val_err(v, 8); return NULL; }         /* malformed */
    if (pr == CSN_ER_OVERFLOW) { val_err(v, 0); return NULL; }       /* overflow */
    val_free(v);
    v->type = VT_NUM;
    v->good = 1;
    return q;
}

static const char *parse_string(const char *p, Val *v)
{
    const char *q = p + 1;
    char out[256];
    int n = 0;
    while (*q && *q != '"') {
        if (n < 250) out[n++] = *q;
        q++;
    }
    if (*q != '"') { val_err(v, 3); return NULL; }
    q++;
    out[n] = '\0';
    val_free(v);
    v->str = cs_strdup(out);
    if (!v->str) { val_err(v, 0); return NULL; }
    v->good = 1; v->type = VT_STR;
    return q;
}

static int fnid(const char *name)
{
    if (!strcmp(name, "SUM"))   return FN_SUM;
    if (!strcmp(name, "CNT"))   return FN_CNT;
    if (!strcmp(name, "AVG"))   return FN_AVG;
    if (!strcmp(name, "MAX"))   return FN_MAX;
    if (!strcmp(name, "MIN"))   return FN_MIN;
    if (!strcmp(name, "SQRT"))  return FN_SQRT;
    if (!strcmp(name, "LOG"))   return FN_LOG;
    if (!strcmp(name, "LG"))    return FN_LOG;    /* the base-10 alias */
    if (!strcmp(name, "LN"))    return FN_LN;
    if (!strcmp(name, "ABS"))   return FN_ABS;
    if (!strcmp(name, "EXP"))   return FN_EXP;
    if (!strcmp(name, "REGR"))  return FN_REGR;
    if (!strcmp(name, "PROJ"))  return FN_PROJ;
    if (!strcmp(name, "DEPD"))  return FN_DEPD;
    if (!strcmp(name, "SLOPE")) return FN_SLOPE;
    if (!strcmp(name, "SIN"))   return FN_SIN;
    if (!strcmp(name, "COS"))   return FN_COS;
    if (!strcmp(name, "TAN"))   return FN_TAN;
    if (!strcmp(name, "ASIN"))  return FN_ASIN;
    if (!strcmp(name, "ACOS"))  return FN_ACOS;
    if (!strcmp(name, "ATAN"))  return FN_ATAN;
    if (!strcmp(name, "PI"))    return FN_PI;
    if (!strcmp(name, "ROW"))   return FN_ROW;
    if (!strcmp(name, "COL"))   return FN_COL;
    if (!strcmp(name, "E"))     return FN_E;
    if (!strcmp(name, "SIGN"))  return FN_SIGN;
    if (!strcmp(name, "MOD"))   return FN_MOD;
    if (!strcmp(name, "POWER")) return FN_POWER;
    if (!strcmp(name, "DEGREES")) return FN_DEGREES;
    if (!strcmp(name, "RADIANS")) return FN_RADIANS;
    if (!strcmp(name, "DEG"))   return FN_DEG;    /* short alias, DEGREES */
    if (!strcmp(name, "RAD"))   return FN_RAD;    /* short alias, RADIANS */
    if (!strcmp(name, "FACT"))  return FN_FACT;
    if (!strcmp(name, "COMBIN")) return FN_COMBIN;
    if (!strcmp(name, "PERMUT")) return FN_PERMUT;
    if (!strcmp(name, "GCD"))   return FN_GCD;
    if (!strcmp(name, "LCM"))   return FN_LCM;
    if (!strcmp(name, "ROUND")) return FN_ROUND;
    if (!strcmp(name, "TRUNC")) return FN_TRUNC;
    if (!strcmp(name, "AVERAGE")) return FN_AVG;
    if (!strcmp(name, "REF"))   return FN_REF;
    if (!strcmp(name, "VAL"))   return FN_VAL;
    if (!strcmp(name, "COLIDX")) return FN_COLIDX;
    if (!strcmp(name, "MED"))   return FN_MED;
    if (!strcmp(name, "SGN"))   return FN_SGN;
    if (!strcmp(name, "NCR"))   return FN_NCR;
    if (!strcmp(name, "NPR"))   return FN_NPR;
    if (!strcmp(name, "INTG"))  return FN_INTG;
    if (!strcmp(name, "FRAC"))  return FN_FRAC;
    if (!strcmp(name, "INVFACT")) return FN_INVFACT;
    if (!strcmp(name, "CHR"))   return FN_CHR;
    if (!strcmp(name, "NOT"))   return FN_FNOT;
    if (!strcmp(name, "AND"))   return FN_FAND;
    if (!strcmp(name, "OR"))    return FN_FOR;
    if (!strcmp(name, "XOR"))   return FN_FXOR;
    if (!strcmp(name, "EVEN"))  return FN_EVEN;
    if (!strcmp(name, "ODD"))   return FN_ODD;
    if (!strcmp(name, "HYPOT")) return FN_HYPOT;
    if (!strcmp(name, "ATAN2")) return FN_ATAN2;
    if (!strcmp(name, "CEIL"))  return FN_CEIL;
    if (!strcmp(name, "FLOOR")) return FN_FLOOR;
    if (!strcmp(name, "DB"))    return FN_DB;
    if (!strcmp(name, "DBM"))   return FN_DBM;
    if (!strcmp(name, "DBW"))   return FN_DBW;
    if (!strcmp(name, "LIN"))   return FN_LIN;
    if (!strcmp(name, "STEP"))  return FN_STEP;
    if (!strcmp(name, "CLAMP")) return FN_CLAMP;
    if (!strcmp(name, "DIST"))  return FN_DIST;
    if (!strcmp(name, "LERP"))  return FN_LERP;
    if (!strcmp(name, "UNLERP")) return FN_UNLERP;
    if (!strcmp(name, "SUMSQ")) return FN_SUMSQ;
    if (!strcmp(name, "RMS"))   return FN_RMS;
    if (!strcmp(name, "SUMABS")) return FN_SUMABS;
    if (!strcmp(name, "SUMPOS")) return FN_SUMPOS;
    if (!strcmp(name, "SUMNEG")) return FN_SUMNEG;
    if (!strcmp(name, "MAXABS")) return FN_MAXABS;
    if (!strcmp(name, "MINABS")) return FN_MINABS;
    if (!strcmp(name, "VAR"))   return FN_VAR;
    if (!strcmp(name, "VARP"))  return FN_VARP;
    if (!strcmp(name, "STDEV")) return FN_STDEV;
    if (!strcmp(name, "STDEVP")) return FN_STDEVP;
    if (!strcmp(name, "PCT"))   return FN_PCT;
    if (!strcmp(name, "QUART")) return FN_QUART;
    if (!strcmp(name, "CORR"))  return FN_CORR;
    if (!strcmp(name, "RSQ"))   return FN_RSQ;
    if (!strcmp(name, "INTEG")) return FN_INTEG;
    if (!strcmp(name, "CONV"))  return FN_CONV;
    if (!strcmp(name, "SPLINE")) return FN_SPLINE;
    if (!strcmp(name, "DIFF"))  return FN_DIFF;
    if (!strcmp(name, "ROOT"))  return FN_ROOT;
    if (!strcmp(name, "ISPRIME")) return FN_ISPRIME;
    if (!strcmp(name, "RAND"))   return FN_RAND;
    if (!strcmp(name, "RANDF"))  return FN_RANDF;
    if (!strcmp(name, "SEED"))   return FN_SEED;
    if (!strcmp(name, "ORD"))   return FN_ORD;
    if (!strcmp(name, "SUMPRODUCT")) return FN_SUMPRODUCT;
    if (!strcmp(name, "PRODUCT"))  return FN_PRODUCT;
    return FN_UNKNOWN;
}

/* the coordinate limits for REF(): 1..127 columns (A..DW), 1..255 rows */
static int ref_coord_ok(const Csn *t, int lo, int hi)
{
    Csn one, mx;
    csn_from_int(&one, lo);
    csn_from_int(&mx, hi);
    return (csn_cmp(t, &one) >= 0 && csn_cmp(t, &mx) <= 0);
}

/* a column designator word ("A", "AB", ..., "DW"): 1-2 letters only.
 * Returns the 1-based index (1..127) or 0 when it is not one. */
static int colidx_word(const char *w, int len)
{
    int i, idx;
    if (len < 1 || len > 2) return 0;
    for (i = 0; i < len; i++) {
        if (!isalpha((unsigned char) w[i])) return 0;
    }
    if (len == 1) {
        idx = toupper((unsigned char) w[0]) - 'A' + 1;
    } else {
        idx = (toupper((unsigned char) w[0]) - 'A') * 26 +
              (toupper((unsigned char) w[1]) - 'A') + 27;
    }
    if (idx > CS_MAXCOL) return 0;      /* beyond DW */
    return idx;
}

/* 1 when the value is an exact integer; the integer part in *out */
int csn_integer_part(const Csn *v, Csn *out)
{
    Csn zero, t, d;
    csn_zero(&zero);
    if (csn_trunc(&t, v, &zero)) return 0;
    if (csn_sub(&d, v, &t)) return 0;
    if (!csn_is_zero(&d)) return 0;
    csn_copy(out, &t);
    return 1;
}

/* the integer as a plain long, WITHOUT atol: a checked digit loop
 * (the portability audit, 2026-11-16 - atol cannot reject a BCD
 * value wider than the host long, and a 32-bit long holds only 10
 * digits; the callers either bound the value first or treat a
 * failed fit as their error) */
long csn_to_long_val(const Csn *v)
{
    char fb[80];
    long acc = 0;
    int i, neg = 0;
    csn_fmt_fixed(v, 0, fb, (int) sizeof(fb));
    if (!fb[0]) return 0;
    if (fb[0] == '-') { neg = 1; i = 1; } else i = 0;
    for (; fb[i]; i++) {
        int d = fb[i] - '0';
        if (fb[i] < '0' || fb[i] > '9') break;
        if (acc > (LONG_MAX - d) / 10) return neg ? LONG_MIN : LONG_MAX;
        acc = acc * 10 + d;
    }
    return neg ? -acc : acc;
}

Val parse_condexpr(P *ps);

void skip_ws(const char **pp)
{
    while (**pp == ' ') (*pp)++;
}

/* consume one argument and coerce it to a NUMBER (option-3 semantics:
 * a Reference derefs; a String or Range is a type error).  Returns a
 * good Number Val or the error Val. */
Val parse_numarg(P *ps)
{
    Val v;
    int e;
    memset(&v, 0, sizeof(v));
    csn_zero(&v.num);
    v = parse_condexpr(ps);
    if (!v.good) return v;
    e = val_deref(&v);
    if (e >= 0) { val_free(&v); val_err(&v, e); return v; }
    if (v.type == VT_STR || v.type == VT_RANGE) {
        val_free(&v);
        val_err(&v, 6);
        return v;
    }
    return v;
}

int cs_pair_parse(P *ps, int with_t, Csn *tout, int *errp,
                      int *c1p, int *r1p, int *d1p, int *e1p,
                      int *swp, int *shp)
{
    Val a, b;
    int c1, r1, c2, r2, d1, e1, d2, e2, sw, sh, dw, dh;
    *errp = 0;
    a = parse_condexpr(ps);
    if (!a.good) { *errp = a.err ? a.err : 0; return -1; }
    if (a.type != VT_RANGE) { val_free(&a); *errp = 6; return -1; }
    c1 = a.rng.start.col; r1 = a.rng.start.row;
    c2 = a.rng.end.col;   r2 = a.rng.end.row;
    val_free(&a);
    skip_ws(&ps->p);
    if (*ps->p != ',') { *errp = 3; return -1; }
    ps->p++;
    b = parse_condexpr(ps);
    if (!b.good) { *errp = b.err ? b.err : 0; return -1; }
    if (b.type != VT_RANGE) { val_free(&b); *errp = 6; return -1; }
    d1 = b.rng.start.col; e1 = b.rng.start.row;
    d2 = b.rng.end.col;   e2 = b.rng.end.row;
    val_free(&b);
    if (with_t) {
        Val t;
        skip_ws(&ps->p);
        if (*ps->p != ',') { *errp = 3; return -1; }
        ps->p++;
        t = parse_numarg(ps);
        if (!t.good) { *errp = t.err ? t.err : 0; return -1; }
        csn_copy(tout, &t.num);
        val_free(&t);
    }
    skip_ws(&ps->p);
    if (*ps->p != ')') { *errp = 3; return -1; }
    ps->p++;
    sw = c2 - c1 + 1; sh = r2 - r1 + 1;
    dw = d2 - d1 + 1; dh = e2 - e1 + 1;
    if (sw != dw || sh != dh) { *errp = 0; return -2; }
    *c1p = c1; *r1p = r1; *d1p = d1; *e1p = e1;
    *swp = sw; *shp = sh;
    return 0;
}

/* the shared row-major walk: 0 = ok (the visit count is the
 * caller's), else the error code 0 (the value-range class) */
int cs_pair_walk(int c1, int r1, int d1, int e1, int sw, int sh,
                     int holes, int *errp, void *ctx,
                     int (*visit)(void *ctx, const Csn *x,
                                  const Csn *y))
{
    int i, j;
    for (i = 0; i < sh; i++)
        for (j = 0; j < sw; j++) {
            Cell *x = cs_getcell(c1 + j, r1 + i);
            Cell *y = cs_getcell(d1 + j, e1 + i);
            int e;
            int xok = (x && x->type == CE_NUM && !x->iserr &&
                       !x->strres);
            int yok = (y && y->type == CE_NUM && !y->iserr &&
                       !y->strres);
            if (!xok || !yok) {
                if (holes) continue;
                *errp = 0;
                return 1;
            }
            e = visit(ctx, &x->val, &y->val);
            if (e) { *errp = 0; return 1; }    /* any visit failure
                                                  is the value-range
                                                  class */
        }
    return 0;
}

Csn g_bound_x;           /* the trial value of X */
int g_bound_on = 0;      /* the binding is active */

/* the function-library membership (the modularize split): the
 * groups' FN_ sets are disjoint - the routing order is irrelevant */
static int fn_math_member(int f)
{
    switch (f) {
    case FN_CEIL: case FN_FLOOR: case FN_DB: case FN_DBM: case FN_DBW:
    case FN_LIN: case FN_STEP: case FN_CLAMP: case FN_LERP:
    case FN_UNLERP: case FN_DIST: case FN_FNOT:
    case FN_EVEN: case FN_ODD: case FN_INVFACT: case FN_ISPRIME:
    case FN_RAND: case FN_RANDF: case FN_SEED:
    case FN_MOD: case FN_POWER: case FN_COMBIN: case FN_TRUNC:
    case FN_PERMUT: case FN_ROUND:
    case FN_NCR: case FN_NPR: case FN_ATAN2:
    case FN_SQRT: case FN_LOG: case FN_LN: case FN_ABS: case FN_EXP:
    case FN_SIN: case FN_COS: case FN_TAN: case FN_ASIN: case FN_ACOS:
    case FN_ATAN: case FN_SIGN: case FN_SGN: case FN_DEGREES:
    case FN_DEG: case FN_RADIANS: case FN_RAD: case FN_FACT:
    case FN_INTG: case FN_FRAC:
        return 1;
    }
    return 0;
}

static int fn_stats_member(int f)
{
    switch (f) {
    case FN_SLOPE: case FN_PROJ: case FN_DEPD: case FN_REGR:
    case FN_CORR: case FN_RSQ: case FN_INTEG: case FN_PCT:
    case FN_QUART: case FN_SUMPRODUCT:
    case FN_SUM: case FN_CNT: case FN_AVG: case FN_MAX: case FN_MIN:
    case FN_MED: case FN_FAND: case FN_FOR:
    case FN_SUMSQ: case FN_RMS:
    case FN_SUMABS: case FN_SUMPOS: case FN_SUMNEG:
    case FN_MAXABS: case FN_MINABS:
    case FN_GCD: case FN_LCM: case FN_HYPOT: case FN_FXOR:
    case FN_PRODUCT:
    case FN_VAR: case FN_VARP: case FN_STDEV: case FN_STDEVP:
        return 1;
    }
    return 0;
}

static int fn_eng_member(int f)
{
    switch (f) {
    case FN_CONV: case FN_ROOT: case FN_DIFF: case FN_SPLINE:
        return 1;
    }
    return 0;
}

static Val parse_primary(P *ps)
{
    Val v;
    const char *p = ps->p;
    memset(&v, 0, sizeof(v));
    skip_ws(&p);
    if (*p == '(') {
        Val t;
        ps->p = p + 1;
        ps->depth++;
        if (ps->depth > MAXDEPTH) { Val e; memset(&e, 0, sizeof(e)); val_err(&e, 12); return e; }
        t = parse_condexpr(ps);
        ps->depth--;
        skip_ws(&ps->p);
        if (!t.good) return t;
        if (*ps->p != ')') { val_free(&t); val_err(&t, 3); return t; }
        ps->p++;
        return t;
    }
    if (*p == '"') {
        const char *q = parse_string(p, &v);
        if (!q) return v;
        ps->p = q;
        return v;
    }
    if ((*p >= '0' && *p <= '9') || (*p == '.' && p[1] >= '0' && p[1] <= '9')) {
        const char *q = parse_num(p, &v);
        if (!q) return v;
        ps->p = q;
        return v;
    }
    if ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z')) {
        int l, d;
        if (is_coord_ahead(p, &l, &d)) {
            int a1, b1, ee = 0;
            const char *q = parse_coord_tok(p, &a1, &b1, &ee, NULL);
            if (!q) { val_err(&v, ee); return v; }
            /* a bare cell identifier is a REFERENCE value (user-ext
             * 2026-11); the value comes out through val_deref() where
             * the reference is consumed (option-3 semantics) */
            val_free(&v);
            memset(&v, 0, sizeof(v));
            v.type = VT_REF;
            v.ref.col = a1;
            v.ref.row = b1;
            v.good = 1;
            ps->p = q;
            return v;
        }
        /* word: function name */
        {
            char name[16];
            int n = 0, f;
            const char *q = p;
            while ((*q >= 'A' && *q <= 'Z') || (*q >= 'a' && *q <= 'z')) {
                if (n < 14) name[n++] = (char) toupper((unsigned char) *q);
                q++;
            }
            /* a digit TAIL sealed by '(' is part of the name (ATAN2,
             * 2026-11-15).  Safe: is_coord_ahead ran first, so a word
             * that letters+digits would make a coordinate never gets
             * here - a function name may never LOOK like a
             * coordinate. */
            if (*q >= '0' && *q <= '9') {
                const char *r = q;
                while (*r >= '0' && *r <= '9') r++;
                if (*r == '(') {
                    while (q < r) {
                        if (n < 14) name[n++] = (char) *q;
                        q++;
                    }
                }
            }
            name[n] = '\0';
            skip_ws(&q);
            if (*q != '(') {
                /* the ROOT bound variable: a bare X (any case) inside
                 * a captured ROOT argument - the COLIDX
                 * scoped-argument precedent.  Safe: is_coord_ahead
                 * ran first (X2 is a reference) and a function call
                 * would have its '('. */
                if (g_bound_on && n == 1 && name[0] == 'X') {
                    val_free(&v);
                    memset(&v, 0, sizeof(v));
                    csn_copy(&v.num, &g_bound_x);
                    v.good = 1;
                    ps->p = q;
                    return v;
                }
                val_err(&v, 6);
                ps->p = q;
                return v;
            }
            f = fnid(name);
            if (f == FN_UNKNOWN) { val_err(&v, 4); ps->p = q + 1; return v; }
            ps->p = q + 1;
            skip_ws(&ps->p);
            /* the function libraries (the modularize split): each
             * group owns a disjoint FN_ set and returns the Val
             * directly; the predicates are the groups' membership.
             * AFTER the name + '(' consumption - the blocks expect
             * ps->p there (the q + 1 rule above). */
            /* the fuzzy constants MUST be initialized before the
             * libraries run: fn_math's NOT/XOR domain checks and
             * fn_stats's FAND/FOR/SUMPOS/SUMNEG all read them (the
             * 13d2091 regression - the modularize split's early
             * returns bypassed the old in-function init, and the
             * BSS-zero constants made NOT(1) a domain error on a
             * cold start).  Lazy-at-dispatch: correct on EVERY
             * entry path (headless --test evaluates with no app
             * init), one guard branch per call. */
            cs_fuzzy_consts();
            if (fn_math_member(f)) return cs_fn_math(f, ps);
            if (fn_stats_member(f)) return cs_fn_stats(f, ps);
            if (fn_eng_member(f)) return cs_fn_eng(f, ps);
            if (f == FN_PI) {
                if (*ps->p == ')') ps->p++;
                else { val_err(&v, 6); return v; }
                val_free(&v);
                csn_pi(&v.num); v.good = 1;
                return v;
            }
            if (f == FN_E) {
                if (*ps->p == ')') ps->p++;
                else { val_err(&v, 6); return v; }
                val_free(&v);
                csn_e(&v.num); v.good = 1;
                return v;
            }
            if (f == FN_ROW || f == FN_COL) {
                /* the row/column, 1-indexed: IN A STORED FORMULA the
                 * cell's own position (the evaluation context set by
                 * the recalculation, the commit and the copy);
                 * asked context-free (the ?-calculator, the dialogs)
                 * the current cursor answers (2026-11-14) */
                if (*ps->p == ')') ps->p++;
                else { val_err(&v, 6); return v; }
                val_free(&v);
                if (cs_eval_ctx_on)
                    csn_from_int(&v.num, f == FN_ROW ?
                                 (long) (cs_eval_ctx_row + 1) :
                                 (long) (cs_eval_ctx_col + 1));
                else
                    csn_from_int(&v.num, f == FN_ROW ?
                                 (long) (curRow + 1) :
                                 (long) (curCol + 1));
                v.good = 1;
                return v;
            }
            if (f == FN_REF) {
                /* REF(col,row): both coordinates are one-based numeric
                 * expressions (option-3: a Reference argument derefs,
                 * so REF(A1,5) uses A1's value).  Rejects fractional,
                 * zero/negative and out-of-limits coordinates. */
                Val a, b;
                int cc, rr;
                Csn tc, tr;
                a = parse_numarg(ps);
                if (!a.good) return a;
                skip_ws(&ps->p);
                if (*ps->p != ',') { val_err(&v, 3); val_free(&a); return v; }
                ps->p++;
                b = parse_numarg(ps);
                if (!b.good) { val_free(&a); val_free(&b); return b; }
                skip_ws(&ps->p);
                if (*ps->p != ')') { val_err(&v, 3); val_free(&a); val_free(&b); return v; }
                ps->p++;
                if (!csn_integer_part(&a.num, &tc) ||
                    !csn_integer_part(&b.num, &tr)) {
                    val_free(&a); val_free(&b);
                    val_err(&v, 0);            /* fractional coordinate */
                    return v;
                }
                if (!ref_coord_ok(&tc, 1, CS_MAXCOL) ||
                    !ref_coord_ok(&tr, 1, CS_MAXROW)) {
                    val_free(&a); val_free(&b);
                    val_err(&v, 1);            /* out of limits */
                    return v;
                }
                cc = (int) csn_to_long_val(&tc);
                rr = (int) csn_to_long_val(&tr);
                val_free(&a); val_free(&b);
                val_free(&v);
                memset(&v, 0, sizeof(v));
                csn_zero(&v.num);
                v.type = VT_REF;
                v.ref.col = cc - 1;
                v.ref.row = rr - 1;
                v.good = 1;
                return v;
            }
            if (f == FN_VAL) {
                /* VAL(cell): the TYPED value of a single referenced
                 * cell (user-refined 2026-11-13): a numeric cell -> a
                 * Number, a TEXT cell -> its content as a String, an
                 * empty/allocated/error cell -> Error 1 */
                Val a = parse_condexpr(ps);
                Cell *cl;
                if (!a.good) return a;
                if (a.type != VT_REF) { val_free(&a); val_err(&v, 6); return v; }
                skip_ws(&ps->p);
                if (*ps->p != ')') { val_err(&v, 3); val_free(&a); return v; }
                ps->p++;
                cl = cs_getcell(a.ref.col, a.ref.row);
                val_free(&a);
                val_free(&v);
                memset(&v, 0, sizeof(v));
                csn_zero(&v.num);
                v.type = VT_NUM;
                /* the derived type first: a string result is the value */
                if (cl && cl->strres && !cl->iserr) {
                    v.str = cs_strdup(cl->strres);
                    if (!v.str) { val_err(&v, 0); return v; }
                    v.type = VT_STR;
                    v.good = 1;
                    return v;
                }
                if (cl && cl->type == CE_NUM && !cl->iserr) {
                    csn_copy(&v.num, &cl->val);
                    v.good = 1;
                    return v;
                }
                if (cl && cl->type == CE_TEXT && cl->cont && !cl->iserr) {
                    v.str = cs_strdup(cl->cont);
                    if (!v.str) { val_err(&v, 0); return v; }
                    v.type = VT_STR;
                    v.good = 1;
                    return v;
                }
                val_err(&v, 1);     /* empty/allocated/error cell */
                return v;
            }
            if (f == FN_COLIDX) {
                /* COLIDX(x): the 1-based column index.  The argument is
                 * a column designator (a 1-2-letter word NOT followed
                 * by '(' - scoped to COLIDX, no global grammar change),
                 * a quoted designator string, or a Reference (its
                 * column; the row is ignored). */
                Val a;
                const char *p = ps->p;
                skip_ws(&p);
                if ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z')) {
                    /* a word: the designator form when it is 1-2
                     * letters cleanly ended (not a function call, not
                     * a coordinate like A1 - that falls through to the
                     * expression path) */
                    const char *q = p;
                    while ((*q >= 'A' && *q <= 'Z') ||
                           (*q >= 'a' && *q <= 'z')) q++;
                    if (q - p <= 2 && (*q == ')' || *q == ' ')) {
                        int idx = colidx_word(p, (int) (q - p));
                        ps->p = q;
                        skip_ws(&ps->p);
                        if (*ps->p != ')') { val_err(&v, 3); return v; }
                        ps->p++;
                        val_free(&v);
                        memset(&v, 0, sizeof(v));
                        csn_zero(&v.num);
                        v.type = VT_NUM;
                        if (idx) {
                            csn_from_int(&v.num, idx);
                            v.good = 1;
                            return v;
                        }
                        val_err(&v, 1);    /* beyond DW */
                        return v;
                    }
                }
                /* the general forms: a quoted designator or a Reference */
                if (*p == ')') { val_err(&v, 3); return v; }   /* no arg */
                a = parse_condexpr(ps);
                if (!a.good) return a;
                skip_ws(&ps->p);
                if (*ps->p != ')') { val_err(&v, 3); val_free(&a); return v; }
                ps->p++;
                if (a.type == VT_STR) {
                    int idx = colidx_word(a.str, (int) strlen(a.str));
                    val_free(&a);
                    val_free(&v);
                    memset(&v, 0, sizeof(v));
                    csn_zero(&v.num);
                    v.type = VT_NUM;
                    if (idx) {
                        csn_from_int(&v.num, idx);
                        v.good = 1;
                        return v;
                    }
                    val_err(&v, 1);        /* not a column designator */
                    return v;
                }
                if (a.type == VT_REF) {
                    int idx = a.ref.col + 1;
                    val_free(&a);
                    val_free(&v);
                    memset(&v, 0, sizeof(v));
                    csn_zero(&v.num);
                    v.type = VT_NUM;
                    csn_from_int(&v.num, idx);
                    v.good = 1;
                    return v;
                }
                val_free(&a);
                val_err(&v, 6);            /* wrong type */
                return v;
            }
            if (f == FN_CHR) {
                /* CHR(n): the character with the 7-bit printable code
                 * n (32..127); everything else is Error 0 (user-ext
                 * 2026-11-13) */
                Val a = parse_numarg(ps);
                int cc;
                Csn t;
                if (!a.good) return a;
                skip_ws(&ps->p);
                if (*ps->p != ')') { val_err(&v, 3); val_free(&a); return v; }
                ps->p++;
                if (!csn_integer_part(&a.num, &t)) {
                    val_free(&a); val_err(&v, 0); return v;
                }
                cc = (int) csn_to_long_val(&t);
                val_free(&a);
                if (cc < 32 || cc > 127) { val_err(&v, 0); return v; }
                val_free(&v);
                memset(&v, 0, sizeof(v));
                csn_zero(&v.num);
                v.str = (char *) malloc(2);
                if (!v.str) { val_err(&v, 0); return v; }
                v.str[0] = (char) cc;
                v.str[1] = '\0';
                v.type = VT_STR;
                v.good = 1;
                return v;
            }
            if (f == FN_ORD) {
                /* ORD(s): the 7-bit code of a STRING OF LENGTH 1 with
                 * a printable byte (32..127); a length other than 1,
                 * an out-of-range byte, a Number argument, or an empty
                 * string is an error (user-ext 2026-11-13) */
                Val a = parse_condexpr(ps);
                int blen;
                unsigned char c0;
                if (!a.good) return a;
                skip_ws(&ps->p);
                if (*ps->p != ')') { val_err(&v, 3); val_free(&a); return v; }
                ps->p++;
                if (a.type == VT_REF) {
                    int de = val_deref(&a);
                    if (de >= 0) { val_free(&a); val_err(&v, de); return v; }
                }
                if (a.type != VT_STR || !a.str) {
                    val_free(&a); val_err(&v, 6); return v;
                }
                blen = (int) strlen(a.str);
                c0 = (unsigned char) a.str[0];
                val_free(&a);
                val_free(&v);
                memset(&v, 0, sizeof(v));
                csn_zero(&v.num);
                v.type = VT_NUM;
                if (blen != 1 || c0 < 32 || c0 > 127) {
                    val_err(&v, 0);
                    return v;
                }
                csn_from_int(&v.num, (long) c0);
                v.good = 1;
                return v;
            }
        }
    }
    val_err(&v, 6);
    ps->p = p;
    return v;
}

/* percent postfix binds to the primary just parsed */
static Val parse_unary(P *ps)
{
    const char *p = ps->p;
    Val v;
    memset(&v, 0, sizeof(v));
    skip_ws(&p);
    if (*p == '-' || *p == '+') {
        Val t;
        int neg = (*p == '-');
        int e;
        ps->p = p + 1;
        t = parse_unary(ps);
        if (!t.good) return t;
        e = val_deref(&t);
        if (e >= 0) { val_free(&t); val_err(&t, e); return t; }
        if (t.type == VT_STR) {
            if (neg) { val_free(&t); val_err(&t, 6); return t; }
            return t;      /* a leading '+' affirms: +CHR(65) is "A" */
        }
        if (neg) csn_neg(&t.num, &t.num);
        return t;
    }
    v = parse_primary(ps);
    if (!v.good) return v;
    /* NOTE: no eager dereference here - a Reference must survive to
     * the operators (the '>' range construction sees raw references);
     * each operator dereferences its operands at the point of use */
    /* '**' power (manual 4.7): right-associative, binds tighter than
     * '*' and '/' so that 12*10**-3 is 12*(10**-3) */
    for (;;) {
        const char *p2 = ps->p;
        skip_ws(&p2);
        if (*p2 == '*' && p2[1] == '*') {
            Val b;
            int err, e;
            ps->p = p2 + 2;
            b = parse_unary(ps);
            if (!b.good) { val_free(&v); val_free(&b); return b; }
            e = val_deref(&v);
            if (e >= 0) { val_free(&v); val_free(&b); val_err(&v, e); return v; }
            e = val_deref(&b);
            if (e >= 0) { val_free(&v); val_free(&b); val_err(&v, e); return v; }
            if (v.type == VT_STR || b.type == VT_STR) { val_free(&v); val_free(&b); val_err(&v, 6); return v; }
            if (v.type == VT_RANGE || b.type == VT_RANGE) { val_free(&v); val_free(&b); val_err(&v, 6); return v; }
            err = csn_pow(&v.num, &v.num, &b.num);
            val_free(&b);
            if (err) { val_err(&v, 0); return v; }
            continue;
        }
        break;
    }
    for (;;) {
        const char *p2 = ps->p;
        skip_ws(&p2);
        if (*p2 == '%') {
            int err, e;
            e = val_deref(&v);
            if (e >= 0) { val_free(&v); val_err(&v, e); return v; }
            if (v.type == VT_STR || v.type == VT_RANGE) { val_free(&v); val_err(&v, 6); return v; }
            err = csn_scale10(&v.num, &v.num, -2);   /* v / 100 exactly */
            if (err) { val_err(&v, 0); return v; }
            v.type = VT_NUM;
            ps->p = p2 + 1;
            /* "140%E4": a percent followed by a term multiplies it by
               the term (140% x E4 = 1.4 x E4) */
            {
                const char *q2 = ps->p;
                skip_ws(&q2);
                if ((*q2 >= '0' && *q2 <= '9') || *q2 == '.' ||
                    *q2 == '(' || *q2 == '"' ||
                    ((*q2 >= 'A' && *q2 <= 'Z') || (*q2 >= 'a' && *q2 <= 'z'))) {
                    Val b = parse_unary(ps);
                    if (!b.good) { val_free(&v); val_free(&b); return b; }
                    {
                        int e = val_deref(&b);
                        if (e >= 0) { val_free(&v); val_free(&b); val_err(&v, e); return v; }
                    }
                    if (v.type == VT_STR || b.type == VT_STR) { val_free(&v); val_free(&b); val_err(&v, 6); return v; }
                    if (v.type == VT_RANGE || b.type == VT_RANGE) { val_free(&v); val_free(&b); val_err(&v, 6); return v; }
                    err = csn_mul(&v.num, &v.num, &b.num);
                    val_free(&b);
                    if (err) { val_err(&v, 0); return v; }
                    continue;
                }
            }
            continue;
        }
        break;
    }
    return v;
}

static Val parse_mul(P *ps)
{
    Val a;
    memset(&a, 0, sizeof(a));
    a = parse_unary(ps);
    if (!a.good) return a;
    /* no eager dereference: 'a' stays raw (possibly a Reference) until
     * an operator actually consumes it */
    for (;;) {
        const char *p = ps->p;
        Val b;
        int op, err, e;
        memset(&b, 0, sizeof(b));
        skip_ws(&p);
        if (*p == ':') break;
        if (*p != '*' && *p != '/') break;
        op = (*p == '*') ? 0 : 1;
        ps->p = p + 1;
        b = parse_unary(ps);
        if (!b.good) { val_free(&a); val_free(&b); return b; }
        /* both operands are consumed here: deref (option 3) */
        e = val_deref(&a);
        if (e >= 0) { val_free(&a); val_free(&b); val_err(&a, e); return a; }
        e = val_deref(&b);
        if (e >= 0) { val_free(&a); val_free(&b); val_err(&a, e); return a; }
        if (a.type == VT_STR || b.type == VT_STR) { val_free(&a); val_free(&b); val_err(&a, 6); return a; }
        if (a.type == VT_RANGE || b.type == VT_RANGE) { val_free(&a); val_free(&b); val_err(&a, 6); return a; }
        if (a.type == VT_BOOL && b.type == VT_BOOL && op == 0) {
            /* logical AND */
            csn_from_int(&a.num,
                         (!csn_is_zero(&a.num) && !csn_is_zero(&b.num)) ? 1 : 0);
        } else if (op == 0) {
            err = csn_mul(&a.num, &a.num, &b.num);
            if (err) { val_free(&a); val_free(&b); val_err(&a, 0); return a; }
        } else {
            if (csn_is_zero(&b.num)) { val_free(&a); val_free(&b); val_err(&a, 0); return a; }
            err = csn_div(&a.num, &a.num, &b.num);
            if (err) { val_free(&a); val_free(&b); val_err(&a, 0); return a; }
        }
        val_free(&b);
    }
    return a;
}

static Val parse_add(P *ps)
{
    Val a;
    memset(&a, 0, sizeof(a));
    a = parse_mul(ps);
    if (!a.good) return a;
    /* no eager dereference: 'a' stays raw until an operator consumes it */
    for (;;) {
        const char *p = ps->p;
        Val b;
        int op, err, e;
        memset(&b, 0, sizeof(b));
        skip_ws(&p);
        if (*p == ':') break;
        if (*p != '+' && *p != '-') break;
        op = *p;
        if (p[1] == '\0') { val_free(&a); val_err(&a, 7); ps->p = p + 1; return a; }
        ps->p = p + 1;
        b = parse_mul(ps);
        if (!b.good) { val_free(&a); val_free(&b); return b; }
        /* both operands are consumed here: deref (option 3) */
        e = val_deref(&a);
        if (e >= 0) { val_free(&a); val_free(&b); val_err(&a, e); return a; }
        e = val_deref(&b);
        if (e >= 0) { val_free(&a); val_free(&b); val_err(&a, e); return a; }
        if (a.type == VT_STR || b.type == VT_STR ||
            a.type == VT_RANGE || b.type == VT_RANGE) {
            val_free(&a); val_free(&b); val_err(&a, 6); return a;
        }
        if (op == '+') {
            if (a.type == VT_BOOL && b.type == VT_BOOL) {
                /* logical OR */
                csn_from_int(&a.num,
                             (!csn_is_zero(&a.num) || !csn_is_zero(&b.num)) ? 1 : 0);
            } else {
                err = csn_add(&a.num, &a.num, &b.num);
                if (err) { val_free(&a); val_free(&b); val_err(&a, 0); return a; }
                a.type = VT_NUM;
            }
        } else {
            err = csn_sub(&a.num, &a.num, &b.num);
            if (err) { val_free(&a); val_free(&b); val_err(&a, 0); return a; }
            a.type = VT_NUM;
        }
        val_free(&b);
    }
    return a;
}

static Val parse_concat(P *ps);

/* string concatenation with '&' (user-ext 2026-11-13): String & String
 * only - mixing a Number in is Error 6 (the strict rule).  Sits
 * between the additive and the comparison levels. */
static Val parse_concat(P *ps)
{
    Val a;
    memset(&a, 0, sizeof(a));
    a = parse_add(ps);
    if (!a.good) return a;
    /* no eager dereference: a Reference stays raw for '>' (which sits
     * ABOVE this level) - the dereference happens at the operation */
    for (;;) {
        const char *p = ps->p;
        Val b;
        int e;
        memset(&b, 0, sizeof(b));
        skip_ws(&p);
        if (*p == ':') break;
        if (*p != '&') break;
        ps->p = p + 1;
        b = parse_add(ps);
        if (!b.good) { val_free(&a); val_free(&b); return b; }
        /* both operands are consumed here: deref (option 3) */
        e = val_deref(&a);
        if (e >= 0) { val_free(&a); val_free(&b); val_err(&a, e); return a; }
        e = val_deref(&b);
        if (e >= 0) { val_free(&a); val_free(&b); val_err(&a, e); return a; }
        if (a.type == VT_STR && b.type == VT_STR) {
            char *cc = (char *) malloc(strlen(a.str) + strlen(b.str) + 1);
            Val rv;
            if (!cc) { val_free(&a); val_free(&b); val_err(&a, 0); return a; }
            strcpy(cc, a.str);
            strcat(cc, b.str);
            val_free(&a);
            val_free(&b);
            memset(&rv, 0, sizeof(rv));
            rv.str = cc;
            rv.type = VT_STR;
            rv.good = 1;
            a = rv;
            continue;
        }
        val_free(&a); val_free(&b);
        val_err(&a, 6);
        return a;
    }
    return a;
}

static Val parse_cmp(P *ps)
{
    Val a;
    memset(&a, 0, sizeof(a));
    a = parse_concat(ps);
    if (!a.good) return a;
    {
        const char *p = ps->p;
        Val b;
        int op, r, e;
        memset(&b, 0, sizeof(b));
        skip_ws(&p);
        if (*p == ':') return a;
        if (*p == '<') {
            if (p[1] == '=') op = 2;       /* <= */
            else if (p[1] == '>') op = 4;  /* <> */
            else op = 1;                   /* <  */
        } else if (*p == '>') {
            if (p[1] == '=') op = 6;       /* >= (the mirror of <=, the
                                            * user's threshold tests
                                            * reached for it, 2026-11-15) */
            else op = 5;                   /* >  */
        }
        else if (*p == '=') op = 3;
        else return a;
        ps->p = p + ((op == 2 || op == 4 || op == 6) ? 2 : 1);
        memset(&b, 0, sizeof(b));
        csn_zero(&b.num);
        b = parse_add(ps);
        if (!b.good) { val_free(&a); val_free(&b); return b; }
        /* range construction: reference > reference (user-ext 2026-11)
         * - decided BEFORE any dereference, so it never competes with
         * the numeric comparison.  The range is a normalized
         * RECTANGLE (user decision 2026-11: A1>E5 addresses the whole
         * block; REGR keeps its own 1-D requirement) */
        if (op == 5 && a.type == VT_REF && b.type == VT_REF) {
            CsRng rg;
            rg.start = a.ref;
            rg.end = b.ref;
            cs_range_norm(&rg.start.col, &rg.start.row,
                          &rg.end.col, &rg.end.row);
            val_free(&b);
            val_free(&a);
            memset(&a, 0, sizeof(a));
            csn_zero(&a.num);
            a.type = VT_RANGE;
            a.rng = rg;
            a.good = 1;
            return a;
        }
        /* comparisons consume values: references deref (option 3) */
        e = val_deref(&a);
        if (e >= 0) { val_free(&a); val_free(&b); val_err(&a, e); return a; }
        e = val_deref(&b);
        if (e >= 0) { val_free(&a); val_free(&b); val_err(&a, e); return a; }
        /* STRING vs STRING: the six operators via the byte order
         * (user-ext 2026-11-13) - the same collating sequence the
         * sort's text keys use; case-sensitive 7-bit ASCII */
        if (a.type == VT_STR && b.type == VT_STR) {
            int cv = strcmp(a.str, b.str);
            switch (op) {
            case 1: r = (cv < 0); break;
            case 2: r = (cv <= 0); break;
            case 3: r = (cv == 0); break;
            case 4: r = (cv != 0); break;
            case 5: r = (cv > 0); break;
            case 6: r = (cv >= 0); break;
            default: r = (cv > 0); break;
            }
            csn_from_int(&a.num, r ? 1 : 0);
            a.type = VT_BOOL;
            val_free(&b);
            return a;
        }
        /* MIXED string/number (through any path) is an error */
        if (a.type == VT_STR || b.type == VT_STR) { val_free(&a); val_free(&b); val_err(&a, 6); return a; }
        if (a.type == VT_RANGE || b.type == VT_RANGE) { val_free(&a); val_free(&b); val_err(&a, 6); return a; }
        r = csn_cmp(&a.num, &b.num);
        switch (op) {
        case 1: r = (r < 0); break;
        case 2: r = (r <= 0); break;
        case 3: r = (r == 0); break;
        case 4: r = (r != 0); break;
        case 5: r = (r > 0); break;
        case 6: r = (r >= 0); break;
        default: r = (r > 0); break;
        }
        csn_from_int(&a.num, r ? 1 : 0);
        a.type = VT_BOOL;
        val_free(&b);
        return a;
    }
}

/* ---- conditional branches and side-effect statements ---------------- */

/* the side-effect state (eval.c): RECALC()/RECALC(cell) request that
 * the calling context iterates whole-sheet passes */
extern int cs_recalc_requested;
extern int cs_recalc_target_on;
extern unsigned char cs_recalc_target_col, cs_recalc_target_row;

/* poll for an ESC keystroke (screen.c, non-blocking); 1 = ESC seen */
extern int cs_poll_escape(void);

/* execute SET(cell,value): the value is fully evaluated first, then
 * the target is written (SET(A1,A1+1) uses A1's previous value) */
/* 1 = the text is a pure number literal: its re-evaluation yields the
 * same constant every pass, so SET may replace the entry with the
 * written value.  Anything else (an expression, a reference, a
 * conditional) is a formula: SET into that cell updates the VALUE and
 * keeps the entry text, so a state machine whose counter targets its
 * own cell keeps its program (2026-11-13). */
static int num_literal_p(const char *s)
{
    int dig = 0;
    while (*s == ' ') s++;
    if (*s == '+' || *s == '-') s++;
    while (*s >= '0' && *s <= '9') { s++; dig = 1; }
    if (*s == '.') {
        s++;
        while (*s >= '0' && *s <= '9') { s++; dig = 1; }
    }
    if (!dig) return 0;
    if (*s == 'e' || *s == 'E') {
        s++;
        if (*s == '+' || *s == '-') s++;
        if (!(*s >= '0' && *s <= '9')) return 0;
        while (*s >= '0' && *s <= '9') s++;
    }
    while (*s == ' ') s++;
    return *s == '\0';
}

static void exec_set_stmt(const char *args, int *err)
{
    const char *w;
    P sub;
    Val tgt, v;
    char just, oldjust;
    Cell *cell;
    int e;
    CellType oldtype;
    Csn oldval;
    char *oldcont;

    *err = -1;
    /* the target: a general expression that must resolve to exactly
     * one Reference (a Range target is Error 6); NO dereference - the
     * reference is the cell to write */
    w = args;
    while (*w == ' ') w++;
    memset(&sub, 0, sizeof(sub));
    sub.p = w;
    sub.dry = 0;
    tgt = parse_condexpr(&sub);
    if (!tgt.good) {
        *err = tgt.err;
        val_free(&tgt);
        return;
    }
    if (tgt.type != VT_REF) { val_free(&tgt); *err = 6; return; }
    cell = cs_alloc_cell(tgt.ref.col, tgt.ref.row);
    if (!cell) { cs_msg("MEMORY IS TOO LOW"); val_free(&tgt); *err = 0; return; }
    skip_ws(&sub.p);
    if (*sub.p != ',') {
        val_free(&tgt); *err = 7;
        cs_release_if_empty(tgt.ref.col, tgt.ref.row);
        return;
    }
    sub.p++;

    /* the value: fully evaluated BEFORE the target is modified */
    v = parse_condexpr(&sub);
    if (!v.good) {
        *err = v.err;                   /* 0 = the value-range class */
        val_free(&v);
        cs_release_if_empty(tgt.ref.col, tgt.ref.row);
        return;
    }
    while (*sub.p == ' ') sub.p++;
    if (*sub.p) { val_free(&v); val_free(&tgt); *err = 7;
        cs_release_if_empty(tgt.ref.col, tgt.ref.row); return; }
    e = val_deref(&v);                  /* option 3: a value derefs */
    if (e >= 0) { val_free(&v); val_free(&tgt); *err = e;
        cs_release_if_empty(tgt.ref.col, tgt.ref.row); return; }
    if (v.type == VT_RANGE) { val_free(&v); val_free(&tgt); *err = 6;
        cs_release_if_empty(tgt.ref.col, tgt.ref.row); return; }

    /* the entry-pool budget was checked by cs_alloc_cell (NULL =>
     * MEMORY IS TOO LOW at the target resolution) */

    /* the change notification is HONEST (the stability criterion is
     * "a pass changes no stored value"): snapshot the old state and
     * mark the sheet dirty only when the stored state really differs */
    oldtype = cell->type;
    csn_copy(&oldval, &cell->val);
    oldjust = cell->just;
    oldcont = cell->cont ? cs_strdup(cell->cont) : NULL;

    if (v.type == VT_STR) {
        /* text: an optional \r / \l / \c prefix sets the justification */
        const char *txt = v.str;
        just = 'L';
        if (txt[0] == '\\' && (txt[1] == 'r' || txt[1] == 'R')) { just = 'R'; txt += 2; }
        else if (txt[0] == '\\' && (txt[1] == 'l' || txt[1] == 'L')) { just = 'L'; txt += 2; }
        else if (txt[0] == '\\' && (txt[1] == 'c' || txt[1] == 'C')) { just = 'C'; txt += 2; }
        cs_set_text(cell, txt, just);
    } else if (cell->type == CE_NUM && cell->cont &&
               !num_literal_p(cell->cont)) {
        /* numeric into a FORMULA cell: the value changes, the entry
         * text stays - the formula must survive a SET into its own
         * cell (self-targeting counters, 2026-11-13) */
        csn_copy(&cell->val, &v.num);
        cell->iserr = 0;
        if (cell->strres) { free(cell->strres); cell->strres = NULL; }
    } else {
        /* numeric into an empty/text/literal cell: the cell becomes a
         * plain value (no reference text) */
        char fb[64];
        csn_fmt_fixed(&v.num, 12, fb, (int) sizeof(fb));
        if (!fb[0]) csn_fmt_sci(&v.num, 12, fb, (int) sizeof(fb));
        cs_set_num(cell, fb, &v.num, 0, NULL);
    }
    /* idempotent writes do not keep the iteration alive */
    if (oldtype == CE_EMPTY ||
        oldtype != cell->type ||
        (cell->type == CE_NUM && csn_cmp(&cell->val, &oldval) != 0) ||
        (cell->type == CE_TEXT &&
         (oldjust != cell->just ||
          (oldcont ? !cell->cont || strcmp(oldcont, cell->cont) != 0
                   : cell->cont != NULL)))) {
        cs_mark_sheet_change();
    }
    if (oldcont) free(oldcont);
    val_free(&v);
    val_free(&tgt);
    cs_recount_entries();
}

/* execute RECALC() / RECALC(cell): both mark the recalculation
 * request; WITH an argument the cell is the one-shot VOLATILE target
 * - its first visit in the settling passes redraws it (the explicit
 * re-roll), everything else retains */
static void exec_recalc_stmt(const char *args, int *err)
{
    const char *w;
    P sub;
    Val a;

    *err = -1;
    w = args;
    while (*w == ' ') w++;
    if (*w) {
        memset(&sub, 0, sizeof(sub));
        sub.p = w;
        a = parse_condexpr(&sub);
        if (!a.good) {
            *err = a.err;
            val_free(&a);
            return;
        }
        /* the argument is a single Reference */
        if (a.type != VT_REF) { val_free(&a); *err = 6; return; }
        cs_recalc_target_col = (unsigned char) a.ref.col;
        cs_recalc_target_row = (unsigned char) a.ref.row;
        cs_recalc_target_on = 1;
        val_free(&a);
    }
    cs_recalc_requested = 1;
}

/* execute one statement piece.  Returns 1 = the piece was a
 * side-effect call (*err: -1 = ok, else the error code), 0 = not a
 * side-effect call (a value piece). */
static int side_effect_stmt(const char *piece, int *err, int dry)
{
    char buf[CS_EDITMAX + 4];
    int sl, isset, isrec;
    const char *kw;
    *err = -1;
    while (*piece == ' ') piece++;
    sl = (int) strlen(piece);
    while (sl > 0 && piece[sl - 1] == ' ') sl--;
    if (sl < 4 || sl >= (int) sizeof(buf)) return 0;
    memcpy(buf, piece, (size_t) sl);
    buf[sl] = '\0';
    if (buf[sl - 1] != ')') return 0;
    isset = (toupper((unsigned char) buf[0]) == 'S' &&
             toupper((unsigned char) buf[1]) == 'E' &&
             toupper((unsigned char) buf[2]) == 'T' &&
             buf[3] == '(');
    isrec = (toupper((unsigned char) buf[0]) == 'R' &&
             toupper((unsigned char) buf[1]) == 'E' &&
             toupper((unsigned char) buf[2]) == 'C' &&
             toupper((unsigned char) buf[3]) == 'A' &&
             toupper((unsigned char) buf[4]) == 'L' &&
             toupper((unsigned char) buf[5]) == 'C' &&
             buf[6] == '(');
    if (!isset && !isrec) return 0;
    kw = isset ? buf + 3 : buf + 6;
    buf[sl - 1] = '\0';                 /* drop the closing ')' */
    if (dry) {
        /* parse-only mode (the factorial-entry syntax check): the
         * statement is recognized, not executed */
        *err = -1;
        return 1;
    }
    if (isset) exec_set_stmt(kw + 1, err);
    else exec_recalc_stmt(kw + 1, err);
    /* the exec errors propagate: run_branch treats a return of 2 with
     * *err >= 0 as a failing side-effect call (0 = the value-range
     * class is a real error too) */
    return (*err == -1) ? 1 : 2;
}

/* a conditional branch as a statement list: pieces split at ';'
 * (depth- and quote-aware).  Exactly one piece is the value-producing
 * expression; the others must be side-effect calls, executed in
 * written order.  Returns 0 on success (the result in *rv), else the
 * error code (13 = user interrupt). */
static int run_branch(char *text, Val *rv, int dry)
{
    char *p = text;
    int values = 0;
    const char *w = text;
    val_free(rv);
    memset(rv, 0, sizeof(*rv));
    csn_zero(&rv->num);
    while (*w == ' ') w++;
    if (!*w) {                          /* an empty branch assigns 0 */
        rv->good = 1;
        return 0;
    }
    for (;;) {
        char *q = p;
        int depth = 0, inq = 0, save, r, serr;
        while (*q) {
            if (*q == '"') inq = !inq;
            else if (!inq && *q == '(') depth++;
            else if (!inq && *q == ')') depth--;
            else if (!inq && depth == 0 && *q == ';') break;
            q++;
        }
        save = *q;
        *q = '\0';
        r = side_effect_stmt(p, &serr, dry);
        if (r == 2) {                       /* a failing side-effect call */
            val_free(rv);
            memset(rv, 0, sizeof(*rv));
            csn_zero(&rv->num);
            val_err(rv, serr);
            return 1;
        }
        if (r == 0) {
            /* the value piece: exactly one per branch */
            P sub;
            Val v;
            if (values) { val_err(rv, 7); return 1; }
            memset(&sub, 0, sizeof(sub));
            sub.p = p;
            sub.dry = dry;
            v = parse_condexpr(&sub);
            if (!v.good) {
                int e = v.err;
                val_free(&v);
                val_err(rv, e);
                return 1;
            }
            while (*sub.p == ' ') sub.p++;
            if (*sub.p) { val_free(&v); val_err(rv, 7); return 1; }
            *rv = v;
            values++;
        }
        if (!dry && cs_poll_escape()) {     /* interrupt between statements */
            val_free(rv);
            memset(rv, 0, sizeof(*rv));
            csn_zero(&rv->num);
            val_err(rv, KW_ABORT);
            cs_msg("User interrupted execution");
            return 1;
        }
        *q = (char) save;
        if (!save) break;
        p = q + 1;
    }
    if (values != 1) { val_err(rv, 7); return 1; }
    return 0;
}

/* the extent of a conditional branch starting at q: the matching ':'
 * at paren depth 0 (outside quotes), or the enclosing ',' / ')', or
 * the string end.  *term receives the terminator (or '\0'). */
static const char *branch_end(const char *q, char *term)
{
    int depth = 0, inq = 0;
    *term = '\0';
    for (; *q; q++) {
        if (*q == '"') inq = !inq;
        else if (!inq && *q == '(') depth++;
        else if (!inq && *q == ')') {
            if (depth == 0) { *term = ')'; return q; }
            depth--;
        }
        else if (!inq && depth == 0 && *q == ',') { *term = ','; return q; }
        else if (!inq && depth == 0 && *q == ':') { *term = ':'; return q; }
    }
    return q;
}

Val parse_condexpr(P *ps)
{
    Val cond;
    memset(&cond, 0, sizeof(cond));
    cond = parse_cmp(ps);
    if (!cond.good) return cond;
    {
        const char *p = ps->p;
        skip_ws(&p);
        if (*p == ':') {
            /* the condition is consumed HERE: dereference it (option 3)
             * before the truth test - a bare Reference cond reads its
             * cell; a Range cond is a type error */
            int de = val_deref(&cond);
            if (de >= 0) { val_free(&cond); val_err(&cond, de); return cond; }
        }
        if (*p == ':') {
            /* DEFERRED branch execution: the branch texts are copied
             * and only the SELECTED one is parsed and executed - the
             * unselected branch must not run its side effects */
            char tbuf[CS_EDITMAX + 4], fbuf[CS_EDITMAX + 4];
            const char *q = p + 1, *fe;
            char term;
            int tl, fl, ctrue, r;
            Val t, f;
            q = branch_end(q, &term);
            tl = (int) (q - (p + 1));
            if (tl >= (int) sizeof(tbuf)) tl = (int) sizeof(tbuf) - 1;
            memcpy(tbuf, p + 1, (size_t) tl);
            tbuf[tl] = '\0';
            if (term == ':') {
                fe = branch_end(q + 1, &term);
                fl = (int) (fe - (q + 1));
                if (fl >= (int) sizeof(fbuf)) fl = (int) sizeof(fbuf) - 1;
                memcpy(fbuf, q + 1, (size_t) fl);
                fbuf[fl] = '\0';
                ps->p = fe;             /* the enclosing context continues */
            } else {
                fbuf[0] = '\0';
                ps->p = q;
            }
            /* the truth test: a STRING condition is truthy when
             * nonempty; a NUMERIC/BOOL condition passes the single
             * fuzzy Boolean-interpretation threshold
             * (FUZZY_TRUE_THRESHOLD = 0.7 - the ONLY truth-test site;
             * comparisons produce exact 0/1 and are unaffected) */
            if (cond.type == VT_STR)
                ctrue = (cond.str && cond.str[0]);
            else {
                cs_fuzzy_consts();
                ctrue = csn_cmp(&cond.num, &cs_fuzzy_true) >= 0;
            }
            memset(&t, 0, sizeof(t)); csn_zero(&t.num);
            memset(&f, 0, sizeof(f)); csn_zero(&f.num);
            t.good = 1; f.good = 1;     /* empty branches assign 0 */
            r = run_branch(ctrue ? tbuf : fbuf, ctrue ? &t : &f, ps->dry);
            if (r) {
                /* the Val carries the error code (13 = user interrupt) */
                if (ctrue) { val_free(&f); val_free(&cond); return t; }
                val_free(&t); val_free(&cond);
                return f;
            }
            if (ctrue) { val_free(&f); val_free(&cond); return t; }
            val_free(&t); val_free(&cond);
            return f;
        }
    }
    return cond;
}

/* the shared evaluation core: parse one expression and return the
 * TYPED value (a Reference or Range stays intact for the caller).
 * dry = 1 parses WITHOUT running side-effect statements (the
 * syntax-check path - the old unconditional dry = 0 made the
 * "parse-only" check EXECUTE SETs, the user's 2026-11-16 report) */
static int cs_eval_typed(const char *s, Val *out, int dry)
{
    P ps;
    Val v;
    char buf[CS_EDITMAX + 4];
    int i, n = 0, inq = 0;

    /* CalcStar's '\' inline comment (manual II.18): everything from a
     * backslash to the end of the entry is non-evaluative.  The cut
     * happens outside quoted strings so "...\..." text keeps it. */
    for (i = 0; s[i]; i++) {
        char c = s[i];
        if (c == '"') inq = !inq;
        if (c == '\\' && !inq) break;
        if (n < CS_EDITMAX) buf[n++] = c;
    }
    buf[n] = '\0';

    memset(out, 0, sizeof(*out));
    csn_zero(&out->num);
    ps.p = buf;
    ps.depth = 0;
    ps.dry = dry;
    v = parse_condexpr(&ps);
    if (!v.good) {
        int e = v.err;
        val_free(&v);
        val_err(out, e);
        return e ? e : -1;    /* -1 == CalcStar "Error 0" (value-range) */
    }
    {
        const char *p = ps.p;
        while (*p == ' ') p++;
        if (*p) { val_free(&v); val_err(out, 7); return 7; }  /* junk */
    }
    *out = v;
    return 0;
}

int cs_eval_formula(const char *s, Csn *val, char **str)
{
    Val v;
    int e = cs_eval_typed(s, &v, 0);
    if (e) {
        csn_zero(val);
        return e;
    }
    /* a top-level Reference derefs (option 3); a Range is not a
     * storable result */
    if (v.type == VT_REF) {
        int e = val_deref(&v);
        if (e >= 0) { val_free(&v); csn_zero(val); return e; }
    }
    if (v.type == VT_RANGE) { val_free(&v); csn_zero(val); return 6; }
    if (v.type == VT_STR) {
        csn_zero(val);
        if (str) *str = v.str; else free(v.str);
        return 0;
    }
    val_free(&v);
    csn_copy(val, &v.num);
    if (str) *str = NULL;
    return 0;
}

/* parse-only syntax check (user-ext 2026-11): 0 = the text is a
 * valid expression (side-effect statements are detected, NOT run);
 * else the parse error code */
int cs_parse_only(const char *s)
{
    Val v;
    int e = cs_eval_typed(s, &v, 1);        /* DRY: no side effects */
    val_free(&v);
    return e;
}

/* evaluate an expression to a NUMBER for the factorial entries
 * (user-ext 2026-11-13): 0 = ok with the value in *out (References
 * coerce), else the error code and *out zeroed */
int cs_eval_fact_source(const char *s, Csn *out)
{
    Val v;
    int e;
    /* the factorial entry shows ?n? until its source is a real
     * number: empty references stay errors here (the user's decision
     * (b), 2026-11-13) */
    cs_empty_strict = 1;
    e = cs_eval_typed(s, &v, 0);
    if (e) { cs_empty_strict = 0; csn_zero(out); return e; }
    {
        int d = val_deref(&v);
        cs_empty_strict = 0;
        if (d >= 0) { val_free(&v); csn_zero(out); return d; }
    }
    if (v.type != VT_NUM) { val_free(&v); csn_zero(out); return 6; }
    csn_copy(out, &v.num);
    val_free(&v);
    return 0;
}

/* evaluate an expression that designates a RANGE (user-ext 2026-11):
 * the command dialogs use it when their static coordinate text does
 * not parse.  Accepts a Range value or a single Reference (a
 * one-cell range); the range arrives normalized and straight-line
 * checked from parse_cmp. */
/* evaluate a sort-key column answer (user-ext 2026-11): a bare
 * designator word (A..DW, cleanly ended), or a general expression
 * that yields a Number (the 1-based index) or a Reference (its
 * column).  Returns the 1-based index, or -1 with *err set. */
int cs_eval_keycol(const char *s, int *err)
{
    Val v;
    int e, idx;
    const char *p = s;
    /* the bare designator word: 1-2 letters cleanly ended */
    if ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z')) {
        const char *q = p;
        while ((*q >= 'A' && *q <= 'Z') || (*q >= 'a' && *q <= 'z')) q++;
        if (q - p <= 2 && *q == '\0') {
            idx = colidx_word(p, (int) (q - p));
            if (!idx) { *err = 1; return -1; }
            return idx;
        }
    }
    e = cs_eval_typed(s, &v, 0);
    if (e) { *err = e; return -1; }
    if (v.type == VT_NUM) {
        Csn t;
        csn_zero(&t);
        if (!csn_integer_part(&v.num, &t)) { val_free(&v); *err = 0; return -1; }
        idx = (int) csn_to_long_val(&t);
    } else if (v.type == VT_REF) {
        idx = v.ref.col + 1;
    } else {
        val_free(&v);
        *err = 6;
        return -1;
    }
    val_free(&v);
    if (idx < 1 || idx > CS_MAXCOL) { *err = 1; return -1; }
    return idx;
}

int cs_eval_range(const char *s, int *c1, int *r1, int *c2, int *r2)
{
    Val v;
    int e = cs_eval_typed(s, &v, 0);
    if (e) return e;
    if (v.type == VT_REF) {
        *c1 = *c2 = v.ref.col;
        *r1 = *r2 = v.ref.row;
        val_free(&v);
        return 0;
    }
    if (v.type == VT_RANGE) {
        *c1 = v.rng.start.col;
        *r1 = v.rng.start.row;
        *c2 = v.rng.end.col;
        *r2 = v.rng.end.row;
        val_free(&v);
        return 0;
    }
    val_free(&v);
    return 6;                           /* not a reference/range */
}
