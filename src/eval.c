/* eval.c - recalculation, entry commitment (BCD arithmetic), the
 * side-effect execution driver (SET / RECALC / iterated passes) */
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "cs.h"

int cs_is_inputf(const Cell *c);

/* side-effect state: cs_recalc_requested is set by RECALC() /
 * RECALC(cell) during a formula evaluation; cs_sheet_changed is set
 * whenever a stored cell value changes (the stability criterion) */
int cs_recalc_requested = 0;
int cs_recalc_last_passes = 0;      /* passes of the last driver run */
static int cs_sheet_changed;
static int cs_eval_aborted;         /* KW_ABORT seen during a pass */

void cs_mark_sheet_change(void)
{
    cs_sheet_changed = 1;
}

/* the safeguard limit and the interruption message (flagged strings).
 * 1000 (the original) -> 10000 (2026-11-13, the long state machines)
 * -> 1000000 (2026-11-26, the user's decision: enough even for very
 * long-running programs; the ESC remains the safety valve - the poll
 * fires between every pass, so a runaway iteration is always
 * interruptible). */
#define CS_MAX_PASSES 1000000
/* the settle loop repaints every CS_REPAINT_EVERY-th changed pass
 * (plus the final state) - a VAX pays ~400 ms of SMG$PUT_CHARS per
 * grid paint; the ESC poll stays per pass (the interrupt untouched).
 * A per-build dial (2026-12-17): the Amiga's band blit is cheap, so
 * Makefile.amiga tightens it (-DCS_REPAINT_EVERY=8); the default 16
 * is the VAX-approved value */
#ifndef CS_REPAINT_EVERY
#define CS_REPAINT_EVERY 16
#endif

/* re-evaluate a single numeric cell (input-formula cells excluded) */
/* error-cell queue: filled by the last Recalculate, in the same order
 * the recalculation ran; main.c replays the "?n?" cells one after
 * another (sticky "Error ... hit space [coord]", confirmed with Space) */
struct CsErrRec *cs_errlist = NULL;
int cs_nerrlist = 0;
static int cs_errcap = 0;

/* the DYNAMIC error queue (the user's report, 2026-11-16): the fixed
 * 256-entry queue silently dropped further errors; the queue lives
 * for one driver run and is freed at the start of the next */
static void errq_add(int col, int rw, int code)
{
    if (cs_nerrlist == cs_errcap) {
        int nc = cs_errcap ? cs_errcap * 2 : 64;
        struct CsErrRec *ne = (struct CsErrRec *)
            realloc(cs_errlist, (size_t) nc * sizeof(struct CsErrRec));
        if (!ne) return;                /* the queue is best-effort */
        cs_errlist = ne;
        cs_errcap = nc;
    }
    cs_errlist[cs_nerrlist].col = col;
    cs_errlist[cs_nerrlist].row = rw;
    cs_errlist[cs_nerrlist].code = code;
    cs_nerrlist++;
}

void errq_reset(void)
{
    cs_nerrlist = 0;                    /* the memory stays for reuse */
}

/* paint the sticky evaluation-error message: the original shows the
 * error class for value-range problems and the CALCellL coordinate
 * afterwards: "Value range ERROR 0-> +A1/0? hit space [B2]" / 1981
 * manual: "Error 7-> <expr>   hit space [B4]" (both confirm the
 * trailing [cell] annotation).  Caller redraws BEFORE calling so the
 * message survives the repaint. */
void cs_sticky_err(int code, const char *expr, int col, int rw)
{
    char coord[10];
    cs_coord_str(coord, (int) sizeof(coord), col, rw);
    expr = expr ? expr : "";
    if (code <= 0)
        cs_msg("Value range ERROR 0-> %s? hit space [%s]", expr, coord);
    else
        cs_msg("Error %d-> %s? hit space [%s]", code, expr, coord);
}

/* the FACTORIAL ENTRY recompute (user-ext 2026-11-13): evaluate the
 * prefix (the content minus the trailing '!') and store FACT of it.
 * Marks the sheet changed only on a real difference. */
