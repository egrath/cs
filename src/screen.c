/* screen.c - CalcStar screen mask rendering and prompt engine.
 *
 * Layout is a faithful clone of a genuine 80x24 CalcStar screen:
 *
 *   lines 1-5   command menu (printed verbatim, no frame)
 *               hidden in extended mode (15-row window)
 *   line 6      "Col>" + column bars at x=4,15,26,... letters at x=5,16,...
 *   line 7      "Row+" + dashes across the data window
 *   lines 8-17  data rows "  1|", " 10|" + cell contents; no column bars,
 *               '>' / '<' markers on the separator positions of the
 *               current cell
 *   line 18     "   +" + dashes (bottom of the data window)
 *   line 19     "[filename ]  cursor:   B3    current:   B3    L-R"
 *   line 20     blank
 *   line 21     "current||       type: numeric"
 *   line 22     "data   ||   contents: 33.00"
 *   line 23     "                edit: " (the entry / prompt / message line)
 *
 * Terminology (screen x coordinates, 0-based):
 *   - column c's cell contents occupy xs[c] .. xs[c]+colw[c]-1
 *     (xs[0]=5, xs[c+1]=xs[c]+colw[c]+1; default 10-wide => bars at 4,15,26..)
 *     a column is drawn only when it fits entirely (no clipped slivers)
 *   - the '|' of a data row label sits at x=3
 *   - everything is clamped to 80 columns even on wide terminals
 */
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <ctype.h>
#include "cs.h"

static char lastmsg[256];   /* the formatted text; the DISPLAY still
                             * truncates at 75 (the status row) - the
                             * buffer itself is big enough for long
                             * formulas in the sticky-error line */
static char startmsg[96];   /* the startup banner: painted inverse on
                             * the status row at startup and cleared by
                             * the FIRST keystroke (the banner survives
                             * repaints until then) */
static int  startmsg_on;
static char prompttxt[80];
static int  promptvis = 0;

static void place_cursor(void);

/* the edit / prompt / message line (last layout row) */
#define EDITLINE_X 16     /* "edit: " label column                     */
#define EDITTEXT_X 22     /* where typed text / prompt values start    */

/* data window height in rows: shrinks/grows with the terminal.
 * On a classic 80x24 screen: 10 rows (15 in extended mode).  Taller
 * terminals show more worksheet rows: fixed chrome is 7 rows at the top
 * (menu, column header, row header) + 7 rows at the bottom (border,
 * cursor line, blank, type, contents, edit, prompt) in normal mode, and
 * 2 top rows in extended mode. */
int cs_win_rows(void)
{
    int n;
    if (extended)
        n = (CS_LINES > 24) ? CS_LINES - 9 : 15;
    else
        n = (CS_LINES > 24) ? CS_LINES - 14 : 10;
    return n;
}

/* drawing width: full terminal (CS_COLS).  Bigger terminals simply show
 * more columns; 80x24 is the minimum classic layout. */
int cs_scrw(void)
{
    return CS_COLS;
}

/* geometry (line numbers on screen) */
static int line_colhdr;
static int line_rowhdr;
static int line_rows;
static int line_box;
static int line_cursor;
static int line_type;
static int line_cont;
static int line_edit;
static int line_prompt;   /* last row: command prompts and messages */

void cs_compute_layout(void)
{
    if (extended) {
        line_colhdr = 0;
        line_rowhdr = 1;
    } else {
        line_colhdr = 5;
        line_rowhdr = 6;
    }
    line_rows = line_rowhdr + 1;
    line_box = line_rows + cs_win_rows();
    line_cursor = line_box + 1;
    line_type = line_cursor + 2;   /* one blank line between */
    line_cont = line_type + 1;
    line_edit = line_cont + 1;
    line_prompt = line_edit + 1;   /* very last row of the screen */
}

/* attribute-capable single character (the inverted cell-cursor marks) */
static void cchra(int y, int x, char ch, int attr)
{
    cs_io_putc_attr(y, x, ch, attr);
}

static void cchr(int y, int x, char ch)
{
    cchra(y, x, ch, CS_ATTR_NORMAL);
}

static void cputa(int y, int x, const char *s, int attr)
{
    int len = 0;
    while (s[len] != '\0' && x + len < cs_scrw()) len++;
    if (len > 0) cs_io_puts_attr(y, x, s, len, attr);
}

static void cput(int y, int x, const char *s)
{
    cputa(y, x, s, CS_ATTR_NORMAL);
}

static void cputn(int y, int x, const char *s, int n)
{
    int len = 0;
    while (len < n && s[len] != '\0') len++;
    if (len > 0) cs_io_puts_attr(y, x, s, len, CS_ATTR_NORMAL);
    if (n > len) {                      /* the pad run: spaces */
        char pad[CS_MAX_W + 2];
        int i, m = n - len;
        for (i = 0; i < (int) sizeof(pad); i++) pad[i] = ' ';
        while (m > 0) {
            int k = (m > (int) sizeof(pad)) ? (int) sizeof(pad) : m;
            cs_io_puts_attr(y, x + len, pad, k, CS_ATTR_NORMAL);
            len += k; m -= k;
        }
    }
}

/* dashes under/over the data window: x=4 .. scrw-3 (x=77 on 80 cols) */
static void dashline(int y, int x)
{
    int end = cs_scrw() - 3;
    for (; x <= end; x++) cchr(y, x, '-');
}

/* left edge of column col's cell contents */
static int cell_x(int col)
{
    int x = 5, i;
    int lim = (col < lockCols) ? col : lockCols;
    for (i = 0; i < lim; i++) x += colw[i] + 1;
    if (col >= lockCols) {
        int fc = winCol >= lockCols ? winCol : lockCols;
        i = fc;
        while (i < col) { x += colw[i] + 1; i++; }
    }
    return x;
}

/* exported for main.c / command.c window scrolling */
int cs_cell_x(int col)
{
    return cell_x(col);
}

