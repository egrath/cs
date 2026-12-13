# #####################################################################
# DESCRIP.MMS - the OpenVMS build (MMS) for CalcStar.
#
# Builds [.build_vms]cs.EXE from the fifteen sources (the fourteen
# core sources plus the SMG backend in [.src]; the --test battery
# rides in TESTS).
#
# Invocations:
#     $ MMS                             build the spreadsheet
#     $ MMS CLEAN                       delete the objects and the
#                                       executables (keeps the
#                                       [.build_vms] directory)
#
# Notes:
#     - CC/OPTIMIZE is the qualifier set verified on the target
#       (DEC C 6.4, OpenVMS 5.5-2 on VAX) - EXCEPT TESTS.C, which
#       is too big for the optimizer (the first VAX pass: the
#       compile chokes on the 4000-line run_tests) and compiles
#       with /NOOPTIMIZE (the user's finding, 2026-12-13).
#     - The link needs CS.OPT (beside this file): a shareable
#       image cannot sit in LINK's input list - the options file
#       is the only way to bind SMGSHR (TextStar-verified).
#     - The object list appears TWICE by design: once in the
#       dependency macro, once written out in the link action.
#       The LINK command carries its own DCL continuations, and a
#       macro's expansion cannot be trusted to preserve them.
#     - Every object depends on cs.h; the parser family also on
#       val.h (the expression module's private substrate); cs.obj
#       also on buildno.h (the banner's build number - GENERATED
#       on demand: the rule calls [.tools]buildno.com when the
#       header is missing).  A header change rebuilds exactly what
#       it touches; the manual recipe's blind spot - stale objects
#       linking as a "working chimera" - cannot happen through MMS.
#     - The manual recipe (no MMS available) lives in the header
#       comment of [.src]io_vms.c; cs.opt travels with it.
#     - Off-hardware, the backend and the core are gated by
#       tests/vms_check.sh on the development machine; the runtime
#       truth is the hardware pass.
# #####################################################################

CCFLAGS = /OPTIMIZE

OBJS = [.build_vms]cs.OBJ, [.build_vms]io_vms.OBJ, -
       [.build_vms]screen.OBJ, [.build_vms]command.OBJ, -
       [.build_vms]eval.OBJ, [.build_vms]fileio.OBJ, -
       [.build_vms]print.OBJ, [.build_vms]help.OBJ, -
       [.build_vms]cells.OBJ, [.build_vms]parser.OBJ, -
       [.build_vms]fn_math.OBJ, [.build_vms]fn_stats.OBJ, -
       [.build_vms]fn_eng.OBJ, [.build_vms]num.OBJ, -
       [.build_vms]tests.OBJ

# The default target: plain "$ MMS" builds the spreadsheet.

[.build_vms]cs.EXE : $(OBJS), cs.OPT
 LINK/EXE=[.build_vms]cs.EXE -
     [.build_vms]cs.OBJ, [.build_vms]io_vms.OBJ, -
     [.build_vms]screen.OBJ, [.build_vms]command.OBJ, -
     [.build_vms]eval.OBJ, [.build_vms]fileio.OBJ, -
     [.build_vms]print.OBJ, [.build_vms]help.OBJ, -
     [.build_vms]cells.OBJ, [.build_vms]parser.OBJ, -
     [.build_vms]fn_math.OBJ, [.build_vms]fn_stats.OBJ, -
     [.build_vms]fn_eng.OBJ, [.build_vms]num.OBJ, -
     [.build_vms]tests.OBJ, -
     cs.OPT/OPTIONS

# The build directory, created on demand (the guarded action is
# idempotent - a second MMS run skips it).

build_vms.DIR :
 IF F$SEARCH("build_vms.dir") .EQS. "" THEN CREATE/DIRECTORY [.build_vms]

# The generated banner header (the build number): created on demand
# by the shipped command procedure - a real file, so MMS's timestamp
# logic skips the rule while it exists.

[.src]buildno.h :
 @[.tools]buildno.com