static int factf_recompute(int col, int rw, Cell *c)
{
    char pfx[CS_EDITMAX + 1];
    Csn src, fv;
    int n = (int) strlen(c->cont), e, fe;
    /* the OWN-CELL evaluation context (the user's report, 2026-11-16):
     * the delegation from cs_recalc_entry_p happens BEFORE the normal
     * path's bracket, so ROW()/COL() in a factorial prefix fell back
     * to the CURSOR - ROW()! in row 3 recomputed as FACT(cursor row)
     * after the cursor moved */
    int so = cs_eval_ctx_on, sc2 = cs_eval_ctx_col, sr2 = cs_eval_ctx_row;
    cs_eval_ctx_on = 1;
    cs_eval_ctx_col = col;
    cs_eval_ctx_row = rw;
    /* the BUFFER GUARD (the user's report): the loader permits
     * contents longer than the editor types - an oversized or EMPTY
     * factf entry overflowed this memcpy (n - 1 negative = a huge
     * size_t).  An unusable prefix is an error cell, the same
     * treatment as a prefix that fails to parse */
    if (n < 2 || n > CS_EDITMAX + 1) {
        if (!c->iserr) cs_sheet_changed = 1;
        c->iserr = 1;
        csn_zero(&c->val);
        errq_add(col, rw, 0);
        cs_eval_ctx_on = so; cs_eval_ctx_col = sc2; cs_eval_ctx_row = sr2;
        return 0;
    }
    memcpy(pfx, c->cont, (size_t) n - 1);
    pfx[n - 1] = '\0';
    e = cs_eval_fact_source(pfx, &src);
    fe = 0;
    if (!e) fe = csn_fact(&fv, &src);
    if (e == KW_ABORT) {
        cs_eval_aborted = 1;
        cs_eval_ctx_on = so; cs_eval_ctx_col = sc2; cs_eval_ctx_row = sr2;
        return KW_ABORT;
    }
    if (e || fe) {
        if (!c->iserr) cs_sheet_changed = 1;
        c->iserr = 1;
        csn_zero(&c->val);
        errq_add(col, rw, e ? e : 0);
        cs_eval_ctx_on = so; cs_eval_ctx_col = sc2; cs_eval_ctx_row = sr2;
        return e ? e : 0;
    }
    if (c->iserr || csn_cmp(&fv, &c->val) != 0) cs_sheet_changed = 1;
    csn_copy(&c->val, &fv);
    c->iserr = 0;
    cs_eval_ctx_on = so; cs_eval_ctx_col = sc2; cs_eval_ctx_row = sr2;
    return 0;
}

/* the VOLATILE draw context (batch G follow-up, 2026-11-16): a
 * random cell RETAINS its value once set - the whole-sheet drivers
 * (;R A, RECALC(), the settle passes) skip it entirely; only the
 * EXPLICIT re-roll paths redraw it: ;R E (the bracket below) and
 * RECALC(cell) (the one-shot target consumed by its first visit). */
static int g_vol_draw = 0;

void cs_volatile_draw_set(int on)
{
    g_vol_draw = on;
}

int cs_recalc_target_on = 0;            /* RECALC(cell): one-shot */
unsigned char cs_recalc_target_col = 0;
unsigned char cs_recalc_target_row = 0;

