/* #######################################################################
 * io_vms.c - CalcStar I/O backend: OpenVMS (SMG).
 * purpose:
 *     A curses-less backend implementing the terminal-independent
 *     cs_io_ surface declared in cs.h on DEC's Screen Management
 *     facility (SMG$), the native terminal layer of OpenVMS: one
 *     fullscreen virtual display with cell-diff updates built for
 *     VT terminals on serial lines, a virtual keyboard with decoded
 *     keypad input.  Target: OpenVMS 5.5-2 on VAX, built with DEC C
 *     (Compaq C) 6.4.  The mechanics follow the sister project
 *     TextStar's hardware-verified io_vms.c (the passes of
 *     2026-12-11/12); CalcStar's shape is simpler: ONE virtual
 *     display for the whole screen - no window set, no prompt
 *     overlay, no scroll geometry.
 * notes:
 *     BATCHING.  Rendering happens inside a pasteboard update batch:
 *     SMG$BEGIN_PASTEBOARD_UPDATE defers physical output,
 *     SMG$END_PASTEBOARD_UPDATE releases it.  The batch is opened at
 *     initialization, cs_io_refresh closes and re-opens it, and the
 *     keyboard read runs with batching disabled - the batch is ended
 *     before blocking for input and re-opened afterwards.  The
 *     batch_active flag changes only after successful SMG calls, so
 *     a batch is never ended that was never started.
 *
 *     THE CURSOR.  The backend tracks the cursor position from
 *     cs_io_move (CalcStar's place_cursor positions the PHYSICAL
 *     cursor - the idle position rests on the edit line); the flush
 *     (cs_io_refresh) re-places the display cursor there after the
 *     batch ends.  There is no curs_set equivalent: the hardware
 *     cursor is always visible (the 1982 terminal look - the same
 *     documented behavior as the curses backend's ULTRIX shim).
 *
 *     INPUT.  SMG$READ_KEYSTROKE on the virtual keyboard returns the
 *     terminator code of the key struck (a 16-bit value: the SMG$K_
 *     TRM_* codes for function and editing keys, the character code
 *     for ordinary and control characters).  The DEL key needs no
 *     escape-sequence peeking: SMG decodes the terminal - and VMS's
 *     DELETE is the BACKWARD delete (0x7F, hardware-verified by
 *     TextStar), which passes through untranslated and lands in the
 *     core's backspace case; CS_KEY_DC never fires on this backend
 *     (the ;D E command remains the entry-delete).
 *
 *     Ctrl+Z is SMG's EOF convention: the read returns SMG_EOF_COND
 *     (0x00128402, measured on the target - the message text is not
 *     installed on 5.5) and LATCHES the keyboard in the EOF state,
 *     so every later read fails too; kbd_eof recognizes the
 *     condition, deletes and re-creates the virtual keyboard (the
 *     recovery), and the read paths deliver the literal Ctrl+Z byte.
 *     Any other failed read stays -1.  cs_io_peek_key attempts a
 *     timed read with a zero-second timeout; whether a zero timeout
 *     means "return immediately" on OpenVMS 5.5 is the one
 *     hardware-verify item carried over from TextStar - compile with
 *     VMS_SMG_NO_TIMED_PEEK to revert cs_io_peek_key to the pushback
 *     ring only (the recalc ESC-poll and the input-pending check
 *     then degrade to never seeing type-ahead; the ESC interrupt
 *     itself is a BLOCKING read's ESC - unaffected).
 *
 *     RAW INPUT MODE.  The default VMS terminal driver intercepts
 *     several control characters before any program sees them
 *     (verified on the target by TextStar): Ctrl+C interrupts,
 *     Ctrl+O toggles output suppression, Ctrl+Q/Ctrl+S are the
 *     XON/XOFF flow control, Ctrl+T prints process statistics,
 *     Ctrl+Y interrupts to DCL, and the driver's input filter
 *     mangles Ctrl+X.  CalcStar's keyboard uses ^E/^X/^S/^D/^Z/^Q?
 *     - the menu letters are ordinary characters, but ^Z is the
 *     col-A-next-row scroll (the WordStar key), ^S/^Q the scroll
 *     controls - so initialization sets TT2$M_PASTHRU (the driver
 *     passes the control characters through), clears TT$M_TTSYNC
 *     (the driver's XON/XOFF flow control) and disables the CLI
 *     Ctrl+T/Ctrl+Y interceptors (LIB$DISABLE_CTRL) - the
 *     programmatic equivalent of SET TERMINAL/PASTHRU/NOTTSYNC and
 *     SET NOCONTROL=(T,Y), verified on the target.  Consequences,
 *     both intentional: the terminal-side XON/XOFF output flow
 *     control is gone while CalcStar runs (Ctrl+S and Ctrl+Q are
 *     commands), and Ctrl+Y no longer interrupts to DCL.  The
 *     original characteristics and CLI mask are captured before
 *     SMG initialization touches the terminal and restored after
 *     SMG's teardown, so neither SMG's own changes nor its cleanup
 *     can lose them.  The raw settings are applied AFTER SMG's own
 *     initialization (SMG$CREATE_PASTEBOARD modifies the terminal
 *     characteristics itself) and against the CURRENT state (a
 *     fresh SENSEMODE), so SMG's legitimate changes survive;
 *     only longwords 1 and 2 of the 12-byte characteristics buffer
 *     are modified (longword 0: device class, device type, page
 *     width - preserved byte-for-byte; the first TextStar attempt
 *     modified longwords 0 and 1 and the keys stayed eaten).
 *
 *     BUILD (DEC C 6.4, OpenVMS 5.5-2): DESCRIP.MMS at the tree
 *     root - $ MMS builds [.build_vms]cs.EXE (the default);
 *     TESTS.C compiles with /NOOPTIMIZE there (it is too big for
 *     the optimizer - the first VAX pass's finding, the user's,
 *     2026-12-13: the 4000-line run_tests chokes DEC C 6.4's
 *     optimizer otherwise).  CS.OPT (tree root) carries the
 *     shareable image; [.tools]buildno.com creates the generated
 *     buildno.h on demand.  The manual fallback (no MMS):
 *     A shareable image CANNOT sit in the LINK input list itself:
 *     the linker parses it as an object module there and rejects it
 *     with illegal-record errors - the options file is the only way
 *     (TextStar-verified).  descrip.h, smgdef.h and ssdef.h ship
 *     with DEC C, and smgdef.h carries the SMG$K_TRM_* terminator
 *     codes; smgtrm.h does not exist on this install
 *     (hardware-verified).  The local gate BEFORE the VAX:
 *     tests/vms_check.sh compiles and links this file against the
 *     DEC-shaped stub headers (tests/vms-stubs) + a no-op SMG
 *     library - every symbol but the genuine SMG behavior is proven
 *     before the flight.
 *
 *     HARDWARE-VERIFY CHECKLIST (the first VAX pass):
 *     - the pasteboard/display/keyboard creation, the batch
 *       discipline, the repaint (the grid, the marks, the menus)
 *     - the key table: the arrows/Enter; the Ctrl sweep 0001-0019
 *       (Ctrl+X = 0018) - the raw-mode persistence
 *     - the Ctrl+Z EOF latch + the keyboard recovery
 *     - the peek's zero-second timeout (the item above)
 *     - the teardown: the characteristics restoration MATCH
 *       (chk E) and the CLI mask's return
 *
 *     REFERENCES.  The signatures and semantics follow the OpenVMS
 *     Screen Management documentation, the OpenVMS I/O User's
 *     Reference Manual (the terminal IO$_SENSEMODE/IO$_SETMODE
 *     characteristics buffer), the LIB$ manual, the target's
 *     smgdef.h; io_curses.c is the behavioral reference; the sister
 *     project TextStar's src/io_vms.c is the hardware-verified
 *     master of every mechanism used here.
 * ####################################################################### */