/* render one cell into buffer of exactly `width` chars */
static void cell_render(int col, int row, char *out, int width)
{
    Cell *c = cs_getcell(col, row);
    out[0] = '\0';
    if (!c || c->type == CE_EMPTY || c->type == CE_ALLOC) return;
    if (c->type == CE_TEXT && !showForm) {
        if (c->just == 'W') {
            int i, j = 0, rl;
            const char *rep = (c->rep && c->rep[0]) ? c->rep : "=";
            rl = (int) strlen(rep);
            for (i = 0; i < width; i++) out[i] = rep[j++ % rl];
            out[width] = '\0';
            return;
        }
        {
            const char *s = c->cont ? c->cont : "";
            int len = (int) strlen(s), pad = 0, k;
            if (len > width) {
                memcpy(out, s, (size_t) width);
                out[width] = '\0';
                return;
            }
            if (c->just == 'R') pad = width - len;
            if (c->just == 'C') pad = (width - len) / 2;
            for (k = 0; k < pad; k++) out[k] = ' ';
            strcpy(out + pad, s);
        }
        return;
    }
    /* numeric */
    if (c->iserr) {
        sprintf(out, "%*s", width, "?n?");
        return;
    }
    if (c->strres) {
        const char *s = c->strres;
        int len = (int) strlen(s);
        /* a string result displays like text: the cell's own just
         * attribute (the user's /r /l /c on the formula, 2026-11-15;
         * the default is left) */
        if (len > width) { memcpy(out, s, (size_t) width); out[width] = '\0'; }
        else if (c->just == 'R') sprintf(out, "%*s", width, s);
        else if (c->just == 'C') sprintf(out, "%*s", width - (width - len) / 2, s);
        else sprintf(out, "%-*s", width, s);
        return;
    }
    if (cs_is_inputf(c)) {
        sprintf(out, "%*s", width, "In!");
        return;
    }
    {
        char buf[64];
        int prec = (c->prec >= 0) ? c->prec : colp[col];
        if (showForm && c->cont) {
            const char *s = c->cont;
            int len = (int) strlen(s);
            if (len > width) { memcpy(out, s, (size_t) width); out[width] = '\0'; }
            else sprintf(out, "%*s", width, s);
        } else {
            cs_fmt_num(&c->val, width, prec, 0, c->notation, buf,
                       (int) sizeof(buf));
            sprintf(out, "%*s", width, buf);
        }
    }
}

/* screen line for data row `row`, or -1 if not visible */
static int row_line(int row)
{
    int lr = lockRows;
    int fr = winRow >= lr ? winRow : lr;
    int y = line_rows;
    if (row < lr) return line_rows + row;
    if (row < fr) return -1;
    y = line_rows + lr + (row - fr);
    return (y - line_rows < cs_win_rows()) ? y : -1;
}

/* blank one screen line across the full width (the clear()-removal
 * support, 2026-11-16): clear() used to erase the whole screen before
 * every repaint; the paints now blank the lines they own first and
 * write the content over them.  ncurses diffs the virtual screen
 * against the physical, so blanks over unchanged blanks emit ZERO
 * bytes - the erase flash is gone and the byte cost is the real
 * change set only. */
static void blank_line(int y)
{
    static char wipe[256];
    int w = cs_scrw(), k;
    if (y < 0 || y >= CS_LINES) return;
    for (k = 0; k < (int) sizeof(wipe); k++) wipe[k] = ' ';
    cs_io_puts_attr(y, 0, wipe, w, CS_ATTR_NORMAL);
}

/* top menu: five lines, verbatim from the CalcStar screen mask */
static const char *menu5[] = {
    " -Cursor Movement- |        -Commands-  ; followed by             | -Misc-",
    "  <CR> Right       |A Auto   F Format  M Merge  R Recalc * Extend |@ Curs Pos",
    " ^S Left  ^D Right |C Copy   H Help    O Order  S Save   = Lock   |? Evaluate",
    " ^E Up    ^X Down  |D Delete I Insert  P Print  W What   ? Space  |^ Data Togl",
    " ^Z Col A next row |E Edge   L Load    Q Quit   G or <TAB> Goto   |<ESC>Cancel ",
};

static void draw_menu(void)
{
    int i;
    /* blank in both modes: toggling to extended must wipe the menu
     * text off the screen (the old clear() did it) */
    for (i = 0; i < 5; i++)
        blank_line(i);
    if (extended) return;
    for (i = 0; i < 5; i++)
        cputn(i, 0, menu5[i], cs_scrw());
}

static void draw_headers(void)
{
    char nambuf[4];
    int c, x;
    int fc = winCol >= lockCols ? winCol : lockCols;
    blank_line(line_colhdr);
    blank_line(line_rowhdr);
    cput(line_colhdr, 0, "Col>");
    cputn(line_rowhdr, 0, "Row+", 4);
    dashline(line_rowhdr, 4);
    for (c = 0; c < CS_MAXCOL; c++) {
        if (c >= lockCols && c < fc) continue;   /* left of window */
        x = cell_x(c);
        if (x - 1 >= cs_scrw()) break;
        cchr(line_colhdr, x - 1, c < lockCols ? '*' : '|');
        if (x + colw[c] > cs_scrw()) break;   /* no clipped names */
        cs_col_name(c, nambuf);
        cputn(line_colhdr, x, nambuf, 2);
    }
}

/* the cursor marks (phase 5, the fine-grained cursor): the '>' '<'
 * sit ON TOP of the 1-char separator gaps at cell_x(col)-1 and
 * cell_x(col)+colw[col] on the cursor's row - cell re-renders never
 * cover them.  The CURSOR component therefore paints ONLY the marks:
 * erase the two old gaps (data-row gap characters are plain spaces,
 * cs1.txt) and mark the two new ones.  A cell CONTENT change always
 * marks the GRID, so no cell re-render belongs here; draw_rows keeps
 * painting the marks inside the full grid paint and syncs the tracked
 * position. */
static int markCol = -1, markRow = -1;

static void marks_erase(int col, int row)
{
    int y, cx;
    if (col < 0 || row < 0) return;
    y = row_line(row);
    if (y < 0) return;
    cx = cell_x(col);
    if (cx - 1 >= 4) cchr(y, cx - 1, ' ');
    if (cx + colw[col] < cs_scrw()) cchr(y, cx + colw[col], ' ');
}