int cs_recalc_entry_p(Cell *c)
{
    int col = c->col, rw = c->row;
    Csn val, old;
    char *str = NULL, *oldstr;
    int err, changed;
    if (!c || c->type != CE_NUM || !c->cont) return 0;
    if (cs_is_inputf(c)) return 0;      /* the value holder: not a formula */
    {
        int draw = g_vol_draw;
        if (!draw && cs_recalc_target_on &&
            col == (int) cs_recalc_target_col &&
            rw == (int) cs_recalc_target_row) {
            draw = 1;
            cs_recalc_target_on = 0;    /* the explicit re-roll spent */
        }
        /* the volatile cell RETAINS its value in the whole-sheet
         * passes - the explicit re-roll paths redraw it */
        if (c->volatf && !draw) return 0;
    }
    if (c->factf) return factf_recompute(col, rw, c);
    csn_copy(&old, &c->val);
    oldstr = c->strres;                 /* kept for the change check */
    {
        int so = cs_eval_ctx_on, sc2 = cs_eval_ctx_col, sr2 = cs_eval_ctx_row;
        cs_eval_ctx_on = 1;
        cs_eval_ctx_col = col;
        cs_eval_ctx_row = rw;
        err = cs_eval_formula(c->cont, &val, &str);
        cs_eval_ctx_on = so; cs_eval_ctx_col = sc2; cs_eval_ctx_row = sr2;
    }
    if (err == KW_ABORT) {
        /* user interrupt: the cell keeps its previous value, the
         * message is already painted by the abort site */
        cs_eval_aborted = 1;
        return KW_ABORT;
    }
    if (err) {
        if (oldstr) free(oldstr);
        c->strres = NULL;
        if (!c->iserr) cs_sheet_changed = 1;    /* an error is a change */
        c->iserr = 1;
        errq_add(col, rw, err);         /* queue for ";R" replay */
        return err;
    }
    /* stability: the NEW stored value (or string result) differing
     * from the OLD one marks the pass dirty */
    changed = c->iserr || csn_cmp(&val, &old) != 0;
    if (!changed && ((oldstr != NULL) != (str != NULL)))
        changed = 1;                    /* string result appeared/vanished */
    else if (!changed && oldstr && str && strcmp(oldstr, str) != 0)
        changed = 1;                    /* the string result changed */
    if (oldstr) free(oldstr);
    /* the VOLATILE cell (RAND/RANDF/SEED in the entry) draws a fresh
     * value every pass BY DESIGN - the change never keeps the
     * iteration alive; the sheet settles once everything else does */
    if (c->volatf) changed = 0;
    if (changed) cs_sheet_changed = 1;
    csn_copy(&c->val, &val);
    c->iserr = 0;
    c->strres = NULL;
    if (str) c->strres = str;
    return 0;
}

int cs_recalc_entry(int col, int rw)
{
    Cell *c = cs_getcell(col, rw);
    if (!c) return 0;
    return cs_recalc_entry_p(c);
}

/* the one-pass body: the populated cells in the recalculation order
 * (row-major L-R, column-major T-B - the machinery's wiring order).
 * The list is collected once per pass; cells created DURING the pass
 * (SET writes) are inert that pass (their entry text re-evaluates to
 * the stored value) and join the next pass, exactly as the dense
 * matrix's later-coordinate visits did. */
typedef struct { unsigned char col, row; } CsPassEnt;
static CsPassEnt cs_passlist[CS_BUDGET];

static int cs_pass_cmp_col(const void *a, const void *b)
{
    const CsPassEnt *pa = (const CsPassEnt *) a;
    const CsPassEnt *pb = (const CsPassEnt *) b;
    if (pa->col != pb->col) return pa->col < pb->col ? -1 : 1;
    return pa->row < pb->row ? -1 : (pa->row > pb->row ? 1 : 0);
}

static void recalc_pass(void)
{
    int n = 0, i;
    int c = 0, r = 0;
    Cell *cl;
    errq_reset();                       /* fresh queue per recalculation */
    while ((cl = cs_next_cell(&c, &r)) != NULL) {
        if (n < CS_BUDGET) {
            cs_passlist[n].col = cl->col;
            cs_passlist[n].row = cl->row;
            n++;
        }
        c = cl->col + 1;
    }
    if (dirTB)
        qsort(cs_passlist, (size_t) n, sizeof(CsPassEnt), cs_pass_cmp_col);
    for (i = 0; i < n; i++)
        cs_recalc_entry(cs_passlist[i].col, cs_passlist[i].row);
}

/* 1 = the last driver run exhausted the pass limit without stabilizing
 * (the callers re-paint the message AFTER their final repaint, which
 * would otherwise wipe it) */
static int cs_limit_hit;

int cs_recalc_limit_hit(void)
{
    return cs_limit_hit;
}

void cs_recalc_limit_reset(void)
{
    cs_limit_hit = 0;
}