#include "cs.h"
#include <descrip.h>
#include <smgdef.h>
#include <ssdef.h>
#include <iodef.h>
#include <ttdef.h>
#include <tt2def.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

/* The CLI control-character mask bits for the raw-input mode:
 * <libclidef.h> is the official source when the install provides it
 * (define VMS_SMG_USE_LIBCLIDEF to include it); otherwise the values
 * below apply, verified against the OpenVMS RTL Library
 * documentation (the TextStar pattern). The guards defer to any
 * header that does define the constants. */
#ifdef VMS_SMG_USE_LIBCLIDEF
#include <libclidef.h>
#endif
#ifndef LIB$M_CLI_CTRLT
# define LIB$M_CLI_CTRLT   0x00100000UL
#endif
#ifndef LIB$M_CLI_CTRLY
# define LIB$M_CLI_CTRLY   0x02000000UL
#endif

/* SMG's EOF condition (measured on the target by TextStar's passes;
 * the message text is not installed on OpenVMS 5.5, so F$MESSAGE
 * cannot name it - the numeric value is the only handle). The
 * documented convention: "under certain conditions, a Ctrl/Z in the
 * input stream terminates the current read operation as well as the
 * next read operation"; measured on this target it is harsher -
 * EVERY read after it fails with this status until the virtual
 * keyboard is re-created. The exact-value comparison is deliberate:
 * any other SMG failure stays a failed read (-1). */
