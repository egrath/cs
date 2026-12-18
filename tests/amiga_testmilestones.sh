#!/bin/sh
# tests/amiga_testmilestones.sh - build the Amiga cross binary with
# the --test MILESTONE checkpoints enabled (tests.c compiles with
# -DCS_TEST_MILESTONES): run this binary ON THE VAX/AMIGA and the
# last "M:" line printed before the alert names the failing op.
# (The normal build stays milestone-free.)  Local gate only: the
# cross compile must be clean; the runtime truth is the hardware.
set -e
WORK=build.amigatest
rm -rf $WORK
mkdir -p $WORK
VBCC=/Users/egon/opt/vbcc
VC=$VBCC/bin/vc
NDKINC=$VBCC/NDK_3.9/Include/include_h
CFLAGS="+aos68k -I$NDKINC -I. -DAMIGA -DCS_TEST_MILESTONES -DCS_TEST_SKIP_SLOW -DCS_AMIGA_TRACE -DCS_REPAINT_EVERY=8 -O4 -speed -cpu=68020"
LFLAGS="+aos68k"
VBCC=$VBCC PATH=$VBCC/bin:$PATH $VC $CFLAGS -c src/io_amiga.c -o $WORK/io_amiga.o
VBCC=$VBCC PATH=$VBCC/bin:$PATH $VC +aos68k -I. -DAMIGA -DCS_TEST_MILESTONES -DCS_TEST_SKIP_SLOW -DCS_AMIGA_TRACE -DCS_REPAINT_EVERY=8 -O0 -c src/tests.c -o $WORK/tests.o
for f in cs screen command eval fileio print help cells parser fn_math fn_stats fn_eng num; do
    VBCC=$VBCC PATH=$VBCC/bin:$PATH $VC $CFLAGS -c src/$f.c -o $WORK/$f.o
done
VBCC=$VBCC PATH=$VBCC/bin:$PATH $VC $LFLAGS -o $WORK/cs $WORK/*.o
echo "milestone build OK ($WORK/cs) - copy to the Amiga, run it,"
echo "and read the last M: line before the alert"