/* the side-effect execution driver: RECALC() during a formula marks a
 * request; the CALLING context runs whole-sheet passes until the
 * spreadsheet stabilizes (a pass changes no stored value), the pass
 * limit is reached or the user interrupts with ESC.  always_one: run
 * the first pass unconditionally (the ;R entry points) or only when a
 * RECALC was requested (the entry-commit / calculator contexts).
 * Status: an inverse "Calculating ... (pass N)" line while iterating
 * (flagged); the window is repainted after every changed pass so the
 * user sees the current cell values update live (user request
 * 2026-11).  The keyboard is non-blocking for the driver's duration
 * (its own ESC poll and the per-statement cs_poll_escape share the
 * mode; a hard-coded blocking restore once made every pass wait for
 * an ENTER keypress).  An overrun sets cs_limit_hit for the callers. */
void cs_run_recalc_passes(int always_one)
{
    int pass, iterating = 0;
    int unpainted;              /* changed passes since the last paint */
    cs_limit_hit = 0;
    cs_recalc_last_passes = 0;
    if (!always_one && !cs_recalc_requested) return;
    cs_recalc_requested = 0;
    cs_eval_aborted = 0;
    cs_kb_nodelay_set(1);               /* non-blocking ESC polls */
    unpainted = 0;
    for (pass = 1; pass <= CS_MAX_PASSES; pass++) {
        if (iterating && (pass % CS_REPAINT_EVERY) == 1)
            cs_msg("Calculating ... (pass %d)", pass);
        cs_sheet_changed = 0;
        recalc_pass();
        if (cs_recalc_requested) cs_recalc_requested = 0;
        if (cs_eval_aborted) {          /* interrupt inside a formula */
            cs_eval_aborted = 0;
            break;
        }
        if (!iterating && !cs_sheet_changed) break;   /* plain ;R: one pass */
        iterating = 1;
        if (!cs_sheet_changed) break;                 /* stabilized */
        unpainted = 1;
        /* the user watches the iteration - but NOT per pass: a VAX
         * pays ~400 ms of SMG$PUT_CHARS per grid paint, and a machine
         * run of 11511 passes was ~an hour of repaint alone.  The
         * repaint batches to every CS_REPAINT_EVERY-th pass (plus the
         * final state after the loop) - the live-watch feature stays,
         * the pacing changes (flagged, user-approved 2026-12-13).
         * The ESC poll stays PER PASS - the interrupt is untouched. */
        if ((pass % CS_REPAINT_EVERY) == 0) {
            cs_touch(CS_D_GRID);
            cs_paint();
            cs_msg("Calculating ... (pass %d)", pass);
            unpainted = 0;
        }
        /* THE ESC SCAN (2026-12-17): is an ESC queued ANYWHERE?
         * The old consume-and-ungetch-repoll put a stray key at the
         * FRONT of the queue in a cycle - the ESC behind it was
         * never seen (the user's Amiga report; the shape predated
         * the io-backend).  The scan finds the ESC anywhere; with
         * none, the queue is untouched (the typed-ahead promise). */
        if (cs_io_scan_esc()) {
            cs_msg("User interrupted execution");
            break;
        }
    }
    cs_kb_nodelay_set(0);
    /* the machine's FINAL state always paints - every exit path
     * (the settle, the ESC, the limit): the batched passes may have
     * left the grid stale */
    if (iterating && unpainted) {
        cs_touch(CS_D_GRID);
        cs_paint();
    }
    /* the executed pass count (at the cap exit the for-loop has
     * already incremented past the limit) */
    cs_recalc_last_passes = (pass > CS_MAX_PASSES) ? pass - 1 : pass;
    if (iterating && pass > CS_MAX_PASSES) {
        cs_limit_hit = 1;
        cs_msg("Recalculation limit reached");
    }
}

void cs_recalc_all(void)
{
    cs_run_recalc_passes(1);
}
/* does the cell hold an '!expr!' input formula? */
int cs_is_inputf(const Cell *c)
{
    int n = (int) strlen(c->cont);
    return n > 2 && c->cont[0] == '!' && c->cont[n - 1] == '!';
}

