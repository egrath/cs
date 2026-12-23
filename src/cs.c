/* main.c - CalcStar main loop: curses setup, WordStar-style keys,
   entry engine (@-references, " toggle, ESC cancel, trailing ? calc),
   and a --test self-test mode for the evaluator */
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "buildno.h"
#include "cs.h"

static int paint_pending;   /* a repaint was deferred (input queued) */
static void redraw(void)
{
    /* batch repaints while keys are queued: a fast paste otherwise
     * overflows the tty buffer and DROPS bytes (the app cannot keep up
     * with a full-screen redraw per key).  The loop's top paints as
     * soon as the queue drains, so the idle screen stays fresh.
     * Phase 3: mark everything, paint only on drain - the loop's
     * flush paints what was marked. */
    cs_touch_all();
    if (cs_input_pending()) { paint_pending = 1; return; }
    paint_pending = 0;
    cs_paint();
}

/* phase 4: mark targeted components and paint now unless keys are
 * queued (the drain paints what was marked).  Used by the paths whose
 * internal ordering matters: a direct cs_msg() (the sticky error, the
 * ?-calculator answer) must land AFTER the component paint, exactly
 * like the old redraw()-then-message sequence. */
static void touch_flush(int what)
{
    cs_touch(what);
    if (cs_input_pending()) { paint_pending = 1; return; }
    cs_paint();
}

/* one cursor step, scroll-aware: a scroll re-maps the header and every
 * grid row, a pure in-window step repaints the marked cell(s) and the
 * status lines only */
static void move_cursor(int dc, int dr);

static void step_cursor(int dc, int dr)
{
    int oc = winCol, orow = winRow;
    move_cursor(dc, dr);
    cs_touch_move(oc, orow);
}

/* ---------------- movement with window scrolling -------------------- */
/* Window scrolling reverse-engineered from real CalcStar (CP/M) with
 * user-run experiments (fall 2026, recorded in .opencode/opencode.txt):
 *   - left of the window:  minimal re-anchor, cursor flush left
 *     (winCol = curCol; also drops an oversized column from view)
 *   - right of the window: winCol = max(lockCols, curCol-3), then advance
 *     one column at a time until the cursor column fully fits (stop at
 *     the first fitting position; columns are drawn only when they fit
 *     entirely, see screen.c)
 *   - vertical, BOTH directions: winRow = max(lockRows, curRow - S/2)
 *     with S = scrollable rows (win rows minus locked rows); the cursor
 *     lands mid-window (6th of 10 rows; 4th scrollable row under a
 *     3-row lock), clamped at the sheet/lock top.
 *   - BOTTOM PIN (user rule, 2026-11-29): whenever the window would
 *     reach past the sheet's last row, row 255 is pinned as the LAST
 *     visible row - no matter how the cursor arrived (walks, Goto/TAB,
 *     @ all funnel through scroll_v).  The cursor slides from
 *     mid-window down to the bottom line as it approaches the end
 *     (mirroring the sheet-top clamp); the past-the-end filler lines
 *     (blank, no row gutter) become unreachable.
 * Emergent slide amounts: +5 down, -6 up, +3 right, -1 left.
 * Goto reuses these rules and only scrolls when the target is off-window. */
void cs_scroll_h(void)
{
    int nc;
    /* the 1981 manual (extended What, "analogous" rules): the locked
     * edge anchors the window - "it is as if the array starts in the
     * second column", and the screen scrolls BEFORE the cursor
     * reaches the locked column.  A cursor inside the locked columns
     * therefore requires the home anchor: the arrow walk gets there
     * by the left-clamp alone, but a JUMP (Goto/TAB/@) into the
     * titles used to leave the window scrolled away, detaching the
     * cursor marks from the cell (user report 2026-11-29). */
    if (curCol < lockCols) {
        if (winCol > lockCols) winCol = lockCols;
        return;
    }
    if (curCol < winCol) { winCol = curCol; return; }
    if (cs_cell_x(curCol) + colw[curCol] <= cs_scrw()) return;
    nc = curCol - 3;
    if (nc < lockCols) nc = lockCols;      /* covers nc < 0 too */
    winCol = nc;
    while (cs_cell_x(curCol) + colw[curCol] > cs_scrw() && winCol < curCol)
        winCol++;
}