# define SMG_EOF_COND  0x00128402UL

/* This file ships its own prototypes for the SMG routines: accurate
 * local declarations with the documented argument lists - trailing
 * optional arguments are simply omitted from the call, and a literal
 * 0 argument entry supplies an omitted INTERMEDIATE argument (the
 * callee receives the supplied argument count, so undocumented
 * arguments are not passed). Identifiers, dimensions, coordinates
 * and condition values are unsigned long (32-bit longwords); the
 * keyboard terminator code is unsigned short (word); string
 * arguments take character descriptors. Prefer DEC C's own
 * <smg$routines.h> if the target installation provides it: define
 * VMS_SMG_USE_DEC_HEADERS and this block disappears. */
#ifndef VMS_SMG_USE_DEC_HEADERS
extern int smg$create_pasteboard (unsigned long *,
    struct dsc$descriptor_s *, unsigned long *, unsigned long *);
extern int smg$create_virtual_keyboard (unsigned long *);
extern int smg$create_virtual_display (unsigned long *,
    unsigned long *, unsigned long *);
extern int smg$paste_virtual_display (unsigned long *,
    unsigned long *, unsigned long *, unsigned long *);
extern int smg$delete_virtual_display (unsigned long *);
extern int smg$delete_pasteboard (unsigned long *);
extern int smg$delete_virtual_keyboard (unsigned long *);
extern int smg$put_chars (unsigned long *, struct dsc$descriptor_s *,
    unsigned long *, unsigned long *, unsigned long *,
    unsigned long *, unsigned long *, unsigned long *);
extern int smg$erase_display (unsigned long *);
extern int smg$set_cursor_abs (unsigned long *, unsigned long *,
    unsigned long *);
extern int smg$begin_pasteboard_update (unsigned long *);
extern int smg$end_pasteboard_update (unsigned long *);
extern int smg$read_keystroke (unsigned long *, unsigned short *,
    struct dsc$descriptor_s *, unsigned long *);
#endif

/* The raw-input mode's system services and LIB$ routines: local
 * declarations, the same pattern as the SMG block (the constants
 * come from the official headers above). LIB$DISABLE_CTRL and
 * LIB$ENABLE_CTRL take both arguments by reference (verified against
 * the OpenVMS RTL Library documentation). */
extern int sys$assign (struct dsc$descriptor_s *, unsigned short *,
    unsigned long, unsigned long *);
extern int sys$qiow (unsigned long, unsigned short, unsigned long,
    unsigned short *, void *, void *, void *, unsigned long,
    void *, void *, void *, void *);
extern int sys$dassgn (unsigned short);
extern int lib$disable_ctrl (unsigned long *, unsigned long *);
extern int lib$enable_ctrl (unsigned long *, unsigned long *);

/* the Ctrl+Z byte (the core's ^Z col-A-next-row key) */
#define CS_CTRL_Z 0x1A

/* ============ the SMG objects and the driver state ============ */

static struct dsc$descriptor_s ttdev_d = { 12, DSC$K_DTYPE_T,
    DSC$K_CLASS_S, "SYS$COMMAND:" };    /* the INTERACTIVE terminal
                                           (the length: 12 chars) */
static unsigned long pbid;              /* the pasteboard */
static unsigned long kbid;              /* the virtual keyboard */
static unsigned long dspid;             /* the ONE fullscreen display */
static int pb_ok, kbd_ok, dsp_ok, pasted;
static int batch_active;