static void marks_paint(int col, int row)
{
    int y, cx;
    y = row_line(row);
    if (y < 0) return;
    cx = cell_x(col);
    /* the same guards as draw_rows' mark paint */
    if (cx - 1 >= 4 && cx - 1 < cs_scrw()) cchra(y, cx - 1, '>', CS_ATTR_REVERSE);
    if (cx + colw[col] < cs_scrw()) cchra(y, cx + colw[col], '<', CS_ATTR_REVERSE);
}

static void draw_rows(void)
{
    int i;
    int w = cs_scrw();
    /* blank the WHOLE data window first: the separator gaps, the
     * row-label gap and the lines past the last sheet row were only
     * ever wiped by the old clear(); a scroll or a short sheet left
     * ghost content there (frame-identity test, 2026-11-16) */
    for (i = 0; i < cs_win_rows(); i++)
        blank_line(line_rows + i);
    for (i = 0; i < cs_win_rows(); i++) {
        int row, y, c;
        if (i < lockRows) row = i;
        else {
            int fr = winRow >= lockRows ? winRow : lockRows;
            row = fr + (i - lockRows);
            if (row >= CS_MAXROW) break;   /* past the last row: stop */
        }
        y = row_line(row);
        if (y < 0 || y >= CS_LINES) continue;
        /* row label: "  1|", " 10|"; locked rows marked with '*' */
        {
            char lab[8];
            int r1b = row + 1;
            lab[0] = (r1b >= 100) ? (char) ('0' + r1b / 100) : ' ';
            lab[1] = (r1b >= 10) ? (char) ('0' + (r1b / 10) % 10) : ' ';
            lab[2] = (char) ('0' + r1b % 10);
            lab[3] = (row < lockRows) ? '*' : '|';
            lab[4] = '\0';
            cputn(y, 0, lab, 4);
        }
        /* cell contents: no column bars on data rows; a column is
         * drawn only when it fits entirely (real CalcStar shows no
         * clipped slivers at the right edge).  Columns LEFT of the
         * window must be SKIPPED: cell_x() positions everything at the
         * screen margin, so rendering them would smear the wide
         * columns' digits into the separator gaps (ghost digits) */
        {
            int fc = winCol >= lockCols ? winCol : lockCols;
            for (c = 0; c < CS_MAXCOL; c++) {
                char rend[CS_MAX_W + 2];
                int x;
                if (c >= lockCols && c < fc) continue;
                x = cell_x(c);
                if (x >= w) break;
                if (x + colw[c] > w) break;
                cell_render(c, row, rend, colw[c]);
                cputn(y, x, rend, colw[c]);
            }
        }
        /* current-cell markers on the separator positions; the original
         * paints them INVERTED so they stay visible over cell contents */
        if (row == curRow) {
            int cx = cell_x(curCol);
            if (cx - 1 >= 4 && cx - 1 < w) cchra(y, cx - 1, '>', CS_ATTR_REVERSE);
            if (cx + colw[curCol] < w) cchra(y, cx + colw[curCol], '<', CS_ATTR_REVERSE);
        }
    }
    /* the full paint leaves the marks exactly here (the CURSOR
     * component's fine-grained erase relies on it) */
    markCol = curCol;
    markRow = curRow;
}

/* --------------------------------------------------------------- */
static const char *justname(char j)
{
    switch (j) {
    case 'R': return "text: right justified";
    case 'C': return "text: center justified";
    case 'W': return "text: repeating";
    default:  return "text: left justified";
    }
}

static void draw_cursorline(void)
{
    char lbuf[96];
    char cb[8], curcb[8];
    int w = cs_scrw();

    blank_line(line_box);
    blank_line(line_cursor);
    blank_line(line_cursor + 1);   /* the layout's spacer row: unowned by
                                      any other component; the help pages
                                      used to ghost here without clear() */
    /* bottom border of the data window */
    cputn(line_box, 0, "   +", 4);
    dashline(line_box, 4);

    cs_coord_str(cb, (int) sizeof(cb), curCol, curRow);
    if (g_editstate == EDIT_EDITING) {
        cs_coord_str(curcb, (int) sizeof(curcb), g_entrycol, g_entryrow);
    } else
        strcpy(curcb, cb);
    /* filename box + cursor/current + entry direction: the name is
     * shown as the 10-char box wants it (basename, no extension,
     * truncated) - a long stored name used to overrun the box and
     * cut the closing bracket off the UI (user report 2026-11-14) */
    {
        char nb[16];
        cs_fname_disp(fname, nb, (int) sizeof(nb));
        sprintf(lbuf, "[%-10.10s]", nb);
    }
    cputn(line_cursor, 0, lbuf, 12);
    sprintf(lbuf, "  cursor:%6s      current:%6s     %s",
            cb, curcb, dirTB ? "T-B" : "L-R");
    cputn(line_cursor, 12, lbuf, w - 12);
}

/* is the typed contents a plain numeric literal (optionally signed,
 * digits with at most one '.')?  Those cells display their formatted
 * value in the contents field; anything else (formulas, input
 * formulas) is shown as typed. */
static int cont_is_number(const char *s)
{
    int i = 0, dig = 0, dot = 0;
    if (!s) return 0;
    if (s[0] == '+' || s[0] == '-') i = 1;
    for (; s[i]; i++) {
        if (s[i] >= '0' && s[i] <= '9') dig = 1;
        else if (s[i] == '.' && !dot) dot = 1;
        else return 0;
    }
    return dig;
}