void cs_scroll_v(void)
{
    int s, off, eff, n;
    /* the row analog (the 1981 manual: "the only way to move the
     * cursor into row 1 is from row 2; otherwise, the screen will
     * scroll up before reaching the row with the column headings") */
    if (curRow < lockRows) {
        if (winRow > lockRows) winRow = lockRows;
        return;
    }
    s = cs_win_rows() - lockRows;
    if (s < 1) s = 1;
    off = s / 2;
    eff = winRow >= lockRows ? winRow : lockRows;
    if (curRow < eff || curRow - eff >= s) {
        n = curRow - off;
        if (n < lockRows) n = lockRows;
        /* THE BOTTOM PIN (user rule, 2026-11-29): when the window
         * would reach past the sheet's last row, 255 is pinned as
         * the LAST visible row - no matter how the cursor got there
         * (walks, Goto/TAB, @ all funnel through here).  The cursor
         * slides from mid-window down to the bottom line as it
         * approaches the end, mirroring the sheet-top clamp; the
         * past-the-end filler lines (blank, no row gutter) become
         * unreachable.  The degenerate lock (bigger than the
         * window) keeps the lock-wins behavior. */
        if (n + s > CS_MAXROW) {
            n = CS_MAXROW - s;
            if (n < lockRows) n = lockRows;
        }
        winRow = n;
    }
}

/* dc/dr: -1,0,1; clamps to array bounds and lock edges */
static void move_cursor(int dc, int dr)
{
    int nc = curCol, nr = curRow;
    if (dc < 0 && curCol > 0) nc--;
    if (dc > 0 && curCol < CS_MAXCOL - 1) nc++;
    if (dr < 0 && curRow > 0) nr--;
    if (dr > 0 && curRow < CS_MAXROW - 1) nr++;
    curCol = nc; curRow = nr;
    cs_scroll_h();
    cs_scroll_v();
}

/* exported cursor step for the coordinate prompts' arrow handling
 * (screen.c): same clamp/window semantics as the edit-line keys */
void cs_move_cursor(int dc, int dr)
{
    move_cursor(dc, dr);
    cs_stay_visible();
}

/* exported so command.c (goto, row-count toggle) can re-anchor the
 * window with the real-CalcStar rules after cursor/count changes */
void cs_stay_visible(void)
{
    cs_scroll_h();
    cs_scroll_v();
}

/* ---------------------------- entry engine -------------------------- */
static int errpend;      /* error message displayed; hit space to continue */

static int numeric_start_ch(int ch)
{
    return (ch >= '0' && ch <= '9') || ch == '+' || ch == '-' ||
           ch == '(' || ch == '.';
}

static void edit_clear(void)
{
    g_edit[0] = '\0';
    g_editlen = 0;
    g_editstate = EDIT_IDLE;
}

/* start a numeric entry whose content is a bare coordinate reference
 * ("manual: the @ key inserts the cell the cursor is on"); the entry
 * stays editable so "+A1+A2" sequences work */
static void entry_begin_ref(void)
{
    char ref[10];
    cs_coord_str(ref, (int) sizeof(ref), curCol, curRow);
    g_entryrow = curRow;
    g_entrycol = curCol;
    g_entry_num = 1;
    g_editstate = EDIT_EDITING;
    strcpy(g_edit, ref);
    g_editlen = (int) strlen(ref);
    cs_touch(CS_D_CURSOR | CS_D_STATUS);
}

