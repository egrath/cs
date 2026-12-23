#!/bin/sh
# tests/ubsan_gate.sh - the UndefinedBehaviorSanitizer gate (macOS/
# clang; the ASan gate's sibling - signed integer overflow and the
# other UB categories ASan does not see).
#
# THE FOUNDING CATCH (the stabilization work order, 2026-12-23): the
# regression suite itself triggered signed integer overflow in
# cs_parse_coord's row accumulator (a 99999999999 row wrapped the
# int BEFORE the digit-count check).  Diagnostics are test
# failures: the gate fails even when the battery prints "All tests
# passed".
set -e
WORK=build.ubsan
rm -rf $WORK && mkdir -p $WORK
for f in src/*.c; do
  case $f in src/io_amiga.c|src/io_vms.c) continue ;; esac
  clang -std=c89 -g -fsanitize=address,undefined \
        -fno-sanitize-recover=undefined -fno-omit-frame-pointer \
        -Ibuild -Isrc -w -c "$f" -o "$WORK/$(basename $f .c).o" 2>/dev/null
done
clang -fsanitize=address,undefined -o $WORK/calcstar $WORK/*.o -lcurses
ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=print_stacktrace=1 \
  ./$WORK/calcstar --test > $WORK/out.txt 2>&1
if grep -qE "AddressSanitizer|runtime error|UndefinedBehaviorSanitizer" $WORK/out.txt; then
  grep -E "runtime error|ERROR:" $WORK/out.txt | head -4
  echo "ubsan gate: FAIL (see $WORK/out.txt)"
  exit 1
fi
echo "ubsan gate: clean ($(grep -cE '^ok ' $WORK/out.txt) checks)"