/* does the cell hold a FACTORIAL ENTRY ("5!", "A5!", "REF(2,5)!")?
 * (user-ext 2026-11-13): displays FACT of its source and recomputes
 * on ;R — unlike the '!' value holder, the window shows the value,
 * not "In!" */
int cs_is_factf(const Cell *c)
{
    return c->factf;
}

/* is this char one that may start a numeric entry */
static int numeric_start(int ch)
{
    return (ch >= '0' && ch <= '9') || ch == '+' || ch == '-' ||
           ch == '(' || ch == '.' || ch == '!';
}

/* commit an entry into a cell, exactly like typing it and hitting RETURN.
 * Returns the evaluation error code (0 = no error / text commit); callers
 * paint the sticky "Error n-> ..." line with it (<=0 folds to 0: the
 * Appendix "value range error" code costs the -1 sentinel used inside). */
static int cs_commit_core(int col, int rw, const char *entry);

/* the commit path's set wrappers (external review item 6, 2026-11-15):
 * a failed allocation is REPORTED (MEMORY IS TOO LOW) and the entry is
 * refused - the original cell is untouched (cs_set_* allocate first) */
static int commit_text(Cell *c, const char *cont, char just)
{
    if (cs_set_text(c, cont, just)) {
        c->volatf = cs_entry_volatile(cont);
        return 1;
    }
    cs_msg("MEMORY IS TOO LOW");
    return 0;
}
static int commit_num(Cell *c, const char *cont, const Csn *val,
                      int iserr, const char *strres)
{
    if (cs_set_num(c, cont, val, iserr, strres)) {
        c->volatf = cs_entry_volatile(cont);
        return 1;
    }
    cs_msg("MEMORY IS TOO LOW");
    return 0;
}

int cs_commit_entry(int col, int rw, const char *entry)
{
    /* the entry's own cell is the evaluation context (ROW()/COL()) */
    int so = cs_eval_ctx_on, sc2 = cs_eval_ctx_col, sr2 = cs_eval_ctx_row;
    int r;
    cs_eval_ctx_on = 1;
    cs_eval_ctx_col = col;
    cs_eval_ctx_row = rw;
    r = cs_commit_core(col, rw, entry);
    cs_eval_ctx_on = so; cs_eval_ctx_col = sc2; cs_eval_ctx_row = sr2;
    /* the slot CLEANUP (the user's memory report, 2026-11-16): the
     * core allocates the cell FIRST, so a ?-calculator entry (an
     * evaluation without a store) stranded an empty POOL SLOT - the
     * pool drained while entriesUsed looked fine */
    cs_release_if_empty(col, rw);
    return r;
}

