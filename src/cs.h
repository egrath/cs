/* cs.h - CalcStar (MicroPro 1981) clone - shared definitions */
#ifndef CS_H
#define CS_H

#include <stdio.h>
#include "num.h"

/* the curses inclusion (single point - the per-file <curses.h>
 * includes are gone).  ULTRIX: its cursesX.h declares almost nothing
 * (initscr/newwin/subwin/newpad, longname/erasechar/killchar,
 * wgetch/newterm - plus the stdscr and mv MACROS), so everything
 * beyond that is declared here, each guarded by #ifndef <name> so a
 * cursesX.h macro never collides.  PITFALLS of cursesX.h, do not
 * trip later: it does "#define bool char", "#define reg register",
 * and defines TRUE/FALSE/ERR/OK - no identifier of ours may be named
 * bool, reg, TRUE, FALSE, OK or ERR.  It does NOT define KEY_RESIZE
 * (the guards handle it; a mid-session resize is just not
 * auto-detected on ULTRIX). */
/* ============== THE I/O BACKEND SURFACE (io_curses.c) ============== */
/* The ONE file that knows curses exists is io_curses.c (a sibling
 * io_vms.c will implement the same surface on SMG for OpenVMS - the
 * TextStar pattern).  The core NEVER includes curses.h and never
 * sees a WINDOW, a chtype, an A_* attribute or a KEY_* code: the
 * attributes and key codes below are OURS, the backend translates. */

extern int CS_COLS, CS_LINES;   /* the backend keeps them current */

#define CS_ATTR_NORMAL  0
#define CS_ATTR_REVERSE 1

/* our key codes (0x101+ never collides with ASCII; the backend
 * translates curses' KEY_* into these - the core's #ifdef KEY_*
 * guards are gone) */
#define CS_KEY_DOWN      0x101
#define CS_KEY_UP        0x102
#define CS_KEY_LEFT      0x103
#define CS_KEY_RIGHT     0x104
#define CS_KEY_ENTER     0x105
#define CS_KEY_BACKSPACE 0x106
#define CS_KEY_DC        0x107
#define CS_KEY_RESIZE    0x108
#define CS_KEY_CLICK     0x109   /* the Amiga's mouse click (a left
                                 * button down); the click's CELL
                                 * coordinates ride cs_io_last_click */

void cs_io_init(void);          /* terminal in, modes, cursor style */
void cs_io_done(void);          /* endwin */
void cs_io_move(int y, int x);
void cs_io_putc_attr(int y, int x, int ch, int attr);   /* clipped */
void cs_io_puts_attr(int y, int x, const char *s, int n, int attr);
void cs_io_puts(int y, int x, const char *s);
void cs_io_clr_eol(void);       /* at the cursor */
void cs_io_clear(void);         /* the whole screen (the help pages) */
void cs_io_refresh(void);
void cs_io_nodelay(int on);     /* the persistent input mode */
int  cs_io_read_key(void);      /* blocking, translated */
int  cs_io_peek_key(void);      /* non-blocking; -1 = none */
int  cs_io_scan_esc(void);      /* 1 = an ESC was queued anywhere
                                 * (consumed, with the keys before
                                 * it); 0 = none, the queue untouched */
void cs_io_unread_key(int k);   /* push a TRANSLATED code back (LIFO) */
void cs_io_last_click(int *row, int *col);   /* the CS_KEY_CLICK cell */


#define CS_MAXROW 255          /* rows 1..255 */
#define CS_MAXCOL 127          /* cols A..DW  */
#define CS_DEF_W 10
#define CS_MIN_W 3
#define CS_MAX_W 63
#define CS_DEF_P 2
#define CS_MAX_P 24   /* visible decimals; engineering extension (manual: 12) */
#define CS_EDITMAX 120
#define CS_PATHMAX 256         /* file-name/path buffers (user request
                                * 2026-11-22: absolute paths did not fit
                                * the old 40-byte dialogs) */