static unsigned short tt_chan;          /* the terminal I/O channel */
static int chan_ok, tt_saved_ok, tt_modified, ctrl_disabled;
static unsigned long ctrl_saved;
static char tt_saved[12];               /* the pristine characteristics */

/* the cursor: tracked from cs_io_move, placed at the flush */
static int crow, ccol;

/* the pushback ring (translated codes, LIFO) - the backend's own on
 * every platform; read/peek drain it FIRST and untranslated */
#define IO_RING 32
static int io_ring[IO_RING];
static int io_ring_n = 0;

int CS_COLS = 80, CS_LINES = 24;

static void the_fatal (char *what, unsigned long status);
static unsigned long terminal_save (void);
static unsigned long terminal_raw (void);
static void terminal_restore (void);
static void terminal_release (void);
static void batch_begin (void);
static void batch_end (void);
static int the_key (int k);
static int kbd_eof (unsigned long status);

/* ============ the raw-input driver work (TextStar-verified) ==== */

/* capture the pristine terminal characteristics: assign a channel to
 * SYS$COMMAND (the interactive terminal - the same device the SMG
 * pasteboard defaults to, NOT a possibly-redirected SYS$INPUT) and
 * SENSEMODE the 12-byte characteristics buffer verbatim */
static unsigned long terminal_save (void)
{
    $DESCRIPTOR (ttdev, "SYS$COMMAND:");
    unsigned short iosb[4];
    unsigned long status;

    status = sys$assign (&ttdev, &tt_chan, 0, 0);
    if (!(status & 1)) return status;
    chan_ok = 1;
    iosb[0] = iosb[1] = iosb[2] = iosb[3] = 0;
    status = sys$qiow (0, tt_chan, IO$_SENSEMODE, iosb, 0, 0,
        tt_saved, sizeof (tt_saved), 0, 0, 0, 0);
    if (!(status & 1)) return status;
    if (!(iosb[0] & 1)) return (unsigned long) iosb[0];
    tt_saved_ok = 1;
    return SS$_NORMAL;
}

/* apply the raw-input characteristics to the CURRENT state (a fresh
 * SENSEMODE - SMG's own changes survive): longword 1 clears
 * TT$M_TTSYNC (the XON/XOFF flow control eats Ctrl+S/Ctrl+Q),
 * longword 2 sets TT2$M_PASTHRU (the driver passes the control
 * characters through); longword 0 is preserved byte-for-byte */
static unsigned long terminal_raw (void)
{
    unsigned long current[3], newmode[3];
    unsigned short iosb[4];
    unsigned long status;

    if (!tt_saved_ok || !chan_ok) return SS$_BADPARAM;
    status = sys$qiow (0, tt_chan, IO$_SENSEMODE, iosb, 0, 0,
        current, sizeof (current), 0, 0, 0, 0);
    if (!(status & 1)) return status;
    if (!(iosb[0] & 1)) return (unsigned long) iosb[0];
    memcpy (newmode, current, sizeof (newmode));
    newmode[1] &= ~TT$M_TTSYNC;         /* basic characteristics */
    newmode[2] |= TT2$M_PASTHRU;        /* extended characteristics */
    status = sys$qiow (0, tt_chan, IO$_SETMODE, iosb, 0, 0,
        newmode, sizeof (newmode), 0, 0, 0, 0);
    if (!(status & 1)) return status;
    if (!(iosb[0] & 1)) return (unsigned long) iosb[0];
    tt_modified = 1;
    return SS$_NORMAL;
}

/* restore the pristine characteristics (after SMG's teardown, so
 * SMG's own cleanup cannot overwrite them); best effort */
static void terminal_restore (void)
{
    unsigned short iosb[4];
    unsigned long status;

    if (!tt_modified || !chan_ok || !tt_saved_ok) return;
    iosb[0] = iosb[1] = iosb[2] = iosb[3] = 0;
    status = sys$qiow (0, tt_chan, IO$_SETMODE, iosb, 0, 0,
        tt_saved, sizeof (tt_saved), 0, 0, 0, 0);
    if ((status & 1) && (iosb[0] & 1)) tt_modified = 0;
}