static void draw_typecont(void)
{
    Cell *c = cs_getcell(curCol, curRow);

    blank_line(line_type);
    blank_line(line_cont);
    cputn(line_type, 0, "current||", 9);
    cputn(line_cont, 0, "data   ||", 9);
    /* type: during an entry the LIVE interpretation wins over the
     * committed cell state (manual: the user sees what the cell will
     * become - especially with the ^/" toggles mid-entry) */
    cput(line_type, 16, "type:");
    if (g_editstate == EDIT_EDITING)
        cput(line_type, 22, g_entry_num ? "numeric" : "text: left justified");
    else if (!c || c->type == CE_EMPTY)
        ; /* nothing */
    else if (c->type == CE_ALLOC)
        cput(line_type, 22, "(empty, but allocated)");
    else if (c->type == CE_TEXT)
        cput(line_type, 22, justname(c->just));
    else if (c->strres)
        cput(line_type, 22, justname(c->just));   /* derived type */
    else
        cput(line_type, 22, "numeric");
    if (c && c->formf) {
        /* manual 11.3: form-mode stop cells show "(form mode set)"
         * after the type text */
        int x = 22;
        if (g_editstate == EDIT_EDITING)
            x = 22 + (g_entry_num ? 7 : 20);
        else if (!c || c->type == CE_EMPTY)
            x = 22;
        else if (c->type == CE_ALLOC)
            x = 22 + 22;
        else if (c->type == CE_TEXT) {
            const char *jn = justname(c->just);
            x = 22 + (int) strlen(jn);
        } else
            x = 22 + 7;
        cput(line_type, x + 1, "(form mode set)");
    }
    /* contents: shows the cell as typed; plain numbers formatted */
    cput(line_cont, 12, "contents:");
    if (c && !c->iserr && c->type == CE_NUM && !showForm &&
        !csn_is_zero(&c->val) && !c->strres &&
        cont_is_number(c->cont)) {
        char buf[64];
        int prec = (c->prec >= 0) ? c->prec : colp[curCol];
        cs_fmt_num(&c->val, 20, prec, 0, 0, buf, (int) sizeof(buf));
        cput(line_cont, 22, buf);
    } else if (c && c->cont) {
        cput(line_cont, 22, c->cont);   /* formula / input formula as typed */
    }
}

/* idle state of the edit line: "                edit: " */
static void draw_editline_idle(void)
{
    int vis, off;
    blank_line(line_edit);
    cput(line_edit, 16, "edit: ");
    if (g_editstate != EDIT_EDITING || g_editlen <= 0) return;
    /* horizontal scroll: the caret is always at the buffer end, so the
     * visible window is the SUFFIX that fits the current screen width
     * (recomputed per paint - resizing re-windows the text live).  The
     * field is padded to its full width so a shrinking text leaves no
     * ghost characters at the right edge. */
    vis = cs_scrw() - EDITTEXT_X;
    if (vis < 1) vis = 1;
    off = (g_editlen > vis) ? g_editlen - vis : 0;
    cputn(line_edit, EDITTEXT_X, g_edit + off, vis);
}

/* draw an interactive prompt line (bottom row, starting at column 0)
 * with optional progress dots */
void cs_draw_prompt_text(const char *txt, const char *dots)
{
    int w = cs_scrw();
    int n = (int) strlen(txt);
    int x;
    cs_compute_layout();
    promptvis = 1;
    cs_io_move(line_prompt, 0);
    cs_io_clr_eol();
    /* a long field shows the SUFFIX that fits (the edit field's
     * scrolling rule): the caret rests at the line end, so the user
     * must see what they just typed */
    if (n < w) cput(line_prompt, 0, txt);
    else cput(line_prompt, 0, txt + (n - w));
    if (dots && dots[0])
        cput(line_prompt, n + 1, dots);
    x = n + ((dots && dots[0]) ? 1 + (int) strlen(dots) : 0);
    if (x >= w) x = w - 1;
    if (w < 4) x = 0;
    cs_io_move(line_prompt, x);
    cs_io_refresh();
}

/* the DEL key on the terminfo-poor systems (the user report,
 * 2026-11-23, the TextStar fix class): ULTRIX's terminfo lacks
 * kdch1, so the DEL key's escape sequence (ESC [ 3 ~) passes
 * through curses raw and the ESC opens whatever the caller's ESC
 * case does while the tail types out.  Call this right after the
 * ESC is caught: it peeks non-blocking (no added latency for a
 * lone ESC) and consumes ESC [ 3 ~ as the DEL key.  Returns 1 when
 * the DEL sequence was consumed (the caller runs its DEL action),
 * 0 otherwise - the peeked characters are ungetch'ed back LIFO
 * (skipping ERR) so the caller's normal ESC handling sees them
 * again. */
int cs_del_scan(void)
{
    int c1, c2, c3;
    c1 = cs_getch_nodelay();
    if (c1 < 0) return 0;
    if (c1 != '[') { cs_io_unread_key(c1); return 0; }
    c2 = cs_getch_nodelay();
    if (c2 < 0) { cs_io_unread_key(c1); return 0; }
    if (c2 != '3') { cs_io_unread_key(c2); cs_io_unread_key(c1); return 0; }
    c3 = cs_getch_nodelay();
    if (c3 < 0) { cs_io_unread_key(c2); cs_io_unread_key(c1); return 0; }
    if (c3 != '~') { cs_io_unread_key(c3); cs_io_unread_key(c2); cs_io_unread_key(c1); return 0; }
    return 1;
}

void cs_prompt_hide(void)
{
    promptvis = 0;
    lastmsg[0] = '\0';
    cs_compute_layout();
    cs_io_move(line_prompt, 0);
    cs_io_clr_eol();
    cs_io_move(line_edit, 0);
    cs_io_clr_eol();
    draw_editline_idle();
    cs_io_move(line_edit, EDITTEXT_X);   /* idle cursor rests on the edit field */
    cs_io_refresh();
}

/* passive low-memory warning (manual: "MEMORY GETTING LOW" is displayed
 * on the right side of the screen) - redrawn with every full repaint */
static void draw_memwarn(void)
{
    const char *msg = "MEMORY GETTING LOW";
    int left = CS_BUDGET - entriesUsed;
    int x;
    if (left > CS_BUDGET / 10) return;     /* only when nearly full */
    x = cs_scrw() - (int) strlen(msg);
    if (x < 60) return;
    cput(extended ? 0 : 4, x, msg);
}

static void cs_msg_text(const char *s, int attr);

