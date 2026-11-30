/* tests/cursesX.h - a minimal cursesX.h STAND-IN for the two local
 * ULTRIX gates (the compile check and the stub-LINK check).  The real
 * cursesX.h needs <termio.h>, which exists only on ULTRIX, so the
 * local verification uses this stub - built to the REAL header's
 * shape as documented in AGENTS.md (2026-11-22):
 *   - the stdscr forms are MACROS (getch/move/clear/clrtoeol/
 *     refresh/erase/mvaddch/mvaddstr/attron/attroff/attrset) - cs.h
 *     declares none of them, and its getch REdefinition relies on
 *     the macro being there;
 *   - the real header declares initscr/newwin/subwin/newpad/longname/
 *     erasechar/killchar/wgetch/newterm ITSELF - mirrored here (and
 *     ONLY here: every other function comes from cs.h's declaration
 *     block, which is exactly the composition on ULTRIX);
 *   - KEY_RESIZE does NOT exist (cs.h's guards handle it);
 *   - ungetch/curs_set are NOT here - libcursesX lacks them (the user
 *     report 2026-11-30); the app's ULTRIX shims in screen.c define
 *     them, and the stub-LINK check proves the link resolves.
 * NOT shipped, NOT used on ULTRIX - the real header is. */
#ifndef ULTRIX_STUB_H
#define ULTRIX_STUB_H

typedef struct { int dummy; } WINDOW;
typedef unsigned long chtype;

extern WINDOW *stdscr;
extern int LINES, COLS;   /* the real header declares them (line 107) */

/* the attribute constants - the real header's values (lines 265-277) */
#define A_STANDOUT  0x00010000
#define A_UNDERLINE 0x00020000
#define A_REVERSE   0x00040000
#define A_BLINK     0x00080000
#define A_DIM       0x00100000
#define A_BOLD      0x00200000
#define A_NORMAL    0x00000000

#define OK    0
#define ERR   (-1)
#define TRUE  1
#define FALSE 0

/* the KEY_* constants the app uses (KEY_RESIZE deliberately absent) */
#define KEY_DOWN      0402
#define KEY_UP        0403
#define KEY_LEFT      0404
#define KEY_RIGHT     0405
#define KEY_DC        0512
#define KEY_BACKSPACE 0407
#define KEY_ENTER     0521

/* the stdscr forms as MACROS - the real header's shape */
#define getch()      wgetch(stdscr)
#define move(y,x)    wmove(stdscr,y,x)
#define clear()      wclear(stdscr)
#define erase()      werase(stdscr)
#define clrtoeol()   wclrtoeol(stdscr)
#define refresh()    wrefresh(stdscr)
#define attron(a)    wattron(stdscr,a)
#define attroff(a)   wattroff(stdscr,a)
#define attrset(a)   wattrset(stdscr,a)
#define mvaddch(y,x,c) (move(y,x), waddch(stdscr,c))
#define mvaddstr(y,x,s) (move(y,x), waddstr(stdscr,s))
#define addch(c)     waddch(stdscr,c)
#define addstr(s)    waddstr(stdscr,s)

/* the functions the REAL cursesX.h declares itself */
extern WINDOW *initscr (void);
extern WINDOW *newwin (int, int, int, int);
extern WINDOW *subwin (WINDOW *, int, int, int, int);
extern int wgetch (WINDOW *);
extern char *longname (void);
extern char erasechar (void);
extern char killchar (void);

#endif