static int cs_commit_core(int col, int rw, const char *entry)
{
    Cell *c;
    char buf[CS_EDITMAX + 1];
    int n;

    if (!entry || !*entry) return 0;
    strncpy(buf, entry, CS_EDITMAX);
    buf[CS_EDITMAX] = '\0';
    n = (int) strlen(buf);
    c = cs_alloc_cell(col, rw);
    if (!c) { cs_msg("MEMORY IS TOO LOW"); return 0; }
    /* the same volatile entry re-committed: the value is RETAINED
     * (defining the formula draws, re-affirming it does not) - an
     * error state retries (an error is not "a value set") */
    if (c->volatf && c->cont && !c->iserr &&
        strcmp(buf, c->cont) == 0)
        return 0;

    /* the FACTORIAL ENTRY (user-ext 2026-11-13): "5!", "A5!",
     * "REF(2,5)!" - the content keeps the entry verbatim, the window
     * shows FACT of the prefix's value, and ;R recomputes.  The rule
     * is a PARSE check (decision (b)): the prefix must be a valid
     * expression - a source that is not a valid number yet shows ?n?
     * until it is; non-expression prefixes (STOP!, 5!!) stay text.
     * The manual's '!...'!' value-holder form is untouched. */
    if (n >= 2 && buf[n - 1] == '!' && buf[0] != '!') {
        char pfx[CS_EDITMAX + 1];
        Csn fv, src;
        int e, fe;
        memcpy(pfx, buf, (size_t) n - 1);
        pfx[n - 1] = '\0';
        if (cs_parse_only(pfx) == 0) {
            csn_zero(&fv);
            e = cs_eval_fact_source(pfx, &src);
            fe = 0;
            if (!e) fe = csn_fact(&fv, &src);
            if (!commit_num(c, buf, &fv, (e || fe) ? 1 : 0, NULL))
                return 0;
            c->factf = 1;
            cs_recount_entries();
            return 0;
        }
    }

    /* ---- calculator: trailing '?' evaluates without storing ---- */
    if (buf[n - 1] == '?' && buf[0] != '!') {
        char tmp[CS_EDITMAX + 1];
        Csn val;
        char *str = NULL;
        char out[128];
        int err;
        strncpy(tmp, buf, (size_t) n - 1);
        tmp[n - 1] = '\0';
        err = cs_eval_formula(tmp, &val, &str);
        if (err == KW_ABORT) return 0;      /* interrupt already reported */
        if (err) cs_msg("Error %d-> %s", err <= 0 ? 0 : err, tmp);
        else if (str) {
            cs_msg_str(str);
            free(str);
        } else {
            /* format with up to 10 decimals, then strip trailing zeros
               for the calculator display (string work only) */
            /* manual 4.1/4.2 pinned the calculator at 12 decimals; the
               visible precision is user-extended to CS_MAX_P (24) to
               match the cells */
            csn_fmt_fixed(&val, CS_MAX_P, out, (int) sizeof(out));
            cs_msg_plain("=%24s", out);   /* answers are non-inverse */
        }
        /* the calculator is a driver context too (RECALC in the pending
         * text iterates; flagged) */
        cs_run_recalc_passes(0);
        if (cs_recalc_limit_hit())
            cs_msg("Recalculation limit reached");
        return err;
    }

    /* ---- input-formula: !110%! ---- */
    if (buf[0] == '!' && buf[n - 1] == '!' && n > 2) {
        Csn zero;
        csn_zero(&zero);
        commit_num(c, buf, &zero, 0, NULL);
        return 0;
    }

    /* ---- justification prefix ---- */
    if (buf[0] == '/') {
        int ch = toupper((unsigned char) buf[1]);
        if (ch == 'R' || ch == 'C' || ch == 'L') {
            char just = (char) ch;
            if (buf[2] == '\0') {
                /* re-justify the existing entry: a TEXT cell, or a
                 * FORMULA whose current result is a string (the
                 * derived type - the user's /r /l /c on
                 * +(...):"even":"odd", 2026-11-15) */
                if (c->type == CE_TEXT ||
                    (c->type == CE_NUM && c->strres && !c->iserr))
                    c->just = just;
                return 0;
            }
            commit_text(c, buf + 2, just);
            return 0;
        }
        if (buf[1] == '=') {
            commit_text(c, buf + 2, 'W');
            return 0;
        }
        /* '/page' etc: plain text stored as typed */
        commit_text(c, buf, 'L');
        return 0;
    }

    /* ---- numeric or text, per pending toggle ---- */
    /* a ONE-CHARACTER entry that is not a digit is text: it can never
     * be a formula (the bf program cells need the bare instruction
     * characters typed with no ceremony - flagged refinement
     * 2026-11-13) */
    if (n == 1 && !(buf[0] >= '0' && buf[0] <= '9')) {
        commit_text(c, buf, 'L');
        return 0;
    }
    if (g_entry_num && numeric_start((unsigned char) buf[0])) {
        Csn val;
        char *str = NULL;
        int err;
        err = cs_eval_formula(buf, &val, &str);
        if (err == KW_ABORT) return 0;      /* interrupt already reported */
        if (err) {
            csn_zero(&val);
            commit_num(c, buf, &val, 1, NULL);
            /* message with hit-space behaviour handled by main loop */
        } else {
            commit_num(c, buf, &val, 0, str);
            if (str) free(str);
        }
        cs_run_recalc_passes(0);
            return err;
    }
    commit_text(c, buf, 'L');
    return 0;
}