static void terminal_release (void)
{
    if (!chan_ok) return;
    sys$dassgn (tt_chan);
    chan_ok = 0;
}

/* ============ the pasteboard batch ============ */

static void batch_begin (void)
{
    if (batch_active || !pb_ok) return;
    if (!(smg$begin_pasteboard_update (&pbid) & 1)) return;
    batch_active = 1;
}

static void batch_end (void)
{
    if (!batch_active) return;
    if (!(smg$end_pasteboard_update (&pbid) & 1)) return;
    batch_active = 0;
}

/* ============ the key translation ============ */

/* SMG$K_TRM_* -> CS_KEY_*; 0x00-0xFF pass through as characters
 * (the terminator-code range never overlaps them except
 * SMG$K_TRM_DELETE = 0x7F, deliberately the backward delete -
 * TextStar's hardware-verified table) */
static int the_key (int k)
{
    switch (k)
    {
    case SMG$K_TRM_UP:      return CS_KEY_UP;
    case SMG$K_TRM_DOWN:    return CS_KEY_DOWN;
    case SMG$K_TRM_LEFT:    return CS_KEY_LEFT;
    case SMG$K_TRM_RIGHT:   return CS_KEY_RIGHT;
    case SMG$K_TRM_ENTER:   return CS_KEY_ENTER;
    }
    return k;
}

/* the Ctrl+Z EOF latch: recognize the condition, recover the
 * keyboard (delete + re-create - the EOF state dies with it), the
 * read paths then deliver the literal Ctrl+Z byte */
static int kbd_eof (unsigned long status)
{
    if (status != SMG_EOF_COND) return 0;
    if (kbd_ok)
    {
        smg$delete_virtual_keyboard (&kbid);
        kbd_ok = 0;
        kbid = 0;
    }
    if (smg$create_virtual_keyboard (&kbid) & 1) kbd_ok = 1;
    return 1;
}

/* ============ the cs_io_ surface ============ */

static void put_chars(int y, int x, const char *s, int len,
    unsigned long rend);

void cs_io_init(void)
{
    unsigned long rows, cols, status;
    unsigned long mask;

    rows = 0; cols = 0;
    status = terminal_save ();
    if (!(status & 1)) the_fatal ("terminal save (SYS$ASSIGN/IO$_SENSEMODE)", status);
    mask = LIB$M_CLI_CTRLT | LIB$M_CLI_CTRLY;
    status = lib$disable_ctrl (&mask, &ctrl_saved);
    if (!(status & 1)) the_fatal ("lib$disable_ctrl", status);
    ctrl_disabled = 1;
    /* the pasteboard goes to SYS$COMMAND (the interactive terminal)
     * EXPLICITLY: the omitted device argument defaults to SYS$OUTPUT,
     * and a redirected SYS$OUTPUT (a benchmark's DEFINE/USER) handed
     * SMG a non-terminal and the pasteboard creation wedged (the
     * user's VAX benchmark report, 2026-12-13) */
    status = smg$create_pasteboard (&pbid, &ttdev_d, &rows, &cols);
    if (!(status & 1)) the_fatal ("smg$create_pasteboard", status);
    pb_ok = 1;
    CS_COLS = (int) cols;
    CS_LINES = (int) rows;
    status = smg$create_virtual_keyboard (&kbid);
    if (!(status & 1)) the_fatal ("smg$create_virtual_keyboard", status);
    kbd_ok = 1;
    status = terminal_raw ();
    if (!(status & 1)) the_fatal ("terminal raw (IO$_SETMODE)", status);
    /* the ONE fullscreen display at the pasteboard's own size, pasted
     * at 1,1 (SMG counts from 1) */
    status = smg$create_virtual_display (&rows, &cols, &dspid);
    if (!(status & 1)) the_fatal ("smg$create_virtual_display", status);
    dsp_ok = 1;
    {
        unsigned long pr = 1, pc = 1;
        status = smg$paste_virtual_display (&dspid, &pbid, &pr, &pc);
        if (!(status & 1)) the_fatal ("smg$paste_virtual_display", status);
    }
    pasted = 1;
    crow = 0; ccol = 0;
    batch_begin ();
}