# The objects: explicit per-object rules (no suffix magic), the
# link's proven order.  Each depends on cs.h; the parser family
# also on val.h; cs.obj also on the generated buildno.h.  TESTS
# compiles with /NOOPTIMIZE (the optimizer cannot take the
# 4000-line run_tests - the user's VAX finding, 2026-12-13).

[.build_vms]cs.OBJ : [.src]cs.C, [.src]cs.h, [.src]buildno.h, -
	build_vms.DIR
 CC$(CCFLAGS)/OBJECT=$(MMS$TARGET) $(MMS$SOURCE)

[.build_vms]io_vms.OBJ : [.src]io_vms.C, [.src]cs.h, build_vms.DIR
 CC$(CCFLAGS)/OBJECT=$(MMS$TARGET) $(MMS$SOURCE)

[.build_vms]screen.OBJ : [.src]screen.C, [.src]cs.h, build_vms.DIR
 CC$(CCFLAGS)/OBJECT=$(MMS$TARGET) $(MMS$SOURCE)

[.build_vms]command.OBJ : [.src]command.C, [.src]cs.h, build_vms.DIR
 CC$(CCFLAGS)/OBJECT=$(MMS$TARGET) $(MMS$SOURCE)

[.build_vms]eval.OBJ : [.src]eval.C, [.src]cs.h, build_vms.DIR
 CC$(CCFLAGS)/OBJECT=$(MMS$TARGET) $(MMS$SOURCE)

[.build_vms]fileio.OBJ : [.src]fileio.C, [.src]cs.h, build_vms.DIR
 CC$(CCFLAGS)/OBJECT=$(MMS$TARGET) $(MMS$SOURCE)

[.build_vms]print.OBJ : [.src]print.C, [.src]cs.h, build_vms.DIR
 CC$(CCFLAGS)/OBJECT=$(MMS$TARGET) $(MMS$SOURCE)

[.build_vms]help.OBJ : [.src]help.C, [.src]cs.h, build_vms.DIR
 CC$(CCFLAGS)/OBJECT=$(MMS$TARGET) $(MMS$SOURCE)

[.build_vms]cells.OBJ : [.src]cells.C, [.src]cs.h, build_vms.DIR
 CC$(CCFLAGS)/OBJECT=$(MMS$TARGET) $(MMS$SOURCE)

[.build_vms]parser.OBJ : [.src]parser.C, [.src]cs.h, [.src]val.h, -
	build_vms.DIR
 CC$(CCFLAGS)/OBJECT=$(MMS$TARGET) $(MMS$SOURCE)

[.build_vms]fn_math.OBJ : [.src]fn_math.C, [.src]cs.h, [.src]val.h, -
	build_vms.DIR
 CC$(CCFLAGS)/OBJECT=$(MMS$TARGET) $(MMS$SOURCE)

[.build_vms]fn_stats.OBJ : [.src]fn_stats.C, [.src]cs.h, [.src]val.h, -
	build_vms.DIR
 CC$(CCFLAGS)/OBJECT=$(MMS$TARGET) $(MMS$SOURCE)

[.build_vms]fn_eng.OBJ : [.src]fn_eng.C, [.src]cs.h, [.src]val.h, -
	build_vms.DIR
 CC$(CCFLAGS)/OBJECT=$(MMS$TARGET) $(MMS$SOURCE)

[.build_vms]num.OBJ : [.src]num.C, [.src]num.h, build_vms.DIR
 CC$(CCFLAGS)/OBJECT=$(MMS$TARGET) $(MMS$SOURCE)

[.build_vms]tests.OBJ : [.src]tests.C, [.src]cs.h, build_vms.DIR
 CC$(CCFLAGS)/NOOPTIMIZE/OBJECT=$(MMS$TARGET) $(MMS$SOURCE)

# CLEAN: the objects and the executables go, the directory stays
# (the guarded deletes work on an empty or missing directory).

CLEAN :
 IF F$SEARCH("[.build_vms]*.OBJ") .NES. "" THEN DELETE/LOG [.build_vms]*.OBJ;*
 IF F$SEARCH("[.build_vms]*.EXE") .NES. "" THEN DELETE/LOG [.build_vms]*.EXE;*
