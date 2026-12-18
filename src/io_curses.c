/* io_curses.c - CalcStar's I/O backend: curses.
 *
 * The ONE file in the codebase that knows curses exists.  It
 * implements the terminal-independent cs_io_ surface declared in
 * cs.h (terminal lifecycle, positioned output, attributes, the
 * translated key codes, the pushback) on top of curses - ncurses on
 * UNIX/macOS/Linux, PDCurses on DOS and Windows, DEC cursesX on
 * ULTRIX.  A backend for a curses-less target is a sibling file
 * (io_vms.c on OpenVMS/SMG) implementing the same cs_io_ surface;
 * the Makefile picks one per target.  The core never includes
 * curses.h and never sees a WINDOW, a chtype, a KEY_* code or an
 * A_* attribute (the modularize/iobackend split, 2026-12-13; the
 * TextStar pattern).
 *
 * The pushback: cs_io_unread_key stores TRANSLATED codes on an
 * app-level ring with true LIFO semantics, and cs_io_read_key /
 * cs_io_peek_key drain the ring FIRST - untranslated (a stored code
 * is already in OUR key space; running it through the curses
 * translation again would alias: curses KEY_DOWN == our
 * CS_KEY_LEFT).  On ULTRIX this ring REPLACES ungetch entirely -
 * libcursesX does not implement it (the 2026-11-30 report).
 *
 * The geometry: the backend keeps CS_COLS/CS_LINES current (at init
 * and on every key read, which is where a resize surfaces). */

#include "cs.h"
#ifdef ULTRIX
#include <cursesX.h>
#else
#include <curses.h>
#endif

#ifdef ULTRIX
/* DEC's cursesX.h declares almost nothing: initscr/newwin/subwin/
 * newpad, longname/erasechar/killchar, wgetch/newterm - plus macros.
 * Everything else this backend calls is prototyped here - except
 * curs_set, which cursesX does not IMPLEMENT either (the 2026-11-30
 * link report): this file carries the documented no-op shim. */
extern int beep (void);
extern int delwin (WINDOW *);
extern int endwin (void);
extern int idlok (WINDOW *, int);
extern int keypad (WINDOW *, int);
extern int nodelay (WINDOW *, int);
extern int noecho (void);
extern int nonl (void);
extern int overwrite (WINDOW *, WINDOW *);
extern int raw (void);
extern int touchwin (WINDOW *);
extern int waddch (WINDOW *, chtype);
extern int waddstr (WINDOW *, char *);
extern int wattroff (WINDOW *, int);
extern int wattron (WINDOW *, int);
extern int wattrset (WINDOW *, int);
extern int wclear (WINDOW *);
extern int wclrtoeol (WINDOW *);
extern int wdeleteln (WINDOW *);
extern int werase (WINDOW *);
extern int winsertln (WINDOW *);
extern int wmove (WINDOW *, int, int);
extern int wrefresh (WINDOW *);

/* the documented no-op: DEC's curses has no cursor-visibility
 * control - the hardware cursor stays visible (the 1982 look) */
int curs_set(int vis)
{
    (void) vis;
    return OK;
}
#endif

int CS_COLS = 80, CS_LINES = 24;

/* the input mode (the persistent nodelay state - the recalc driver
 * brackets its loop with it; the peek restores it) */
static int io_nodelay_on = 0;

/* the pushback ring (translated codes, LIFO) */
#define IO_RING 32
static int io_ring[IO_RING];
static int io_ring_n = 0;

static int attr_map(int a)
{
    return (a == CS_ATTR_REVERSE) ? A_REVERSE : A_NORMAL;
}

static int key_map(int k)
{
    switch (k) {
    case KEY_DOWN:      return CS_KEY_DOWN;
    case KEY_UP:        return CS_KEY_UP;
    case KEY_LEFT:      return CS_KEY_LEFT;
    case KEY_RIGHT:     return CS_KEY_RIGHT;
    case KEY_ENTER:     return CS_KEY_ENTER;
#ifdef KEY_BACKSPACE
    case KEY_BACKSPACE: return CS_KEY_BACKSPACE;
#endif
#ifdef KEY_DC
    case KEY_DC:        return CS_KEY_DC;
#endif
#ifdef KEY_RESIZE
    case KEY_RESIZE:    return CS_KEY_RESIZE;
#endif
    }
    return k;           /* ASCII passes through untranslated */
}

void cs_io_init(void)
{
    initscr();
    raw();
    noecho();
    nonl();
    keypad(stdscr, TRUE);
    if (curs_set(2) == ERR) curs_set(1); /* blink, else just visible */
    CS_COLS = COLS;
    CS_LINES = LINES;
}

void cs_io_done(void)
{
    endwin();
}

void cs_io_move(int y, int x)
{
    move(y, x);
}

