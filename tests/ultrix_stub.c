/* tests/ultrix_stub.c - the no-op IMPLEMENTATION of the stub cursesX
 * API (tests/ultrix_stub.h): the second local ULTRIX gate LINKS the
 * whole app against this stub + the app's own ULTRIX shims (screen.c:
 * ungetch, curs_set, cs_ulx_getch) - the gate the 2026-11-22 batch
 * never ran, which is exactly why the missing ungetch/curs_set
 * survived until the user's real ULTRIX link (2026-11-30 report).
 * The stub provides every cursesX symbol the app references; if the
 * link succeeds, nothing else is undefined on ULTRIX. */
#include "cursesX.h"
#include "cs.h"

WINDOW *stdscr;
int LINES = 24, COLS = 80;

static WINDOW one_window;
static char stub_buf[64];

WINDOW *initscr (void) { return &one_window; }
WINDOW *newwin (int a, int b, int c, int d) { (void) a; (void) b; (void) c; (void) d; return &one_window; }
WINDOW *subwin (WINDOW *w, int a, int b, int c, int d) { (void) a; (void) b; (void) c; (void) d; return w; }
int wgetch (WINDOW *w) { (void) w; return ERR; }
int nodelay (WINDOW *w, int on) { (void) w; (void) on; return OK; }
int keypad (WINDOW *w, int on) { (void) w; (void) on; return OK; }
int noecho (void) { return OK; }
int nonl (void) { return OK; }
int raw (void) { return OK; }
int beep (void) { return OK; }
int endwin (void) { return OK; }
int delwin (WINDOW *w) { (void) w; return OK; }
int idlok (WINDOW *w, int on) { (void) w; (void) on; return OK; }
int mvwprintw (WINDOW *w, int y, int x, ...) { (void) w; (void) y; (void) x; return OK; }
int overwrite (WINDOW *a, WINDOW *b) { (void) b; return a != 0 ? OK : ERR; }
int touchwin (WINDOW *w) { (void) w; return OK; }
int waddch (WINDOW *w, chtype c) { (void) w; (void) c; return OK; }
int waddstr (WINDOW *w, char *s) { (void) w; (void) s; return OK; }
int wattroff (WINDOW *w, int a) { (void) w; (void) a; return OK; }
int wattron (WINDOW *w, int a) { (void) w; (void) a; return OK; }
int wattrset (WINDOW *w, int a) { (void) w; (void) a; return OK; }
int wclear (WINDOW *w) { (void) w; return OK; }
int wclrtoeol (WINDOW *w) { (void) w; return OK; }
int wdelch (WINDOW *w) { (void) w; return OK; }
int wdeleteln (WINDOW *w) { (void) w; return OK; }
int werase (WINDOW *w) { (void) w; return OK; }
int winsertln (WINDOW *w) { (void) w; return OK; }
int wmove (WINDOW *w, int y, int x) { (void) w; (void) y; (void) x; return OK; }
int wrefresh (WINDOW *w) { (void) w; return OK; }
char *longname (void) { stub_buf[0] = '\0'; return stub_buf; }
char erasechar (void) { return '\b'; }
char killchar (void) { return 21; }