#define CS_VERSION "1.5"       /* the startup message's version string */
#define CS_BUDGET 4000         /* emulated entry pool for ';?' (4000
                                * on the 386 target, flagged deviation:
                                * the sparse store makes it affordable) */

typedef enum { CE_EMPTY = 0, CE_ALLOC = 1, CE_TEXT = 2, CE_NUM = 3 } CellType;

typedef struct {
    CellType type;
    unsigned char col, row;  /* the cell's own coordinate (the sparse
                              * store: frees and the sort need it) */
    unsigned char volatf;    /* the entry calls RAND/RANDF/SEED
                              * (flagged at commit): the cell RETAINS
                              * its value once set - the whole-sheet
                              * passes skip it; ;R E and RECALC(cell)
                              * redraw it explicitly */
    unsigned short ref;      /* the slot's own 1-based pool ref: the
                              * chunk ownership is BY FIELD, not by
                              * pointer arithmetic (ISO C makes
                              * relational pointer math across
                              * separately allocated chunks undefined) */
    char just;      /* 'L','R','C' justification; 'W' = repeating */
    char *rep;      /* repeat pattern when just=='W' */
    char *cont;     /* contents as typed (plain text, or formula) */
    Csn val;        /* cached numeric value (BCD decimal, no FP)  */
    int iserr;      /* 1 => cell shows ?n? */
    char *strres;   /* string result of a formula, or NULL */
    int formf;      /* form mode set (for ;A Auto) */
    int prec;       /* per-entry precision override, -1 = none */
    int factf;      /* factorial entry: content "5!"/"A5!" displays
                     * FACT(value) and recomputes on ;R (2026-11-13) */
    int notation;   /* display notation (flagged ext 2026-11): 0=auto,
                     * 1=scientific (too narrow: "!n!"), 2=decimal
                     * (too narrow: head kept, trailing '*') */
} Cell;

#define EDIT_IDLE 0
#define EDIT_EDITING 1
#define EDIT_COMMITTED 2

/* ---- the sparse cell store (2026-11-14, the DOS branch) --------
 * The dense 255x127 matrix is replaced by a chunked pool plus a
 * per-row sorted index; memory follows populated cells only.  The
 * lookup/allocation distinction is EXPLICIT: get never allocates,
 * alloc reuses an existing cell first.  A returned NULL on get means
 * "absent" and behaves like an empty cell for the caller. */
Cell  *cs_getcell(int col, int rw);      /* NULL = absent/invalid     */
Cell  *cs_alloc_cell(int col, int rw);   /* allocate if necessary;
                                          * NULL = budget/pool full   */
void   cs_free_cell_at(int col, int rw); /* release + owned resources */
void   cs_release_if_empty(int col, int rw); /* drop a purposeless slot */
int    cs_relink_cell(int fc, int fr, int tc, int tr); /* reserve-first */
void   dep_check_range(int iscol, int a1, int a2, char *list, int lm);
void   cs_copy_block(int c1, int r1, int c2, int r2, int d1, int e1,
                     int dw, int dh, int rep, int nfill, int rel);
                                        /* the copy core (also pinned) */
void   cs_fill_block(int c1, int r1, int c2, int r2, int d1, int e1,
                     int d2, int e2, int rel);
                                        /* the chained fill (also pinned) */
                                        /* the ;D dependency scan (also
                                         * pinned: the scan must
                                         * terminate) */
                                        /* move a slot between coords
                                         * (insert/delete shifts); an
                                         * occupied target is freed */
Cell  *cs_next_cell(int *col, int *rw);  /* the ordered scan: the first
                                          * populated cell at or after
                                          * (*col,*rw) (row-major)    */
extern int  colw[CS_MAXCOL];
extern int  colp[CS_MAXCOL];

