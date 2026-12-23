/* val.h - the PRIVATE substrate of the expression module: the Val/P
 * types, the shared argument/value helpers, CsAgg and the FnId enum,
 * and the three function-library dispatchers.  Included by parser.c
 * and the fn_*.c group files ONLY - not installed, not part of the
 * cs_* cross-file API (the modularize split, 2026-12-13). */
#ifndef CS_VAL_H
#define CS_VAL_H

#include "num.h"

/* first-class references and ranges (user-ext 2026-11): lightweight,
 * no dynamic memory - a bare cell identifier evaluates to a VT_REF
 * and VAL() retrieves its value (option-3 semantics: references
 * coerce to values where a value is consumed) */
typedef struct {
    int col;       /* 0-based coordinate */
    int row;
} CsRef;

typedef struct {
    CsRef start;
    CsRef end;
} CsRng;

enum { VT_NUM = 0, VT_STR, VT_BOOL, VT_REF, VT_RANGE };

typedef struct {
    Csn num;
    char  *str;    /* malloc'd when type==VT_STR */
    int    type;   /* VT_* explicit discriminator (user-ext 2026-11) */
    CsRef  ref;    /* VT_REF */
    CsRng  rng;    /* VT_RANGE */
    int    err;
    int    good;
} Val;

typedef struct {
    const char *p;
    int depth;
    int dry;       /* parse-only: side-effect statements are detected
                    * but NOT executed (the factorial-entry syntax
                    * check must not run SETs) */
} P;

typedef struct {
    Csn sum;        /* SUM/AVG */
    Csn ext;        /* MAX/MIN: the extreme seen so far */
    Csn sumsq;      /* SUMSQ/RMS: the running sum of squares */
    Csn mean;       /* VAR family: the running mean (Welford) */
    Csn m2;         /* VAR family: the sum of squared deviations */
    int cnt;
    int started;    /* an extreme was stored */
    /* the function-specific scale state (mutually exclusive by mode;
     * a named union keeps every CsAgg instance small) */
    union {
        int ksc;    /* HYPOT: the power-of-ten scale (10^ksc); the
                     * decimal-point shifts are EXACT in BCD, so tame
                     * inputs keep every digit (the value-division
                     * scaling truncated non-terminating ratios) */
        long pexp;  /* PRODUCT: the banked decimal exponent (a long:
                     * 4000 operands x 999 needs ~22 bits - safe on
                     * 16-bit-int platforms; C89 long >= 32 bits) */
    } u;
} CsAgg;


/* ---- the function-id enum ---- */

/* ---- function arguments --------------------------------------------- */
/* One argument is a general expression (the typed evaluator passes
 * Reference/Range/Number/String/Bool values through; user-ext 2026-11).
 * No separate range-parsing mechanism remains: `coord > coord` builds
 * a Range value in parse_cmp like any other operator. */

typedef enum {
    FN_SUM, FN_CNT, FN_AVG, FN_MAX, FN_MIN,
    FN_SQRT, FN_LOG, FN_LN, FN_ABS, FN_EXP,
    FN_REGR, FN_PROJ, FN_DEPD, FN_SLOPE, FN_UNKNOWN,
    FN_SIN, FN_COS, FN_TAN, FN_ASIN, FN_ACOS, FN_ATAN, FN_PI, FN_E,
    FN_ROW, FN_COL,
    FN_SIGN, FN_MOD, FN_POWER, FN_LOG10, FN_DEGREES, FN_RADIANS,
    FN_DEG, FN_RAD,
    FN_FACT, FN_COMBIN, FN_PERMUT, FN_GCD, FN_LCM, FN_ROUND, FN_TRUNC,
    FN_REF, FN_VAL, FN_COLIDX, FN_MED,
    FN_SGN, FN_NCR, FN_NPR, FN_INTG, FN_FRAC, FN_INVFACT,
    FN_CHR, FN_ORD,
    FN_FNOT, FN_FAND, FN_FOR, FN_FXOR,
    FN_EVEN, FN_ODD,
    FN_HYPOT, FN_ATAN2, FN_CEIL, FN_FLOOR,
    FN_DB, FN_DBM, FN_DBW, FN_LIN, FN_STEP,
    FN_CLAMP, FN_DIST, FN_LERP, FN_UNLERP,
    FN_SUMSQ, FN_RMS, FN_VAR, FN_VARP, FN_STDEV, FN_STDEVP,
    FN_SUMABS, FN_SUMPOS, FN_SUMNEG, FN_MAXABS, FN_MINABS,
    FN_SUMPRODUCT, FN_PRODUCT,
    FN_PCT, FN_QUART,
    FN_CORR, FN_RSQ, FN_INTEG,
    FN_CONV,
    FN_SPLINE, FN_DIFF,
    FN_ROOT,
    FN_ISPRIME,
    FN_RAND, FN_RANDF, FN_SEED
} FnId;

/* the substrate (implemented in parser.c) */
void val_free(Val *v);
void val_err(Val *v, int code);
int  val_deref(Val *v);
void skip_ws(const char **pp);
Val  parse_numarg(P *ps);
Val  parse_condexpr(P *ps);   /* the group blocks parse args with it */
int  csn_integer_part(const Csn *v, Csn *out);
long csn_to_long_val(const Csn *v);
int  cs_pair_parse(P *ps, int with_t, Csn *tout, int *errp,
                   int *c1p, int *r1p, int *d1p, int *e1p,
                   int *swp, int *shp);
int  cs_pair_walk(int c1, int r1, int d1, int e1, int sw, int sh,
                  int holes, int *errp, void *ctx,
                  int (*visit)(void *ctx, const Csn *x, const Csn *y));
void cs_fuzzy_consts(void);
extern Csn cs_fuzzy_zero, cs_fuzzy_one, cs_fuzzy_true;
extern Csn g_bound_x;          /* the ROOT(X,...) trial binding */
extern int g_bound_on;

/* the function libraries (the group files) */
Val cs_fn_math(int f, P *ps);
Val cs_fn_stats(int f, P *ps);
Val cs_fn_eng(int f, P *ps);

#endif