static void entry_begin(int ch)
{
    g_entry_num = numeric_start_ch(ch);
    g_entryrow = curRow;
    g_entrycol = curCol;
    g_editstate = EDIT_EDITING;
    g_edit[0] = (char) ch;
    g_edit[1] = '\0';
    g_editlen = 1;
    cs_touch(CS_D_CURSOR | CS_D_STATUS);
}

static void entry_append(int ch)
{
    if (g_editlen < CS_EDITMAX - 1) {
        g_edit[g_editlen++] = (char) ch;
        g_edit[g_editlen] = '\0';
    }
    cs_touch(CS_D_CURSOR | CS_D_STATUS);
}

/* finish a cell reference entered with '@': uses the cursor position
 * at the moment of resolution (the user may have moved the cursor in
 * "@" mode), e.g. moving to E3 and pressing <CR> or an operator
 * inserts "E3" */
static int at_resolve(void)
{
    char ref[10];
    cs_coord_str(ref, (int) sizeof(ref), curCol, curRow);
    if (g_editlen + (int) strlen(ref) >= CS_EDITMAX - 2)
        return 0;
    strcpy(g_edit + g_editlen, ref);
    g_editlen += (int) strlen(ref);
    return 1;
}

/* exported sticky-message state for command.c (recalculation error
 * replay sets the pending flag after a recalculation) */
static int errq_i;        /* next error-cell queue index */

void cs_set_errpend(int on)
{
    errpend = on;
    errq_i = 0;
}

/* evaluate the pending (not yet committed) edit-line text with the
 * Evaluate Function: the answer paints on the status bar as
 * "=         10.000000000000000000000000" ('=' plus a %24s right-aligned
 * field of the CS_MAX_P-decimal fixed form) and the edit field clears.
 * Manual 4.1 pinned 12 decimals; the visible precision is user-extended
 * to 24 (CS_MAX_P) to match the cells.  No floating point anywhere. */
static void eval_pending(void)
{
    char saved[CS_EDITMAX + 1];
    Csn val;
    char *str = NULL;
    char num[64];
    int err;
    if (g_editlen == 0) return;
    g_edit[g_editlen] = '\0';
    strcpy(saved, g_edit);
    err = cs_eval_formula(saved, &val, &str);
    edit_clear();               /* "the edit: field is cleared" */
    touch_flush(CS_D_CURSOR | CS_D_STATUS);
    if (err) {
        cs_set_errpend(1);      /* single message, no queue */
        cs_sticky_err(err, saved, g_entrycol, g_entryrow);
        return;
    }
    if (str) {
        cs_msg_str(str);
        free(str);
        return;
    }
    csn_fmt_fixed(&val, CS_MAX_P, num, (int) sizeof(num));
    cs_msg_plain("=%24s", num);   /* the answer paints non-inverse */
}

/* commit pending entry; the cursor STAYS in the entry cell, matching
 * CalcStar ("<RETURN> moves the cursor right only if no data has just
 * been typed"); recalculation is manual via ;R.  If the user moved the
 * cursor while entering (@-references), RETURN puts the cell cursor
 * back on the entry cell. */
static void entry_commit(void)
{
    int row = g_entryrow, col = g_entrycol;
    Cell *c;
    char saved[CS_EDITMAX + 1];
    int ec;
    if (g_editlen == 0) { edit_clear(); touch_flush(CS_D_CURSOR | CS_D_STATUS); return; }
    g_edit[g_editlen] = '\0';
    strcpy(saved, g_edit);
    cs_recalc_limit_reset();          /* fresh overrun state per commit */
    ec = cs_commit_entry(col, row, g_edit);   /* eval error code, 0 = none */
    c = cs_getcell(col, row);
    edit_clear();
    curCol = col;               /* commit lands on the entry cell */
    curRow = row;
    cs_nerrlist = 0;            /* commit errors are a one-message set */
    errq_i = 0;
    if (c && c->type == CE_NUM && c->iserr) {
        errpend = 1;
        /* cells first ... (the sticky message must land after the
         * paint, exactly like the old redraw-then-message order) */
        touch_flush(CS_D_GRID | CS_D_STATUS | CS_D_MENU);
        cs_sticky_err(ec, saved, col, row);   /* "... hit space [cell]" */
        if (cs_recalc_limit_hit())
            cs_msg("Recalculation limit reached");
        return;
    }
    touch_flush(CS_D_GRID | CS_D_STATUS | CS_D_MENU);
    if (cs_recalc_limit_hit())
        /* an iterated entry that overran: the message must survive the
         * repaint above (flagged) */
        cs_msg("Recalculation limit reached");
}

