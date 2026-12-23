#!/bin/sh
# tests/gate_wrappertpl.sh - the sanitizer gates' failure-mode fixture
# wrapper (the @MODE@ placeholder is substituted by
# tests/gate_failure_test.sh).  Modes: compilefail / linkfail /
# binfail / binDiag / binDiag0; the empty mode execs a missing
# command (the missing-compiler condition).
has_c=0
has_o=0
out=
for a in "$@"; do
  case $a in
    -c) has_c=1 ;;
    -o) has_o=1 ;;
    *) if test $has_o -eq 1 && test -z "$out"; then out=$a; fi ;;
  esac
done
# a COMPILE carries -c (with -o for the object); a LINK carries -o
# without -c
if test $has_o -eq 1 && test $has_c -eq 0; then ismode=2; else ismode=$has_c; fi
case "@MODE@" in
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