void cs_io_done(void)
{
    batch_end ();
    if (dsp_ok) { smg$delete_virtual_display (&dspid); dsp_ok = 0; }
    if (kbd_ok) { smg$delete_virtual_keyboard (&kbid); kbd_ok = 0; }
    if (pb_ok)  { smg$delete_pasteboard (&pbid); pb_ok = 0; }
    terminal_restore ();
    terminal_release ();
    if (ctrl_disabled)
    {
        lib$enable_ctrl (&ctrl_saved, 0);
        ctrl_disabled = 0;
    }
}

void cs_io_move(int y, int x)
{
    crow = y; ccol = x;
}

void cs_io_putc_attr(int y, int x, int ch, int attr)
{
    char one[1];
    one[0] = (char) ch;
    put_chars (y, x, one, 1,
        (attr == CS_ATTR_REVERSE) ? SMG$M_REVERSE : 0);
}

static void put_chars(int y, int x, const char *s, int len,
    unsigned long rend)
{
    static struct dsc$descriptor_s d;
    unsigned long row, col, status;

    if (!dsp_ok || len <= 0) return;
    if (y < 0 || y >= CS_LINES || x < 0 || x >= CS_COLS) return;
    if (len > CS_COLS - x) len = CS_COLS - x;   /* the display edge */
    if (len <= 0) return;
    d.dsc$w_length = (unsigned short) len;
    d.dsc$b_dtype = DSC$K_DTYPE_T;
    d.dsc$b_class = DSC$K_CLASS_S;
    d.dsc$a_pointer = (char *) s;
    row = (unsigned long) (y + 1);
    col = (unsigned long) (x + 1);
    status = smg$put_chars (&dspid, &d, &row, &col, 0, &rend, 0, 0);
    (void) status;
}

void cs_io_puts_attr(int y, int x, const char *s, int n, int attr)
{
    put_chars (y, x, s, n,
        (attr == CS_ATTR_REVERSE) ? SMG$M_REVERSE : 0);
}

void cs_io_puts(int y, int x, const char *s)
{
    int len = 0;
    while (s[len] != '\0') len++;
    put_chars (y, x, s, len, 0);        /* the help pages: no attribute */
}

void cs_io_clr_eol(void)
{
    static char run[128];
    static struct dsc$descriptor_s d;
    unsigned long rend, row, col, status;
    int n, chunk, c0;

    if (!dsp_ok) return;
    c0 = (ccol < 0) ? 0 : ccol;
    n = CS_COLS - c0;
    if (n <= 0) return;
    while (n > 0)
    {
        chunk = (n > (int) sizeof (run)) ? (int) sizeof (run) : n;
        memset (run, ' ', (size_t) chunk);
        d.dsc$w_length = (unsigned short) chunk;
        d.dsc$b_dtype = DSC$K_DTYPE_T;
        d.dsc$b_class = DSC$K_CLASS_S;
        d.dsc$a_pointer = run;
        row = (unsigned long) (crow + 1);
        col = (unsigned long) (c0 + 1);
        rend = 0;
        status = smg$put_chars (&dspid, &d, &row, &col, 0, &rend, 0, 0);
        (void) status;
        c0 += chunk;
        n -= chunk;
    }
    /* clrtoeol does not move the cursor */
}

void cs_io_clear(void)
{
    if (!dsp_ok) return;
    smg$erase_display (&dspid);
}

/* the flush: release the batch (the cell diffs hit the terminal),
 * re-open it, and place the cursor where the core left it */
void cs_io_refresh(void)
{
    unsigned long row, col;
    batch_end ();
    if (dsp_ok)
    {
        row = (unsigned long) (crow < 0 ? 0 : crow) + 1;
        col = (unsigned long) (ccol < 0 ? 0 : ccol) + 1;
        smg$set_cursor_abs (&dspid, &row, &col);
    }
    batch_begin ();
}

void cs_io_nodelay(int on)
{
    (void) on;      /* the peek's timed read IS the non-blocking
                     * mechanism on SMG - the persistent mode has no
                     * driver equivalent (documented no-op) */
}

/* blocking, translated; the ring drains first (untranslated).
 * Reading completes the pending physical output first (the curses
 * contract: reading refreshes) - the batch is ended before the read
 * and re-opened afterwards. */