/* manual 6.4/14.2: caret toggles the interpretation of a cell between
 * text and numeric; `cont` stays exactly as typed, so the toggle is
 * reversible (numeric "1/4" shows as 1/4 text; text "1/4" shows 0.25) */
void cs_toggle_celltype(void)
{
    Cell *c = cs_getcell(curCol, curRow);
    if (!c) return;
    if (c->type == CE_NUM) {
        c->type = CE_TEXT;
        c->just = 'L';
        csn_zero(&c->val);
        c->iserr = 0;
        if (c->strres) { free(c->strres); c->strres = NULL; }
    } else if (c->type == CE_TEXT && c->cont) {
        Csn val;
        char *str = NULL;
        int err = cs_eval_formula(c->cont, &val, &str);
        if (str) { free(str); str = NULL; }
        c->type = CE_NUM;
        csn_copy(&c->val, &val);
        c->iserr = err ? 1 : 0;
        c->just = 'R';           /* numerics are always right justified */
    }
    cs_touch(CS_D_GRID | CS_D_STATUS);
}

void run_session(void)
{
    int running = 1;
    edit_clear();
    redraw();
    /* the startup banner first: a CLI load then happens on top of it
     * (a successful load keeps the banner via the frame hook; a load
     * ERROR message is the more important text, so the banner stands
     * down) */
    {
        char bm[96];
        sprintf(bm, "CalcStar %s, release under the terms of the MPL-2.0"
                    " license (build %d)", CS_VERSION, CS_BUILDNO);
        cs_start_msg(bm);
    }
    /* load the file given on the command line, if any - a .csv
     * extension takes the CSV path (user spec 2026-11-17) */
    if (cs_cmdfile[0]) {
        if (cs_csv_ext(cs_cmdfile)
            ? cs_load_csv(cs_cmdfile, 0, 0, 0)
            : cs_load(cs_cmdfile, 0, 0, 0))
            redraw();            /* repaint the loaded sheet */
        else
            cs_start_msg_clear();    /* the load error message wins */
    }
    while (running) {
        int ch;
        if (paint_pending) {
            /* queued keys still waiting: process them WITHOUT the
             * expensive repaint; paint only when the queue drains.
             * Phase 3: the flush paints what the mutators marked. */
            ch = cs_getch_nodelay();
            if (ch < 0) {
                paint_pending = 0;
                cs_paint();
                continue;
            }
        } else
            ch = cs_io_read_key();
        if (cs_was_resize(ch)) continue;   /* terminal resized */
        if (cs_start_msg_active()) {
            /* the first keystroke clears the banner; that key then
             * acts normally */
            cs_start_msg_clear();
            redraw();
        }
        if (errpend) {
            /* the error message is cleared by ANY key; Space confirms:
             * while the ';R' error-cell queue has more entries, Space
             * replays the NEXT one ("one after another"); any other key
             * drops out and processes normally */
            if (ch == ' ' && errq_i + 1 < cs_nerrlist) {
                errq_i++;
                cs_prompt_hide();
                redraw();
                cs_sticky_err(cs_errlist[errq_i].code,
                              cs_getcell(cs_errlist[errq_i].col,
                                      cs_errlist[errq_i].row)->cont,
                              cs_errlist[errq_i].col,
                              cs_errlist[errq_i].row);
                continue;
            }
            errpend = 0;
            cs_prompt_hide();
            redraw();
            if (ch == ' ') continue;
            /* fall through: process this key normally */
        }
        switch (ch) {
        case 5:                        /* ^E up */
            step_cursor(0, -1); break;
        case 24:                       /* ^X down */
            step_cursor(0, 1); break;
        case 19:                       /* ^S left */
            step_cursor(-1, 0); break;
        case 4:                        /* ^D right */
            step_cursor(1, 0); break;
        case CS_KEY_UP:
            step_cursor(0, -1); break;
        case CS_KEY_DOWN:
            step_cursor(0, 1); break;
        case CS_KEY_LEFT:
            step_cursor(-1, 0); break;
        case CS_KEY_RIGHT:
            step_cursor(1, 0); break;
        case CS_KEY_CLICK:             /* the Amiga's mouse: the clicked
                                        * VISIBLE cell becomes the cursor
                                        * (the backend's coordinates; the
                                        * width-aware inverse in screen.c) */
            {
                int mr, mc;
                cs_io_last_click(&mr, &mc);
                cs_click_nav(mr, mc);
            }
            break;
        case 26:                       /* ^Z col A next row (L-R mode)
                                          or row A next col (T-B mode) */
            if (dirTB) {
                curRow = 0;
                step_cursor(1, 0);
                winRow = 0;
            } else {
                curCol = 0;
                step_cursor(0, 1);
                winCol = 0;
            }
            break;
        case '\r': case '\n': case CS_KEY_ENTER:
            if (g_editstate == EDIT_EDITING) {
                /* data has just been typed: the cursor STAYS in the cell;
                 * entry_commit repaints itself — an extra redraw here
                 * would wipe the sticky "Error n-> ... hit space" line */
                entry_commit();
            } else {
                /* manual 14.3 RETURN KEY: right (or down in T-B mode);
                 * at column DW it wraps to the first column of the next
                 * row */
                if (dirTB) step_cursor(0, 1);
                else if (curCol >= CS_MAXCOL - 1) { curCol = 0; step_cursor(0, 1); }
                else step_cursor(1, 0);
            }
            break;
        case '?':
            /* the Evaluate Function: pressing '?' with a pending entry
             * evaluates it without committing (manual 4.1: answers
             * carry 12 decimals); the edit field clears */
            eval_pending();
            break;
        case 9:                        /* TAB */
            cs_goto_cmd();
            break;
        case ';':
            /* inside an entry the semicolon is the statement separator
             * of extended conditionals (user-extended 2026-11); the
             * command menu stays available when idle */
            if (g_editstate == EDIT_EDITING)
                entry_append(';');
            else
                cs_command_menu();
            break;
        case '=':
            if (g_editstate == EDIT_EDITING)
                entry_append('=');
            else
                cs_lock_cmd();
            break;
        case 2:                        /* ^B data toggle */
            showForm = !showForm;
            cs_touch(CS_D_GRID | CS_D_STATUS); break;
        case 27:                       /* ESC */
            /* the DEL key on the terminfo-poor systems arrives as
             * ESC [ 3 ~ (the ULTRIX report, 2026-11-23): the scan
             * consumes it.  THE DEL IS CONTEXT-SENSITIVE (the
             * user's design, 2026-11-23): during an entry it ABORTS
             * like ESC - the backspace reading would let a user
             * delete down to an empty field and have the NEXT DEL
             * silently delete the formula cell beneath; at idle it
             * is the ";D E" entry delete.  Anything else ungets back
             * and the ESC acts as before. */
            if (cs_del_scan()) {
                if (g_editstate == EDIT_EDITING) {
                    edit_clear();
                    cs_prompt_hide();
                    cs_touch(CS_D_CURSOR | CS_D_STATUS);
                    break;
                }
                cs_free_cell_at(curCol, curRow);
                cs_recount_entries();
                cs_mark_sheet_change();
                cs_touch(CS_D_GRID | CS_D_STATUS | CS_D_MENU);
                break;
            }
            edit_clear();
            cs_prompt_hide();
            cs_touch(CS_D_CURSOR | CS_D_STATUS); break;
        case CS_KEY_BACKSPACE: case 8: case 127:
            if (g_editstate == EDIT_EDITING && g_editlen > 0) {
                g_edit[--g_editlen] = '\0';
                if (g_editlen == 0) g_editstate = EDIT_IDLE;
                cs_touch(CS_D_CURSOR | CS_D_STATUS);
            }
            break;
        case CS_KEY_DC:                /* the keypad DEL */
            /* the DEL key: CONTEXT-SENSITIVE (the user's design,
             * 2026-11-23, the same rule as the ESC [ 3 ~ scan
             * above): during an entry it ABORTS like ESC (the
             * backspace reading would transition the user into the
             * ";D E" cell-delete once the field runs empty - the
             * formula beneath gets deleted by accident); at idle it
             * is the ";D E" entry delete: the manual's entry delete,
             * no dependency check, no reference shifts.  The ASCII
             * DEL (127) stays backspace above. */
            if (g_editstate == EDIT_EDITING) {
                edit_clear();
                cs_prompt_hide();
                cs_touch(CS_D_CURSOR | CS_D_STATUS);
                break;
            }
            cs_free_cell_at(curCol, curRow);
            cs_recount_entries();
            cs_mark_sheet_change();
            cs_touch(CS_D_GRID | CS_D_STATUS | CS_D_MENU);
            break;

        case '"':
            /* '"': text-literal quote.  While entering it is just a
             * character (needed for conditional strings); the pending
             * TEXT/NUMERIC toggle lives on '^' (manual 6.4) */
            if (g_editstate == EDIT_EDITING)
                entry_append('"');
            else
                entry_begin('"');
            break;
        case 94: case 30:              /* '^' TEXT/NUMERIC DATA TOGLE
                                          (manual 6.4): the LITERAL
                                          caret (94) and CONTROL-^ (30
                                          = 0x1E) - the manuals' ^
                                          convention is the CONTROL
                                          key (the cursor movement is
                                          ^S/^E/^X/^D/^Z), and the
                                          control-^ fires immediately on
                                          the German keyboard (the
                                          literal ^ is a DEAD KEY there:
                                          the first press latches at the
                                          IM, the second delivers 0x5E) */
            if (g_editstate == EDIT_EDITING) {
                g_entry_num = !g_entry_num;   /* pending toggle, live on
                                                 the type line */
                cs_touch(CS_D_CURSOR | CS_D_STATUS);
            } else {
                cs_toggle_celltype();
            }
            break;
        case '@':                       /* "@ Curs Pos": insert the coordinate
                                           OF the cell the cursor is on
                                           right now; the cell cursor stays.
                                           repaint NOW - the user sees the
                                           reference the moment it lands */
            if (g_editstate == EDIT_EDITING) {
                if (at_resolve())
                    touch_flush(CS_D_CURSOR | CS_D_STATUS);
            } else
                entry_begin_ref();
            break;
        default:
            if (ch >= ' ' && ch < 127) {
                if (g_editstate == EDIT_EDITING)
                    entry_append(ch);
                else if (g_editstate != EDIT_EDITING) {
                    if (!cs_ensure_room()) {
                        cs_msg("MEMORY IS TOO LOW");
                        redraw();
                        errpend = 0;
                        break;
                    }
                    entry_begin(ch);
                }
            }
            break;
        }
        /* phase 4: the mutators marked their components; paint when
         * the batch drains (a queued paste paints once, on drain).
         * Nothing marked: the paint still places the cursor and ends
         * prompt mode, but no component repaints - a message painted
         * directly (Bad coord, the ?-calculator) survives until the
         * next interaction, exactly like the old no-redraw paths. */
        if (cs_input_pending())
            paint_pending = 1;
        else if (!paint_pending)
            cs_paint();
    }
}