/* ---------------- the paint components (phase 2 split) ----------------
 * Each component owns a screen region and blanks it before painting
 * (the clear()-removal discipline).  redraw() = all four, in the
 * historical order; the dirty-flag phase hangs its flags on exactly
 * these functions. */

/* the dirty flags live in cs.h (the phase-4 mutators in other files
 * mark through cs_touch) */
static unsigned cs_dirty;

void cs_touch(int what)
{
    cs_dirty |= (unsigned) what;
}

void cs_touch_all(void)
{
    cs_dirty = CS_D_MENU | CS_D_HEADER | CS_D_GRID | CS_D_STATUS |
               CS_D_CURSOR;
}

void cs_touch_move(int owinCol, int owinRow)
{
    if (winCol != owinCol || winRow != owinRow)
        cs_touch(CS_D_HEADER | CS_D_GRID | CS_D_CURSOR | CS_D_STATUS);
    else
        cs_touch(CS_D_CURSOR | CS_D_STATUS);
}

/* THE MOUSE CLICK NAVIGATION (the Amiga backend's CS_KEY_CLICK,
 * 2026-12-17): place the sheet cursor at a CLICKED VISIBLE cell.
 * srow/scol are SCREEN cell coordinates (the backend converted the
 * pixels); this is the INVERSE of the layout this file owns
 * (row_line/cell_x with the LIVE colw widths — the user's ;F W
 * changes are inherently obeyed; the click can never disagree with
 * what is on screen).  The menu block and the row-label margin are
 * not clickable; the blank strip right of the last fully-visible
 * column clamps to that column; the gaps between cells belong to
 * the left column.  The placement re-anchors with the Goto rules
 * (a click is always in-window, so normally no scroll fires). */
void cs_click_nav(int srow, int scol)
{
    int c, r, x, fc, fr;
    int oc = winCol, orow = winRow;

    cs_compute_layout();                /* the inverse needs the CURRENT
                                        * layout (headless: never painted) */
    if (srow < line_rows) return;       /* the menu block */
    if (scol < 5) return;               /* the row-label margin */
    {
        int d = srow - line_rows;
        if (d < lockRows) r = d;
        else {
            fr = (winRow >= lockRows) ? winRow : lockRows;
            r = fr + (d - lockRows);
            if (r >= CS_MAXROW) r = CS_MAXROW - 1;
        }
    }
    fc = (winCol >= lockCols) ? winCol : lockCols;
    x = 5;
    for (c = 0; c < CS_MAXCOL; c++)
    {
        if (c >= lockCols && c < fc) continue;
        if (x + colw[c] > CS_COLS)      /* not fully visible: the last
                                         * drawn column is the clamp */
        {
            c--;
            if (c < 0) return;
            break;
        }
        if (scol < x + colw[c] + 1) break;   /* the gap belongs left */
        x += colw[c] + 1;
    }
    if (c >= CS_MAXCOL) c = CS_MAXCOL - 1;
    curRow = r;
    curCol = c;
    cs_stay_visible();
    cs_touch_move(oc, orow);
}

static void paint_menu(void)
{
    draw_menu();
    draw_memwarn();   /* the MEMORY GETTING LOW line sits on a menu row */
}

static void paint_header(void)
{
    draw_headers();
}

static void paint_grid(void)
{
    draw_rows();
}

static void paint_status(void)
{
    /* the message row: transient messages are wiped by every repaint
     * (the old clear() did it); the STARTUP banner repaint below is
     * the exception */
    {
        char wipe[256];
        int w = cs_scrw(), k;
        if (w > (int) sizeof(wipe)) w = (int) sizeof(wipe);
        for (k = 0; k < w; k++) wipe[k] = ' ';
        cputn(CS_LINES - 1, 0, wipe, w);
    }
    draw_cursorline();
    draw_typecont();
    draw_editline_idle();
}

/* the CURSOR component (phase 5, fine-grained): a pure cursor move
 * changes NOTHING but the marks - erase the two old gaps, mark the
 * two new ones.  The old cell needs no re-render (its content is
 * untouched by the marks) and the new cell is already correct (content
 * changes mark the GRID).  Scroll moves never come here: they mark the
 * GRID too, and the full grid paint syncs the tracked position. */
static void paint_cursor(void)
{
    if (markCol != curCol || markRow != curRow) {
        marks_erase(markCol, markRow);
        markCol = curCol;
        markRow = curRow;
    }
    marks_paint(curCol, curRow);
}

/* paint the dirty components, clear the flags.  The common tail
 * (startup banner repaint, prompt-mode end, cursor placement, refresh)
 * always runs - the physical cursor must rest in the right place even
 * when the flags were already clean. */
void cs_paint(void)
{
    if (cs_dirty) {
        cs_compute_layout();
        if (cs_dirty & CS_D_MENU) paint_menu();
        if (cs_dirty & CS_D_HEADER) paint_header();
        /* a full grid paint covers the marked cells */
        if (cs_dirty & CS_D_GRID) paint_grid();
        else if (cs_dirty & CS_D_CURSOR) paint_cursor();
        if (cs_dirty & CS_D_STATUS) paint_status();
        cs_dirty = 0;
    } else {
        cs_compute_layout();
    }
    /* the last row is cleared by clear(); messages are transient: they
     * are painted by cs_msg() and vanish as soon as the next key causes
     * any repaint.  The STARTUP banner is the exception: it survives
     * repaints until the first keystroke clears it. */
    if (startmsg_on) cs_msg_text(startmsg, CS_ATTR_REVERSE);
    promptvis = 0;   /* a repaint always ends prompt mode */
    place_cursor();
    cs_io_refresh();
}

void cs_draw(void)
{
    /* NO clear() (the flicker fix, 2026-11-16): the old full erase +
     * repaint flashed a blank screen on slow terminals (the Pi test).
     * The components blank their own lines; nothing here erases. */
    cs_touch_all();
    cs_paint();
}

/* the startup banner (user request 2026-11-14): "CalcStar 1.5, ...
 * (build N)" painted inverse on the status row; it survives repaints
 * and the FIRST keystroke clears it (that key then acts normally). */