int cs_io_read_key(void)
{
    unsigned short term;
    unsigned long status;

    if (io_ring_n > 0) return io_ring[--io_ring_n];
    batch_end ();
    term = 0;
    status = smg$read_keystroke (&kbid, &term, 0, 0);
    batch_begin ();
    if (kbd_eof (status)) return CS_CTRL_Z;
    if (!(status & 1)) return -1;
    return the_key ((int) term);
}

/* non-blocking: the next queued key or -1; the ring is served
 * first (consuming), then the timed read with a zero-second
 * timeout (the hardware-verify item: if it blocks, compile with
 * VMS_SMG_NO_TIMED_PEEK) */
int cs_io_peek_key(void)
{
    unsigned short term;
    unsigned long timeout, status;

    if (io_ring_n > 0) return io_ring[--io_ring_n];
#ifndef VMS_SMG_NO_TIMED_PEEK
    if (!kbd_ok) return -1;
    term = 0;
    timeout = 0;
    status = smg$read_keystroke (&kbid, &term, 0, &timeout);
    if (kbd_eof (status)) return CS_CTRL_Z;
    if (!(status & 1)) return -1;       /* the timeout, or a failure */
#ifdef SMG$K_TRM_TIMEOUT
    if (term == SMG$K_TRM_TIMEOUT) return -1;
#endif
    return the_key ((int) term);
#else
    return -1;
#endif
}

/* the last mouse click's cell (never set on this backend) */
void cs_io_last_click(int *row, int *col)
{
    *row = -1;
    *col = -1;
}

/* push a TRANSLATED code back (LIFO); a full ring drops the key
 * (the callers never push more than three) */
void cs_io_unread_key(int k)
{
    if (io_ring_n >= IO_RING) return;
    io_ring[io_ring_n++] = k;
}

/* THE ESC SCAN (the settle-loop / cs_poll_escape primitive; the
 * curses backend's comment carries the full rationale): drain the
 * queue non-blockingly; an ESC anywhere -> consume it and the keys
 * before it, return 1; none -> return 0 with the queue untouched
 * (the typed-ahead promise). */
int cs_io_scan_esc(void)
{
    int buf[64];
    int n = 0, i, found;

    /* the VMS scan needs no term guard beyond the reads' own: the
     * ring ops are pure, and the timed reads are kbd_ok-guarded
     * (the curses/Amiga scans carry the explicit headless guard -
     * their environments differ, see their comments) */
    while (io_ring_n > 0 && n < (int) (sizeof (buf) / sizeof (buf[0])))
        buf[n++] = io_ring[--io_ring_n];
#ifndef VMS_SMG_NO_TIMED_PEEK
    while (kbd_ok && n < (int) (sizeof (buf) / sizeof (buf[0])))
    {
        unsigned short term = 0;
        unsigned long timeout = 0, status;
        status = smg$read_keystroke (&kbid, &term, 0, &timeout);
        if (kbd_eof (status)) { buf[n++] = 0x1A; break; }  /* the ^Z */
        if (!(status & 1)) break;       /* the timeout: the queue ends */
#ifdef SMG$K_TRM_TIMEOUT
        if (term == SMG$K_TRM_TIMEOUT) break;
#endif
        buf[n++] = the_key ((int) term);
    }
#endif
    found = 0;
    for (i = 0; i < n; i++)
        if (buf[i] == 27) { found = 1; break; }
    if (!found)
    {
        for (i = n - 1; i >= 0; i--)
            if (io_ring_n < IO_RING) io_ring[io_ring_n++] = buf[i];
        return 0;
    }
    for (i = n - 1; i > 0; i--)
        if (buf[i] != 27 && io_ring_n < IO_RING)
            io_ring[io_ring_n++] = buf[i];
        else if (buf[i] == 27) break;
    return 1;
}

/* ============ the fatal path ============ */

static void the_fatal (char *what, unsigned long status)
{
    /* no curses to paint with: the message to stderr (the terminal
     * may be mid-SMG - after the teardown the DCL prompt shows it),
     * then the condition value as the exit status */
    cs_io_done ();
    fprintf (stderr, "CalcStar: %s failed, SMG status = %08X\n",
        what, (unsigned int) status);
    exit ((int) status);
}
