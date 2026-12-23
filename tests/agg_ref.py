#!/usr/bin/env python3
"""agg_ref.py - the independent high-precision verifier for the
aggregation functions (the final corrective batch's permanent dev
tool; dev-only, no CalcStar runtime dependency).

Generates boundary and systematic cases for PRODUCT (the banked
exponent), PCT/QUART (the overflow-resistant interpolation) and the
HYPOT/GCD/LCM boundaries, computes the expected values with Decimal
(60 digits) or exact integer arithmetic, and prints the expected
canon strings the regression pins assert.  Reproducible: no random
input - the case tables are the specification.
"""
from decimal import Decimal, getcontext
getcontext().prec = 60

def canon(x):
    """CalcStar's canon: [sign]d.dddddddddddddE[+|-]e with
    value = 0.d1d2... * 10^E - 14 significant digits, truncated,
    the exponent = the normalized 0.d form's exponent."""
    if x == 0:
        return "0"
    sign = "-" if x < 0 else "+"
    x = abs(x)
    # normalize to 0.d1d2... * 10^E
    E = x.adjusted() + 1
    d = x.scaleb(-E)
    digits = "".join(str(dg) for dg in d.as_tuple().digits)[:14]
    digits = (digits + "00000000000000")[:14]
    return "%s%s.%sE%s%d" % (sign, digits[0], digits[1:],
                             "+" if E >= 0 else "-", abs(E))

def product(factors):
    p = Decimal(1)
    for f in factors:
        p *= f
    return p

def hypot(vals):
    return sum(v * v for v in vals).sqrt()

print("PRODUCT (the banked exponent; canon expected values):")
cases = [
    ("PRODUCT(0.1E-999)", [Decimal("0.1E-999")]),
    ("PRODUCT(-0.1E-999)", [Decimal("-0.1E-999")]),
    ("PRODUCT(0.9E-999)", [Decimal("0.9E-999")]),
    ("PRODUCT(0.1E-999,1E998)", [Decimal("0.1E-999"), Decimal(10)**998]),
    ("PRODUCT(0.9E-999,1E998)", [Decimal("0.9E-999"), Decimal(10)**998]),
    ("PRODUCT(0.1E-999,1E998,100)", [Decimal("0.1E-999"), Decimal(10)**998, Decimal(100)]),
    ("PRODUCT(1E-600,1E-600,1E600)", [Decimal(1).scaleb(-600), Decimal(1).scaleb(-600), Decimal(1).scaleb(600)]),
    ("PRODUCT(1E600,1E600,1E-600)", [Decimal(1).scaleb(600), Decimal(1).scaleb(600), Decimal(1).scaleb(-600)]),
    ("PRODUCT(40 x 1E998 + 40 x 1E-998)", [Decimal(1).scaleb(998)] * 40 + [Decimal(1).scaleb(-998)] * 40),
]
for name, f in cases:
    print("  %-36s -> %s" % (name, canon(product(f))))

print("PCT/QUART (the overflow-resistant interpolation; canon):")
pairs = [
    ("-9E998,9E998", Decimal("-9E998"), Decimal("9E998")),
    ("9E998,-9E998", Decimal("9E998"), Decimal("-9E998")),
    ("-3,7", Decimal(-3), Decimal(7)),
]
for name, a, b in pairs:
    for f, tag in [(Decimal("0.5"), "0.5"), (Decimal("0.25"), "0.25"),
                   (Decimal("0.75"), "0.75"), (Decimal(0), "0"),
                   (Decimal(1), "1")]:
        r = (1 - f) * a + f * b
        print("  PCT/QUART(%-14s f=%-4s) -> %s" % (name, tag, canon(r)))

print("HYPOT (the scaled sum of squares; canon):")
for name, vals in [
    ("HYPOT(3E-999,4E-999)", [Decimal(3).scaleb(-999), Decimal(4).scaleb(-999)]),
    ("HYPOT(3,4,12)", [Decimal(3), Decimal(4), Decimal(12)]),
    ("HYPOT(1E500,1)", [Decimal(1).scaleb(500), Decimal(1)]),
]:
    print("  %-24s -> %s" % (name, canon(hypot(vals))))

print("GCD/LCM (exact integers):")
import math
print("  GCD(999999999999,3)    -> %d" % math.gcd(999999999999, 3))
print("  LCM(4,6,8)             -> %d" % math.lcm(4, 6, 8))
print("  LCM(100000,10001,1)    -> %d" % math.lcm(100000, 10001, 1))