/* THE MINIMUM TERMINAL SIZE (user request, 2026-12-23): CalcStar's
 * screen layout is the manual's 80x24 - a smaller terminal cannot
 * show it.  Checked once at startup, before the first paint.  1 = ok;
 * 0 = too small with the message composed (the caller restores the
 * terminal and prints it). */
int cs_term_size_check(char *msg, int msgn)
{
    if (CS_COLS >= 80 && CS_LINES >= 24) return 1;
    if (msg && msgn > 0) {
        const char *m = "Terminal must be at least 80x24 to run CalcStar";
        int n = (int) strlen(m);
        if (n > msgn - 1) n = msgn - 1;
        memcpy(msg, m, (size_t) n);
        msg[n] = '\0';
    }
    return 0;
}

int main(int argc, char **argv)
{
    int i;
    for (i = 0; i < CS_MAXCOL; i++) { colw[i] = 0; colp[i] = 0; }
    cs_clear_all();
    if (argc > 1 && strcmp(argv[1], "--test") == 0) {
        cs_headless = 1;
        cs_run_tests();
    }
    /* the example generator (a re-runnable genprobe, 2026-11-17):
     * builds the brainfuck machinery and saves examples/brainf.csd
     * All-mode - re-run whenever the storage layout changes (the
     * program is the classic Hello World minus its final '.', whose
     * byte 10 is outside CHR's 32..127) */
    if (argc > 1 && strcmp(argv[1], "--genbf") == 0) {
        cs_headless = 1;
        cs_bf_build("++++++++[>++++[>++>+++>+++>+<<<<-]>+>+>->>+[<]<-]>>.>---"
                 ".+++++++..+++.>>.<-.<.+++.------.--------.>>+.>++", NULL);
        if (!cs_save("examples/brainf.csd", 0, 0,
                     CS_MAXCOL - 1, CS_MAXROW - 1, NULL)) {
            printf("genbf: save failed\n");
            return 1;
        }
        printf("genbf: examples/brainf.csd written\n");
        return 0;
    }
    /* the fractal generator (2026-11-26): builds the Mandelbrot
     * machinery and saves examples/mandel.csd All-mode in the PRISTINE
     * state (load + ;R A runs the machine - the brainf parallel).
     * The 71 output columns A..BW are baked to WIDTH 1 so the grid
     * shows as a compact character raster (the loader accepts 1..63 -
     * see fileio.c; the interactive width command stays 3..63). */
    if (argc > 1 && strcmp(argv[1], "--genfractal") == 0) {
        cs_headless = 1;
        cs_fractal_build();
        for (i = 0; i < 71; i++) colw[i] = 1;
        if (!cs_save("examples/mandel.csd", 0, 0,
                     CS_MAXCOL - 1, CS_MAXROW - 1, NULL)) {
            printf("genfractal: save failed\n");
            return 1;
        }
        printf("genfractal: examples/mandel.csd written\n");
        return 0;
    }
    /* optional file argument: load at startup.  The name is used as
     * typed - cs_load's own name rule appends ".csd" only when no .csd
     * extension (any case) is already present, so both "NAME" and
     * "NAME.csd"/"NAME.CSD" spell the same file. */
    if (argc > 1) {
        const char *a = argv[1];
        int n = (int) strlen(a);
        if (n > 0 && n < (int) sizeof(cs_cmdfile)) {
            memcpy(cs_cmdfile, a, (size_t) n);
            cs_cmdfile[n] = '\0';
        }
    }
    cs_io_init();
    {
        char m[80];
        if (!cs_term_size_check(m, (int) sizeof(m))) {
            cs_io_done();               /* restore the terminal first */
            fprintf(stderr, "%s\n", m);
            return 1;
        }
    }
    run_session();
    cs_io_done();
    return 0;
}