extern int  curCol, curRow;     /* cursor (0-based) */
extern int  winCol, winRow;     /* window origin (0-based) */
extern int  dirTB;              /* 0 = L-R, 1 = T-B */
extern int  extended;           /* 1 = 15-row window (menu hidden) */
extern int  lockCols, lockRows; /* locked (titled) rows/cols counts */
extern int  showForm;           /* ^B data toggle: show formulas instead of values */
extern char fname[CS_PATHMAX];  /* current file name (no extension) */
extern char cs_cmdfile[CS_PATHMAX]; /* .CSD name given on the command line */
void   cs_stay_visible(void);   /* re-anchor window around the cursor */
void   cs_move_cursor(int dc, int dr);     /* exported cursor step */
int    cs_term_size_check(char *msg, int msgn);
int    cs_del_side_parse(const char *s, int want, int *col, int *row);
                                       /* one side of a delete-range
                                        * answer (exported for the
                                        * --test overflow pins) */
                                       /* 1 = the terminal is at least
                                        * 80x24; 0 = too small with the
                                        * message composed */
void   cs_delete_rows(int r1, int r2);   /* shift cells+refs+formats */
void   cs_delete_columns(int c1, int c2);
void   cs_clear_range(int c1, int r1, int c2, int r2);  /* ;D F clear */
int    cs_prompt_coord(const char *pr, const char *dflt, char *out,
                       int maxlen, int setmode);  /* @-aware coord prompt */
int    cs_prompt_range(const char *pr, const char *dflt, char *out,
                       int maxlen);   /* leading '>' keeps the prefill */

extern int  entriesUsed;
extern int  orderTB;            /* ;O recalculation order */
extern int  cs_headless;        /* 1 = --test mode: no curses screen */
extern int  g_reg_ok;
extern Csn   g_reg_slope, g_reg_icept, g_reg_meany;   /* BCD values */

/* entry engine state */
extern char g_edit[CS_EDITMAX];
extern int  g_editlen;
extern int  g_editstate;        /* EDIT_* */
extern int  g_entry_num;        /* pending entry is numeric */
extern int  g_entryrow, g_entrycol; /* 'current' location of pending entry */

/* cells.c */

char  *cs_strdup(const char *s);
int    cs_name_to_col(const char *s);
void   cs_col_name(int col, char *buf);
void   cs_coord_str(char *buf, int bufn, int col, int row);
int    cs_parse_coord(const char *s, int *col, int *row);
int    cs_parse_range(const char *s, int *c1, int *r1, int *c2, int *r2);
int    cs_coord_text(const char *s, int *c1, int *r1, int *c2, int *r2);
char  *cs_sort_refs(const char *s, int c1, int r1, int c2, int r2,
                    const int *perm);
void   cs_range_norm(int *c1, int *r1, int *c2, int *r2);
int    cs_set_text(Cell *c, const char *cont, char just);
int    cs_set_num(Cell *c, const char *cont, const Csn *val, int iserr, const char *strres);
int    cs_entry_volatile(const char *s);
void   cs_free_cell(Cell *c);
void   cs_clear_all(void);
int    cs_scan_refs(const char *s, void (*cb)(int col, int row, void *), void *ctx);
char  *cs_adjust_refs(const char *s, int dc, int dr);
char  *cs_shift_refs(const char *s, int iscol, int at, int insert);
char  *cs_shift_refs_n(const char *s, int iscol, int at, int delta);
/* side-effect functions + iteration (user-extended 2026-11, flagged) */
#define KW_ABORT 13   /* internal "user interrupt" code */
int    cs_recalc_entry(int col, int rw);   /* returns eval error code */
extern int cs_empty_strict;  /* 1 = empty refs are errors (the factorial prefix) */
extern int cs_eval_ctx_on;     /* the evaluation context: a stored
                                * formula's cell (ROW()/COL()) */
