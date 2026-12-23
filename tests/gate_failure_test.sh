#!/bin/sh
# tests/gate_failure_test.sh - the sanitizer gates' OWN failure-mode
# verification (the final percentile batch, 2026-12-23): each gate
# must produce BOTH a nonzero exit and a visible, actionable
# diagnostic under controlled failure conditions.  Fixtures are
# isolated in a scratch directory (a stub source tree + a temporary
# clang wrapper driven by the GATEFIX env var); no deliberate
# defects ever touch committed production sources.
#
# Conditions: (2) missing compiler, (3) compile failure, (4) link
# failure, (5) regression failure, (6) sanitizer diagnostic with a
# nonzero exit, (7) sanitizer diagnostic with a zero exit.
# Condition 1 (success) and 8 (the clean checkout) are the ordinary
# gate runs.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
SCRATCH=$(mktemp -d /tmp/gatefail.XXXXXX)
fails=0

# the stub source tree
mkdir -p $SCRATCH/src $SCRATCH/build
cp $HERE/../src/cs.h $SCRATCH/src/ 2>/dev/null || cp src/cs.h $SCRATCH/src/
echo 'int main(void) { return 0; }' > $SCRATCH/src/stub.c
echo 557 > $SCRATCH/build.count

# the wrapper template: scans the arguments for the -c/-o modes (the
# real clang's flags are never $1) and dispatches on $GATEFIX
cat > $SCRATCH/wrappertpl.sh <<'WEOF'
#!/bin/sh
ismode=0
out=
for a in "$@"; do
  case $a in
    -c) ismode=1 ;;
    -o) ismode=2 ;;
    *) if test $ismode -eq 2; then out=$a; fi ;;
  esac
done
case ${GATEFIX:-} in
  compilefail)
    if test $ismode -eq 1; then
        echo "stub.c:1:1: error: intentional fixture failure" >&2
        exit 1
    fi
    exit 0 ;;
  linkfail)
    if test $ismode -eq 2; then
        echo "ld: intentional fixture failure" >&2
        exit 1
    fi
    exit 0 ;;
  binfail)
    if test $ismode -ne 2; then exit 0; fi
    printf '#!/bin/sh\necho FAIL intentional\nexit 1\n' > "$out"
    chmod +x "$out"
    exit 0 ;;
  binDiag)
    if test $ismode -ne 2; then exit 0; fi
    printf '#!/bin/sh\necho ERROR: AddressSanitizer: intentional fixture\nexit 1\n' > "$out"
    chmod +x "$out"
    exit 0 ;;
  binDiag0)
    if test $ismode -ne 2; then exit 0; fi
    printf '#!/bin/sh\necho src/stub.c:1:1: runtime error: intentional fixture\nexit 0\n' > "$out"
    chmod +x "$out"
    exit 0 ;;
  *)
    exec real-clang-not-present ;;
esac
WEOF

check() {
    name=$1; mode=$2; gate=$3; want=$4
    cp $HERE/$gate $SCRATCH/
    sed "s/@MODE@/$mode/" $HERE/gate_wrappertpl.sh > $SCRATCH/clang
    chmod +x $SCRATCH/clang
    ( cd $SCRATCH && PATH=$SCRATCH:$PATH sh $gate ) > $SCRATCH/out.txt 2>&1
    rc=$?
    if test $rc -eq 0; then
        echo "FAIL $name: exit 0 (wanted nonzero)"; fails=`expr $fails + 1`
    elif ! grep -q "$want" $SCRATCH/out.txt; then
        echo "FAIL $name: no visible '$want' diagnostic"; fails=`expr $fails + 1`
    else
        echo "ok   $name (exit $rc, diagnostic visible)"
    fi
}

check "asan missing compiler"   ""          asan_gate.sh "compilation FAILED"
check "asan compile failure"    compilefail asan_gate.sh "compilation FAILED for src/stub.c"
check "asan link failure"       linkfail    asan_gate.sh "the LINK failed"
check "asan regression failure" binfail     asan_gate.sh "the regression run FAILED"
check "asan diag nonzero"       binDiag     asan_gate.sh "sanitizer diagnostics"
check "asan diag zero"          binDiag0    asan_gate.sh "FAIL (see"
check "ubsan missing compiler"  ""          ubsan_gate.sh "compilation FAILED"
check "ubsan compile failure"   compilefail ubsan_gate.sh "compilation FAILED for src/stub.c"
check "ubsan link failure"      linkfail    ubsan_gate.sh "the LINK failed"
check "ubsan regression failure" binfail    ubsan_gate.sh "the regression run FAILED"
check "ubsan diag nonzero"      binDiag     ubsan_gate.sh "sanitizer diagnostics"
check "ubsan diag zero"         binDiag0    ubsan_gate.sh "FAIL (see"

rm -rf $SCRATCH
if test $fails -eq 0; then
    echo "gate failure test: all conditions verified"
    exit 0
fi
echo "gate failure test: $fails condition(s) failed"
exit 1
