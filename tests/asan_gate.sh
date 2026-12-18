#!/bin/sh
# tests/asan_gate.sh - the memory-safety gate (macOS/clang ASAN).
#
# THE WORD-AT-END CLASS (2026-12-18, the Amiga AN_BadFreeAddr hunt):
# the three text scanners (cs_sort_refs, cs_adjust_refs,
# shift_refs_core) copied a string's terminator and stepped past the
# end when the string ended in a non-coordinate word - the copy loop
# then read foreign heap bytes and ran on until a zero stopped it.
# SILENT on the dev machines: fresh macOS heap pages are zero-filled,
# so the byte after the terminator read 0.  FATAL under vbcc:
# AmigaOS malloc hands back uncleared memory, the byte is nonzero,
# the output buffer overruns and the smashed chunk frees as
# AN_BadFreeAddr.
#
# THE INSTRUMENT that catches it: -ftrivial-auto-var-init=pattern -
# every stack local holds deterministic 0xAA garbage, so
# uninitialized-value luck ("the pointer was NULL on the dev build")
# becomes a loud ASAN report.  Run after every batch that touches
# string/pointer machinery:
#
#   sh tests/asan_gate.sh
set -e
WORK=build.asan
rm -rf $WORK && mkdir -p $WORK
for f in src/*.c; do
  case $f in src/io_amiga.c|src/io_vms.c) continue ;; esac
  clang -std=c89 -g -fsanitize=address -fno-omit-frame-pointer \
        -ftrivial-auto-var-init=pattern -Ibuild -Isrc -w \
        -c "$f" -o "$WORK/$(basename $f .c).o" 2>/dev/null
done
clang -fsanitize=address -o $WORK/calcstar $WORK/*.o -lcurses
ASAN_OPTIONS=detect_leaks=0 ./$WORK/calcstar --test > $WORK/out.txt 2>&1
if grep -q "AddressSanitizer" $WORK/out.txt; then
  grep -E "ERROR: AddressSanitizer|SUMMARY" $WORK/out.txt | head -4
  echo "asan gate: FAIL (see $WORK/out.txt)"
  exit 1
fi
echo "asan gate: clean ($(grep -cE '^ok ' $WORK/out.txt) checks)"
