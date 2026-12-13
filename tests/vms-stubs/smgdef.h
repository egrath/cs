/* smgdef.h - DEC-shaped STUB for the macOS syntax gate of
 * src/io_vms.c (make vmscheck). The real header lives on the target
 * (SYS$LIBRARY / SYS$INCLUDE). CONFIRMED ON HARDWARE (DEC C 6.4,
 * OpenVMS 5.5, 2026-12-11): smgdef.h exists and also carries the
 * SMG$K_TRM_* terminator codes - there is no smgtrm.h on that
 * install. The MEASURED values below (vmsprobe's trm_report,
 * 2026-12-12) are the target's real ones for every constant the
 * dump covered, so the local gate checks the_key()'s true
 * semantics; the unmeasured names keep gate-only placeholders,
 * parked outside the measured range. Gate use only: compilation
 * type/signature checking, no behavior. */
#ifndef STUB_SMGDEF_H
#define STUB_SMGDEF_H

/* Video rendition bits (symbolic names per DEC - the values must
 * match the target's, the backend only ORs them). */
#define SMG$M_BOLD		0x0001
#define SMG$M_REVERSE		0x0002
#define SMG$M_UNDERLINE		0x0004
#define SMG$M_BLINK		0x0008

/* Terminator codes. The MEASURED values (trm_report on the target,
 * 2026-12-12) honor the terminator-code contract: nothing overlaps
 * 0x00-0xFF except SMG$K_TRM_DELETE (0x7F - deliberately the VT
 * backward delete, mapped to TS_KEY_BACKSPACE). The unmeasured
 * keypad/PF names keep distinct placeholders at 0x0200+ - nothing
 * in the backend or the probe switches on them (the_key passes
 * them through; the > 0xFF contract holds). */
#define SMG$K_TRM_UP		0x0112
#define SMG$K_TRM_DOWN		0x0113
#define SMG$K_TRM_LEFT		0x0114
#define SMG$K_TRM_RIGHT		0x0115
#define SMG$K_TRM_PF1		0x0100
#define SMG$K_TRM_E1		0x0137
#define SMG$K_TRM_E2		0x0138
#define SMG$K_TRM_E3		0x0139
#define SMG$K_TRM_E4		0x013a
#define SMG$K_TRM_E5		0x013b
#define SMG$K_TRM_E6		0x013c
#define SMG$K_TRM_ENTER		0x010e
#define SMG$K_TRM_DELETE	0x007f
#define SMG$K_TRM_KP5		0x0109
#define SMG$K_TRM_TIMEOUT	0x01fd
#define SMG$K_TRM_UNKNOWN	0x01ff
/* Unmeasured (placeholders, outside the measured range): */
#define SMG$K_TRM_PF2		0x0200
#define SMG$K_TRM_PF3		0x0201
#define SMG$K_TRM_PF4		0x0202
#define SMG$K_TRM_KP0		0x0203
#define SMG$K_TRM_KP1		0x0204
#define SMG$K_TRM_KP2		0x0205
#define SMG$K_TRM_KP3		0x0206
#define SMG$K_TRM_KP4		0x0207
#define SMG$K_TRM_KP6		0x0208
#define SMG$K_TRM_KP7		0x0209
#define SMG$K_TRM_KP8		0x020a
#define SMG$K_TRM_KP9		0x020b
#define SMG$K_TRM_COMMA		0x020c
#define SMG$K_TRM_MINUS		0x020d
#define SMG$K_TRM_PERIOD	0x020e

#endif /* STUB_SMGDEF_H */
