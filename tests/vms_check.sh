#!/bin/sh
# tests/vms_check.sh - the local OpenVMS gate for src/io_vms.c (run
# from the project root).  The real DEC headers (descrip.h, smgdef.h,
# ssdef.h, ...) exist only on the VAX, so the local gate compiles
# io_vms.c under -DVMS against the DEC-shaped stub headers
# (tests/vms-stubs - TextStar's verified set) and then LINKS the
# whole app with io_vms.o INSTEAD of io_curses.o plus the no-op SMG
# library (tests/vms-stubs/smgstub.c) - the exact shape of the VAX
# link, proving every cs_io_ symbol resolves before the flight.
# The genuine SMG behavior is the maintainer's hardware pass.
set -e
WORK=build.vmscheck
CFLAGS="-O2 -std=c89 -Wall -Wextra -Werror -Itests/vms-stubs"
VFLAGS="-Wno-dollar-in-identifier-extension"
rm -rf $WORK
mkdir -p $WORK
for f in src/*.c; do
    case $f in
        src/io_curses.c) continue ;;      # the VMS build: no curses
        src/io_vms.c)    continue ;;      # compiled separately below
    esac
    o=$WORK/$(basename $f .c).o
    cc -c $CFLAGS -Isrc -Ibuild "$f" -o "$o"
done
cc -c $CFLAGS $VFLAGS -Wno-strict-prototypes -Itests/vms-stubs \
    -Isrc -Ibuild src/io_vms.c -o $WORK/io_vms.o
cc $VFLAGS -o $WORK/calcstar.exe $WORK/*.o tests/vms-stubs/smgstub.c
echo "vms check: link OK ($WORK/calcstar.exe)"
