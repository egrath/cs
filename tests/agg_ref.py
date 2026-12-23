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