void cs_start_msg(const char *text)
{
    strncpy(startmsg, text, sizeof(startmsg) - 1);
    startmsg[sizeof(startmsg) - 1] = '\0';
    startmsg_on = 1;
    cs_msg_text(startmsg, CS_ATTR_REVERSE);
}

int cs_start_msg_active(void)
{
    return startmsg_on;
}

void cs_start_msg_clear(void)
{
    startmsg_on = 0;
    startmsg[0] = '\0';
}


/* the bounded formatter (the user's memory-safety report,
 * 2026-11-16): vsnprintf is C99, so cs_msg walks the format itself -
 * %s and %d are the only conversions the call sites use, and both
 * are length-checked.  The dependency list (ERROR: would delete
 * ref(s) at ...) can reach ~253 chars on its own, which falsified
 * the old by-analysis bound. */
static void cs_msg_vfmt(char *out, int outn, const char *fmt, va_list ap)
{
    const char *f = fmt;
    int p = 0;
    while (*f && p < outn - 1) {
        if (*f == '%') {
            f++;
            if (*f == 's' || (*f >= '0' && *f <= '9' && strchr(f, 's'))) {
                /* %s and %<width>s: the width is a minimum field
                 * width, right-justified with spaces (the
                 * ?-calculator's "=%24s" answer format - the width
                 * sites are bounded by analysis, the largest 24) */
                int w = 0;
                while (*f >= '0' && *f <= '9') w = w * 10 + (*f - '0'), f++;
                if (*f != 's') {        /* a width on a non-s: verbatim */
                    out[p++] = '%';
                    continue;           /* f already at the digit */
                }
                f++;
                {
                    const char *sv = va_arg(ap, const char *);
                    int len = 0, pad;
                    if (!sv) sv = "(null)";
                    while (sv[len]) len++;
                    pad = w > len ? w - len : 0;
                    while (pad-- > 0 && p < outn - 1) out[p++] = ' ';
                    while (*sv && p < outn - 1) out[p++] = *sv++;
                }
            } else if (*f == 'd') {
                int dv = va_arg(ap, int);
                char tmp[12];
                int ti = 0, neg = 0, k;
                f++;
                if (dv < 0) { neg = 1; dv = -dv; }
                if (dv == 0) tmp[ti++] = '0';
                while (dv > 0 && ti < 11) { tmp[ti++] = (char) ('0' + dv % 10); dv /= 10; }
                if (neg && p < outn - 1) out[p++] = '-';
                for (k = ti - 1; k >= 0 && p < outn - 1; k--)
                    out[p++] = tmp[k];
            } else if (*f == '%') {
                out[p++] = '%';
                f++;
            } else {
                out[p++] = '%';     /* an unknown conversion: verbatim */
                if (p < outn - 1) out[p++] = *f++;
            }
        } else {
            out[p++] = *f++;
        }
    }
    out[p] = '\0';
}

void cs_msg(const char *fmt, ...)
{
    va_list ap;
    promptvis = 0;
    va_start(ap, fmt);
    /* the bounded formatter (C89, no vsnprintf): the dependency-list
     * call site falsified the old by-analysis bound (the list alone
     * can reach ~253 chars) */
    cs_msg_vfmt(lastmsg, (int) sizeof(lastmsg), fmt, ap);
    va_end(ap);
    lastmsg[75] = '\0';
    cs_msg_text(lastmsg, CS_ATTR_REVERSE);
}

void cs_msg_plain(const char *fmt, ...)
{
    va_list ap;
    promptvis = 0;
    va_start(ap, fmt);
    /* the same bounded formatter: the %s arguments are bounded
     * number buffers (the =-answer); long STRING results go through
     * cs_msg_str, which copies bounded */
    cs_msg_vfmt(lastmsg, (int) sizeof(lastmsg), fmt, ap);
    va_end(ap);
    lastmsg[75] = '\0';
    cs_msg_text(lastmsg, CS_ATTR_NORMAL);
}

/* an unbounded STRING result on the message row: copied bounded
 * (the string results are only ever DISPLAYED to 75 chars) */
void cs_msg_str(const char *s)
{
    promptvis = 0;
    if (!s) s = "";
    strncpy(lastmsg, s, sizeof(lastmsg) - 1);
    lastmsg[sizeof(lastmsg) - 1] = '\0';
    lastmsg[75] = '\0';
    cs_msg_text(lastmsg, CS_ATTR_NORMAL);
}

/* the LAST message's text for the --test pins (bounded copy; the
 * message row itself is display-only) */
void cs_last_msg(char *out, int outn)
{
    int i;
    if (outn < 1) return;
    for (i = 0; lastmsg[i] && i < outn - 1; i++) out[i] = lastmsg[i];
    out[i] = '\0';
}

/* re-paint the last message AFTER a full repaint: paint_status wipes
 * the message row on every repaint, so a failure reason painted
 * before the load dialog's cs_draw() never reached the screen (the
 * long-path batch, 2026-11-22 - the old code worked around this with
 * a second, reworded message after the draw) */
void cs_msg_repaint(void)
{
    if (!lastmsg[0]) return;
    cs_msg_text(lastmsg, CS_ATTR_REVERSE);
}

/* shared paint: system messages are inverse (CalcStar behavior),
 * Evaluate answers are NOT: CalcStar shows the result plainly. The
 * terminal cursor never rests in the status bar: it belongs on the
 * edit line (idle position, or after typed text while entering) */
static void cs_msg_text(const char *s, int attr)
{
    if (cs_headless) return;   /* --test mode: no screen */
    cs_compute_layout();
    cs_io_move(line_prompt, 0);
    cs_io_clr_eol();
    cputa(line_prompt, 0, s, attr);
    place_cursor();
    cs_io_refresh();
}

int cs_get_key(void)
{
    return cs_io_read_key();
}

/* CS_KEY_RESIZE helper: the terminal was resized while waiting for a key.
 * Repaints everything at the new size and returns 1 so the caller can
 * ignore the pseudo-key and wait again.  Callers in prompt loops redraw
 * their prompt themselves (or via the next loop iteration). */