void cs_io_putc_attr(int y, int x, int ch, int attr)
{
    if (y < 0 || y >= CS_LINES || x < 0 || x >= CS_COLS) return;
    mvaddch(y, x, (chtype) (unsigned char) ch | attr_map(attr));
}

void cs_io_puts_attr(int y, int x, const char *s, int n, int attr)
{
    if (y < 0 || y >= CS_LINES || x < 0 || x >= CS_COLS || n <= 0) return;
    if (n > CS_COLS - x) n = CS_COLS - x;   /* clip at the right edge */
    if (n <= 0) return;
#ifdef ULTRIX
    /* cursesX's function set is the ancient one - mvaddnstr's
     * presence is unverified there: the per-char path (the
     * pre-perf behavior; ULTRIX is not the performance target) */
    while (n-- > 0)
        mvaddch(y, x++, (chtype) (unsigned char) *s++ | attr_map(attr));
#else
    if (attr == CS_ATTR_NORMAL) {
        mvaddnstr(y, x, (char *) s, n);
    } else {
        attron(attr_map(attr));
        mvaddnstr(y, x, (char *) s, n);
        attroff(attr_map(attr));
    }
#endif
}

void cs_io_puts(int y, int x, const char *s)
{
    if (y < 0 || y >= CS_LINES) return;
    if (x < 0 || x >= CS_COLS) return;
    mvaddstr(y, x, (char *) s);
}

void cs_io_clr_eol(void)
{
    clrtoeol();
}

void cs_io_clear(void)
{
    clear();
}

void cs_io_refresh(void)
{
    refresh();
}

void cs_io_nodelay(int on)
{
    io_nodelay_on = on;
    nodelay(stdscr, on);
}

/* blocking, translated; the ring drains first (untranslated) */
int cs_io_read_key(void)
{
    int ch;
    if (io_ring_n > 0) return io_ring[--io_ring_n];
    ch = getch();
    CS_COLS = COLS;
    CS_LINES = LINES;
    return key_map(ch);
}

/* non-blocking: the next queued key or -1; restores the wanted mode */
int cs_io_peek_key(void)
{
    int ch;
    if (io_ring_n > 0) return io_ring[--io_ring_n];
    nodelay(stdscr, TRUE);
    ch = getch();
    nodelay(stdscr, io_nodelay_on);
    CS_COLS = COLS;
    CS_LINES = LINES;
    if (ch == ERR) return -1;
    return key_map(ch);
}

/* the last mouse click's cell (never set on this backend) */
void cs_io_last_click(int *row, int *col)
{
    *row = -1;
    *col = -1;
}

/* push a TRANSLATED code back (LIFO) */
void cs_io_unread_key(int k)
{
    if (io_ring_n >= IO_RING) return;
    io_ring[io_ring_n++] = k;
}

/* THE ESC SCAN (the settle-loop / cs_poll_escape primitive): drain
 * the queue non-blockingly; if an ESC is queued ANYWHERE, consume it
 * and everything before it (the strays were typed into a running
 * machine - the interrupt is the final intent) and return 1;
 * otherwise return 0 with the queue UNTOUCHED (the typed-ahead keys
 * stay queued and act when the machine settles - the documented
 * promise).
 *
 * WHY: the old per-pass poll consumed one key and re-pushed it with
 * ungetch - the LIFO re-push put it at the FRONT of the queue, so a
 * stray key pressed during a run CYCLED at the front forever and
 * the ESC behind it was never seen (the user's Amiga report; the
 * shape predated the io-backend - it was in the old ungetch loop). */
int cs_io_scan_esc(void)
{
    int buf[64];
    int n = 0, i, found;

    /* the headless/uninitialized guard (the uniform discipline;
     * ncurses tolerates a NULL stdscr by luck - the VMS backend's
     * GetMsg dereference shows why the guard must not rely on it) */
    if (!stdscr) return 0;
    while (io_ring_n > 0 && n < (int) (sizeof (buf) / sizeof (buf[0])))
        buf[n++] = io_ring[--io_ring_n];
    nodelay(stdscr, TRUE);
    while (n < (int) (sizeof (buf) / sizeof (buf[0])))
    {
        int ch = getch();
        if (ch == ERR) break;
        buf[n++] = key_map(ch);
    }
    nodelay(stdscr, io_nodelay_on);
    found = 0;
    for (i = 0; i < n; i++)
        if (buf[i] == 27) { found = 1; break; }
    if (!found)
    {
        /* re-push in REVERSE: the LIFO ring restores the front order */
        for (i = n - 1; i >= 0; i--)
            if (io_ring_n < IO_RING) io_ring[io_ring_n++] = buf[i];
        return 0;
    }
    /* the keys AFTER the ESC stay queued in order (reverse-push) */
    for (i = n - 1; i > 0; i--)
        if (buf[i] != 27 && io_ring_n < IO_RING)
            io_ring[io_ring_n++] = buf[i];
        else if (buf[i] == 27) break;
    return 1;
}