# ===== the automatic comparison against the ACTUAL evaluator =====
# the systematic matrix (the final percentile batch): exponents
# -999/-998/+998 x negative x positive mantissas x the fractions,
# both PCT(a,b,f) and QUART(a,b,4f).  The expected values are
# Decimal-exact; the results below the smallest representable BCD
# magnitude (0.1*10^-999) are excluded from the representable set
# and asserted against the engine honest underflow convention (0).
# The harness is generated C (dev-only, built by this script):
# cs_eval_formula + csn_canon compared against the expected canon
# strings.
import subprocess, sys, os, tempfile

def interp(a, b, f):
    return (1 - f) * a + f * b

cases = []            # (expr, expected_canon)
excluded = 0          # the genuine underflow count
for e in (-999, -998, 998):
    for i in range(1, 10):
        for j in range(1, 10):
            a = -(Decimal(i) / 10).scaleb(e)
            b = (Decimal(j) / 10).scaleb(e)
            for f in (Decimal("0.25"), Decimal("0.5"), Decimal("0.75")):
                r = interp(a, b, f)
                # a = -(i/10)*10^e: the expression uses the 0.d form
                # (-0.i*10^e) - the i*10^(e-1) spelling for e=-999
                # would be iE-1000, at the parser's own boundary
                expr = "PCT(-0.%dE%d,0.%dE%d,%s)" % (i, e, j, e, f)
                q = f * 4
                qexpr = "QUART(-0.%dE%d,0.%dE%d,%d)" % (i, e, j, e,
                                                        int(q))
                if abs(r) < Decimal("0.1").scaleb(-999):
                    # the genuine underflow: the engine's ESTABLISHED
                    # convention is the honest 0 - asserted too
                    excluded = excluded + 2
                    cases.append((expr, "0"))
                    cases.append((qexpr, "0"))
                    continue
                cases.append((expr, canon(r)))
                cases.append((qexpr, canon(r)))

print("the systematic matrix: %d representable comparisons, "
      "%d excluded (the genuine underflow -> 0)" %
      (len(cases), excluded))

lines = []
lines.append("#include <stdio.h>")
lines.append("#include <string.h>")
lines.append("#include \"cs.h\"")
lines.append("static struct { const char *expr; const char *want; } T[] = {")
for expr, want in cases:
    ee = expr.replace('"', "")
    lines.append('    { "' + ee + '", "' + want + '" },')
lines.append("};")
lines.append("int main(void)")
lines.append("{")
lines.append("    int i, fails = 0;")
lines.append("    for (i = 0; i < (int) (sizeof(T) / sizeof(T[0])); i++) {")
lines.append("        Csn v;")
lines.append("        char *s = NULL;")
lines.append("        char got[48];")
lines.append("        int e = cs_eval_formula(T[i].expr, &v, &s);")
lines.append("        if (s) free(s);")
lines.append("        if (e != 0) { printf(\"FAIL %s -> Error %d\\n\", T[i].expr, e); fails++; continue; }")
lines.append("        csn_canon(&v, got, (int) sizeof(got));")
lines.append("        if (strcmp(got, T[i].want)) {")
lines.append("            printf(\"FAIL %s -> %s want %s\\n\", T[i].expr, got, T[i].want);")
lines.append("            fails++;")
lines.append("        }")
lines.append("    }")
lines.append('    printf("%d comparisons, %d failed\\n", (int) (sizeof(T) / sizeof(T[0])), fails);')
lines.append("    return fails ? 1 : 0;")
lines.append("}")
work = tempfile.mkdtemp(prefix="aggref.")
hc = os.path.join(work, "harness.c")
open(hc, "w").write("\n".join(lines))
objs = []
for f in ["num", "cells", "parser", "fn_math", "fn_stats", "fn_eng",
          "eval", "screen", "command", "fileio", "print", "help",
          "io_curses"]:
    o = os.path.join(work, f + ".o")
    r = subprocess.run(["clang", "-std=c89", "-g", "-Ibuild", "-Isrc",
                        "-w", "-c", "src/" + f + ".c", "-o", o],
                       capture_output=True)
    if r.returncode:
        print("harness compile failed:", f)
        sys.exit(1)
    objs.append(o)
r = subprocess.run(["clang", "-std=c89", "-g", "-Ibuild", "-Isrc", "-w",
                    "-o", os.path.join(work, "harness"), hc] +
                   objs + ["/tmp/dl/emptystub.c", "-lcurses"],
                   capture_output=True)
if r.returncode:
    print("harness link failed:", r.stderr.decode()[:400])
    sys.exit(1)
r = subprocess.run([os.path.join(work, "harness")], capture_output=True,
                   text=True)
print(r.stdout.strip())
if r.returncode or "0 failed" not in r.stdout:
    print("agg_ref: the engine DISAGREES with the reference")
    sys.exit(1)
print("agg_ref: the engine matches the independent reference")