extern int cs_eval_ctx_col, cs_eval_ctx_row;
void   cs_recalc_all(void);
void   cs_run_recalc_passes(int always_one); /* side-effect driver */
void   cs_volatile_draw_set(int on); /* the explicit re-roll bracket */
void   cs_mark_sheet_change(void);  /* eval.c: a stored value changed */
extern int cs_recalc_requested;     /* RECALC() seen during evaluation */
int    cs_recalc_limit_hit(void);   /* 1 = the last driver run overran */
void   cs_recalc_limit_reset(void); /* clear before a new driver context */
extern int cs_recalc_last_passes;   /* passes of the last driver run */

/* error-cell queue (filled by the last Recalculate, in recalc order):
 * main.c replays the sticky "Error ... hit space [coord]" messages one
 * after another, confirmed with Space */
struct CsErrRec { int col, row, code; };
extern struct CsErrRec *cs_errlist;   /* the dynamic queue */
extern int cs_nerrlist;
void   errq_reset(void);               /* fresh queue */
void   errq_reset(void);           /* fresh queue */
void   cs_sticky_err(int code, const char *expr, int col, int rw);
void   cs_start_msg(const char *text);  /* the startup banner */
void   cs_msg_str(const char *s);       /* an unbounded string result */
void   cs_last_msg(char *out, int outn); /* the last message's text (tests) */
void   cs_msg_repaint(void);      /* re-paint the last message after a
                                   * full repaint wiped the row */
int    cs_start_msg_active(void);
void   cs_start_msg_clear(void);
void   cs_set_errpend(int on);             /* main.c: sticky-message walker */

void   cs_reg_reset(void);   /* zero the REGR() state */
int    cs_commit_entry(int col, int rw, const char *entry);
/* the --test battery and the example generators (tests.c) */
void   cs_run_tests(void);
void   cs_bf_build(const char *prog, const char *inp);
void   cs_fractal_build(void);
void   cs_fmt_num(const Csn *v, int width, int prec, int iserr, int notation,
                  char *buf, int bufn);
void   cs_csv_num(const Csn *v, char *buf, int bufn);   /* CSV: 17 sig digits */
int    cs_ensure_room(void);
void   cs_recount_entries(void);
void   cs_fname_disp(const char *name, char *out, int outn);
int    cs_is_inputf(const Cell *c);
int    cs_is_factf(const Cell *c);  /* a factorial entry: "5!"/"A5!" */

/* parser.c  (returns 0 on success; nonzero = CalcStar evaluation error
   code; -1 = CalcStar "Error 0" value-range error such as ?n?) */
int    cs_eval_formula(const char *s, Csn *val, char **str);
int    cs_eval_range(const char *s, int *c1, int *r1, int *c2, int *r2);
int    cs_eval_keycol(const char *s, int *err);
int    cs_parse_only(const char *s);   /* dry syntax check (no side effects) */
void   cs_fuzzy_reset(void);           /* restore the cold-start fuzzy state (the --test initialization-order tests; production never calls it) */
int    cs_eval_fact_source(const char *s, Csn *out);
void   cs_sort_range(int c1, int r1, int c2, int r2, int keycol, int desc);

/* screen.c */
void   cs_compute_layout(void);
int    cs_scrw(void);          /* drawing width: full terminal (COLS) */
int    cs_cell_x(int col);
int    cs_win_rows(void);
void   cs_draw(void);
/* the dirty-flag engine (phase 3, 2026-11-16): mutators mark, the
 * paint flush (cs_paint) clears.  cs_draw = touch all + paint; the
 * main loop's deferred flush paints what was marked. */
#define CS_D_MENU    0x01u   /* the command menu rows (+ memwarn) */
#define CS_D_HEADER  0x02u   /* the column/row header line */
#define CS_D_GRID    0x04u   /* the data window rows */
#define CS_D_STATUS  0x08u   /* cursor/type/contents/edit/message rows */
#define CS_D_CURSOR  0x10u   /* the marked cell(s) only (phase 5
                                 refines this to a fine-grained paint;
                                 for now it repaints the grid rows) */