int cs_was_resize(int ch)
{
    if (ch != CS_KEY_RESIZE) return 0;
    if (promptvis) {
        promptvis = 0;
        cs_draw();
        promptvis = 1;   /* caller redraws/restores the prompt */
    } else {
        cs_draw();
    }
    return 1;
}

int cs_prompt_char(const char *pr)
{
    int ch;
    strncpy(prompttxt, pr, 76);
    prompttxt[76] = '\0';
    promptvis = 1;
    for (;;) {
        cs_draw_prompt_text(prompttxt, "");
        ch = cs_io_read_key();
        if (cs_was_resize(ch)) continue;
        break;
    }
    promptvis = 0;
    return ch;
}

int cs_prompt_yn(const char *pr)
{
    int ch;
    for (;;) {
        ch = cs_prompt_char(pr);
        if (ch == 27) return -1;
        if (ch == 'y' || ch == 'Y') return 1;
        if (ch == 'n' || ch == 'N') return 0;
    }
}

/* bounded compose: prompt text, one space, then the field text.  The
 * old sprintf(line, "%s %s", pr, buf) into a fixed char line[100]
 * overflowed once prompt + input passed ~100 bytes (the long-path
 * crash at ~56 typed characters, user report 2026-11-22). */
static void prompt_line(char *out, int outn, const char *pr, const char *txt)
{
    int n = 0, i;
    for (i = 0; pr[i] && n < outn - 1; i++) out[n++] = pr[i];
    if (n < outn - 1) out[n++] = ' ';
    for (i = 0; txt[i] && n < outn - 1; i++) out[n++] = txt[i];
    out[n] = '\0';
}

/* the plain prompt editor: dflt shows while nothing is typed, the
 * first printable keystroke replaces it.  With keepgt != 0 a '>' as
 * the FIRST keystroke instead seeds the buffer with dflt + '>' - the
 * delete-range prompts use it so the prefilled row/column survives a
 * range answer ("2>" + "5"). */
static int prompt_str_core(const char *pr, const char *dflt, char *out,
                           int maxlen, int keepgt)
{
    char buf[CS_PATHMAX + 4];
    int n, ch;
    if (maxlen < 1) maxlen = 1;
    n = 0;
    buf[0] = '\0';
    for (;;) {
        char line[CS_PATHMAX + 96];
        prompt_line(line, (int) sizeof(line), pr,
                    n ? buf : (dflt ? dflt : ""));
        cs_draw_prompt_text(line, "");
        ch = cs_io_read_key();
        if (cs_was_resize(ch)) continue;
        /* the ESC abort restores the screen at once (the user's
         * report, 2026-11-17): the prompt text used to linger on the
         * status row until the next key's repaint */
        if (cs_del_scan()) {           /* the DEL key (ESC [ 3 ~) on
                                        * the terminfo-poor systems */
            if (n > 0) buf[--n] = '\0';
            continue;
        }
        if (ch == 27) { cs_prompt_hide(); return -1; }
        if (ch == '\n' || ch == '\r' || ch == CS_KEY_ENTER) {
            promptvis = 0;
            if (n == 0 && dflt && dflt[0]) {
                strncpy(out, dflt, maxlen - 1);
                out[maxlen - 1] = '\0';
                return (int) strlen(out);
            }
            strncpy(out, buf, maxlen - 1);
            out[maxlen - 1] = '\0';
            return (int) strlen(out);
        }
        if (ch == CS_KEY_BACKSPACE || ch == 8 || ch == 127 ||
            ch == CS_KEY_DC) {
            if (n > 0) buf[--n] = '\0';
            continue;
        }
        if (ch == '>' && keepgt && n == 0 && dflt && dflt[0]) {
            /* keep the prefilled row/column as the left side */
            int i;
            for (i = 0; dflt[i] && n < maxlen - 2; i++)
                buf[n++] = dflt[i];
            if (n < maxlen - 2 && n < (int) sizeof(buf) - 2) buf[n++] = '>';
            buf[n] = '\0';
            continue;
        }
        /* typing stops at the caller's buffer edge (the answer is
         * never silently truncated at commit time) */
        if (ch >= 32 && ch < 127 &&
            n < maxlen - 1 && n < (int) sizeof(buf) - 2) {
            buf[n++] = (char) ch;
            buf[n] = '\0';
        }
    }
}

int cs_prompt_str(const char *pr, const char *dflt, char *out, int maxlen)
{
    return prompt_str_core(pr, dflt, out, maxlen, 0);
}

/* the delete-range prompt: like cs_prompt_str but a leading '>' keeps
 * the prefilled row/column (delete_cmd's R/C fields) */
int cs_prompt_range(const char *pr, const char *dflt, char *out, int maxlen)
{
    return prompt_str_core(pr, dflt, out, maxlen, 1);
}

/* helper to paint the prompt cursor position (shared by the coord and
 * plain prompt editors) */
static void prompt_edit_paint(const char *pr, const char *shown)
{
    char line[CS_PATHMAX + 96];
    prompt_line(line, (int) sizeof(line), pr, shown);
    cs_draw_prompt_text(line, "");
}

/* coordinate prompt with the "@" reference: "@" inserts the CURRENT
 * cell-cursor coordinate (the metric the referenced cell-cursor keeps
 * its place), and the cursor KEYS move the sheet cursor while the
 * prompt is up.  setmode: 1 = the field holds ONE coordinate (@
 * replaces the input), 0 = append it (range fields: "B3" then ">" then
 * @), 2 = like 0 plus a '>' as the FIRST keystroke seeds the buffer
 * with dflt + ">" (the delete From-To prompt keeps its prefilled
 * coordinate as the left side).  Everything else behaves exactly like
 * cs_prompt_str. */
