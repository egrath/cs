#!/bin/sh
# tests/ultrix_check.sh - the local ULTRIX gates (run from the project
# root).  The real cursesX.h needs <termio.h> (Ultrix-only), so the
# local verification compiles the app under -DULTRIX against the STUB
# header tests/cursesX.h (built to the real header's shape - see its
# header comment) and then LINKS the whole app against the no-op
# stub library tests/ultrix_stub.c.  The link is the gate the
# 2026-11-22 batch never ran: it proves the app's ULTRIX shims
# (screen.c: ungetch, curs_set, cs_ulx_getch) resolve every symbol -
# the user report 2026-11-30 (undefined ungetch/curs_set) existed
# precisely because "compiles" had been mistaken for "links".
#
# On the real ULTRIX machine the authoritative build remains:
#   make            (the Makefile switches to -lcursesX + -DULTRIX)
set -e
WORK=build.ultrix
CFLAGS="-std=c89 -pedantic -Wall -Wextra -pedantic-errors -DULTRIX"
rm -rf $WORK
mkdir -p $WORK
for f in src/*.c tests/ultrix_stub.c; do
    case $f in
        src/io_vms.c) continue ;;   # the VMS backend: not an ULTRIX file
    esac
    o=$WORK/$(basename $f .c).o
    gcc $CFLAGS -Itests -Isrc -Ibuild -c "$f" -o "$o"
done
gcc -o $WORK/calcstar $WORK/*.o
echo "ultrix check: link OK ($WORK/calcstar)"