void   cs_touch(int what);
void   cs_touch_all(void);
void   cs_paint(void);
/* mark the touch set for a cursor move: a scroll changes the header
 * line and re-maps every grid row, a pure in-window move repaints only
 * the marked cell(s) and the status lines */
void   cs_touch_move(int owinCol, int owinRow);
void   cs_draw_prompt_text(const char *txt, const char *dots);
void   cs_msg_plain(const char *fmt, ...);
int    cs_poll_escape(void);   /* screen.c: non-blocking ESC poll */
int    cs_input_pending(void); /* screen.c: 1 = a key is queued (batch paints) */
int    cs_getch_nodelay(void); /* screen.c: the queued key, or ERR */
void   cs_kb_nodelay_set(int on);  /* screen.c: wanted input mode */
void   cs_msg(const char *fmt, ...);
int    cs_get_key(void);
int    cs_was_resize(int ch);           /* KEY_RESIZE -> full repaint */
int    cs_prompt_char(const char *prompt);
int    cs_prompt_yn(const char *prompt);
int    cs_prompt_str(const char *prompt, const char *dflt, char *out, int maxlen);
void   cs_prompt_hide(void);
int    cs_del_scan(void);     /* consume the DEL key's ESC [ 3 ~; 1 =
                                DEL seen (ULTRIX terminfo lacks kdch1) */

/* command.c */
void   cs_command_menu(void);
void   cs_lock_cmd(void);
/* movement/scroll: the scroll rules are shared with the --test
 * pins (tests.c) and the cell-type toggle with the ^ key + pins */
void   cs_scroll_h(void);
void   cs_scroll_v(void);
void   cs_toggle_celltype(void);
void   cs_click_nav(int srow, int scol);   /* the Amiga mouse click */
void   cs_lock_changed(int oldRows, int oldCols); /* the lock-change
                        window bookkeeping (save/restore + visibility) */
void   cs_goto_cmd(void);

/* fileio.c */
int    cs_save(const char *name, int c1, int r1, int c2, int r2, const char *pw);
int    cs_load(const char *name, int c0, int r0, int merge);
/* the CSV path (user spec 2026-11-17): a .csv extension (any case) in
 * the save/load dialogs takes the CSV route - plain 7-bit ASCII
 * (RFC 4180): numerics as 17 significant digits (cs_csv_num, the
 * IEEE-754 precision, truncated per the engine identity, trailing
 * zeros trimmed, plain decimal in [1e-4, 1e17) and scientific
 * outside), text as typed with doubled quotes and quoted commas,
 * embedded CR/LF flattened to a space on BOTH sides (flagged: the
 * round trip stays consistent, tools that preserve the break do not),
 * empty cells as empty fields with the used-range extents (the
 * trailing empty fields/rows trimmed).  Import: a UTF-8 BOM skipped,
 * bytes > 127 dropped, a field is numeric only when the WHOLE field
 * parses as a pure numeric literal ("123 pages" stays text; the RFC's
 * quotes are delimiters, not type markers), text commits with NO
 * formula evaluation, no recalculation; two-pass like the CSD loader
 * (an over-tall/wide file refuses with READ ERROR, an over-budget
 * count with MEMORY IS TOO LOW, the sheet untouched).  ;L replaces,
 * ;M overlays, both anchor at the requested corner. */
int    cs_save_csv(const char *name, int c1, int r1, int c2, int r2);
int    cs_load_csv(const char *name, int c0, int r0, int merge);
int    cs_csv_ext(const char *name);          /* the .csv test (any case) */
int    cs_save_dialog(void);
int    cs_load_dialog(int merge);
int    cs_file_password(const char *name, char *pw, int max);
int    cs_prompt_hidden(const char *pr, char *out, int max);

/* print.c */
void   cs_print_cmd(void);

#endif /* CS_H */