int cs_prompt_coord(const char *pr, const char *dflt, char *out,
                    int maxlen, int setmode)
{
    char buf[80];
    int n, ch;
    if (maxlen < 1) maxlen = 1;
    n = 0;
    buf[0] = '\0';
    for (;;) {
        ch = -1;
        if (n)
            prompt_edit_paint(pr, buf);
        else
            prompt_edit_paint(pr, dflt ? dflt : "");
        ch = cs_io_read_key();
        if (cs_was_resize(ch)) continue;
        if (cs_del_scan()) {           /* the DEL key (ESC [ 3 ~) on
                                        * the terminfo-poor systems */
            if (n > 0) buf[--n] = '\0';
            continue;
        }
        if (ch == 27) { cs_prompt_hide(); return -1; }
        if (ch == '\n' || ch == '\r' || ch == CS_KEY_ENTER) {
            promptvis = 0;
            if (n == 0 && dflt && dflt[0]) {
                strncpy(out, dflt, maxlen - 1);
                out[maxlen - 1] = '\0';
                return (int) strlen(out);
            }
            strncpy(out, buf, maxlen - 1);
            out[maxlen - 1] = '\0';
            return (int) strlen(out);
        }
        if (ch == '@') {
            /* insert the current cursor coordinate; the cell cursor
             * stays where it is.  The rule (user-refined
             * 2026-11-19): REPLACE when the field is untouched
             * (n == 0 - the shown prefill is display-only) or in
             * the single-coordinate fields (setmode 1: the
             * documented Goto/Load-position semantics); APPEND
             * once the user modified the text (the keepgt "A1>"
             * seed, direct typing) so "A1>" + @ forms a range.  An
             * empty buffer makes the append the insert anyway. */
            char coord[10];
            cs_coord_str(coord, (int) sizeof(coord), curCol, curRow);
            if (setmode == 1 || n == 0) { buf[0] = '\0'; n = 0; }
            {
                int i;
                for (i = 0; coord[i]; i++)
                    if (n < maxlen - 2 && n < (int) sizeof(buf) - 2)
                        buf[n++] = coord[i];
                buf[n] = '\0';
            }
            continue;
        }
        if (ch == CS_KEY_UP || ch == CS_KEY_DOWN ||
            ch == CS_KEY_LEFT || ch == CS_KEY_RIGHT) {
            if (ch == CS_KEY_UP) cs_move_cursor(0, -1);
            else if (ch == CS_KEY_DOWN) cs_move_cursor(0, 1);
            else if (ch == CS_KEY_LEFT) cs_move_cursor(-1, 0);
            else cs_move_cursor(1, 0);
            cs_draw();
            continue;
        }
        if (ch == 5) { cs_move_cursor(0, -1); cs_draw(); continue; }
        if (ch == 24) { cs_move_cursor(0, 1); cs_draw(); continue; }
        if (ch == 19) { cs_move_cursor(-1, 0); cs_draw(); continue; }
        if (ch == 4) { cs_move_cursor(1, 0); cs_draw(); continue; }
        if (ch == CS_KEY_BACKSPACE || ch == 8 || ch == 127 ||
            ch == CS_KEY_DC) {
            if (n > 0) buf[--n] = '\0';
            continue;
        }
        if (ch == '>' && setmode == 2 && n == 0 && dflt && dflt[0]) {
            /* keep the prefilled coordinate as the left side */
            int i;
            for (i = 0; dflt[i] && n < maxlen - 2; i++)
                buf[n++] = dflt[i];
            if (n < maxlen - 2 && n < (int) sizeof(buf) - 2) buf[n++] = '>';
            buf[n] = '\0';
            continue;
        }
        if (ch >= 32 && ch < 127 &&
            n < maxlen - 1 && n < (int) sizeof(buf) - 2) {
            buf[n++] = (char) ch;
            buf[n] = '\0';
        }
    }
}

/* the wanted input mode while nested code runs (the recalculation
 * driver switches the keyboard to non-blocking for its ESC polls and
 * restores the previous state afterwards; cs_poll_escape must restore
 * THE WANTED MODE, not blocking - it runs inside the driver's passes) */

void cs_kb_nodelay_set(int on)
{
    cs_io_nodelay(on);
}

/* poll for an ESC keystroke: non-blocking read, 1 = ESC seen, else 0.
 * Used by the side-effect statement machinery for the user interrupt.
 * A key that is NOT ESC is pushed back: the poll must not consume user
 * input - during a fast paste the queued keystrokes belong to the
 * stream after the evaluation (a hard read once ate the cursor moves
 * between the machinery commits, user report 2026-11-13). */
int cs_poll_escape(void)
{
    /* the ESC scan: an ESC anywhere in the queue (the old
     * consume-and-repoll cycled a stray key at the front forever -
     * the Amiga report; see io_curses.c's cs_io_scan_esc) */
    return cs_io_scan_esc();
}

/* non-blocking read: the next queued key, or ERR when none.  Restores
 * the wanted (driver) nodelay mode afterwards, like cs_poll_escape. */
int cs_getch_nodelay(void)
{
    return cs_io_peek_key();        /* -1 = no key queued */
}

/* 1 = a keystroke is already queued: the caller can skip an expensive
 * repaint and batch it until the input drains (a fast paste would
 * otherwise overflow the tty buffer and DROP bytes - the per-key full
 * redraw cannot keep up). */

int cs_input_pending(void)
{
    int ch = cs_getch_nodelay();
    if (ch < 0) return 0;
    cs_io_unread_key(ch);
    return 1;
}

/* position the physical (blinking) terminal cursor.  It always rests at
 * the bottom of the screen: while typing, just after the entry text; on
 * the "edit: " field when idle -- never inside the cell area. */
static void place_cursor(void)
{
    int x, vis, off;

    if (promptvis) return;   /* prompt routines position it themselves */
    if (g_editstate == EDIT_EDITING) {
        /* same window as draw_editline_idle: the caret sits after the
         * visible suffix of the entry text (any screen width) */
        vis = cs_scrw() - EDITTEXT_X;
        if (vis < 1) vis = 1;
        off = (g_editlen > vis) ? g_editlen - vis : 0;
        x = EDITTEXT_X + (g_editlen - off);
        if (x > cs_scrw() - 1) x = cs_scrw() - 1;
        cs_io_move(line_edit, x);
        return;
    }
    cs_io_move(line_edit, EDITTEXT_X);
}
