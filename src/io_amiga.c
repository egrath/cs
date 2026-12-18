/* #######################################################################
 * io_amiga.c - CalcStar I/O backend: AmigaOS 2.0+ (V36) Intuition.
 * purpose:
 *     The Amiga sibling of io_curses.c / io_vms.c: the whole cs_io_
 *     surface from cs.h, rendered on ONE custom Intuition screen -
 *     the same architecture as the sister project TextStar's
 *     io_amiga.c (hardware-proven on the A1200), REDUCED to
 *     CalcStar's shape: one fullscreen cell grid, two attributes
 *     (normal / reverse = the pen swap - no soft styles), no menu
 *     strip, no prompt overlay, no cell shadow (CalcStar's paint
 *     model repaints its own regions - the backend stays a dumb
 *     cell canvas with a dirty band).
 * notes:
 *     THE VIRTUAL-SCREEN MODEL (TextStar's, kept): all drawing
 *     lands on an offscreen backing bitmap (a layer-less RastPort -
 *     the per-call layer locking of the window RastPort is the slow
 *     path on a 68000); the physical window receives ONE
 *     BltBitMapRastPort per cs_io_refresh, over the dirty ROW BAND
 *     the paints record (the intermediate states never reach the
 *     display).  The RUN COLLECTOR (TextStar's, kept): the core
 *     paints cell by cell; consecutive same-attribute cells at
 *     contiguous columns collect into a pending run and issue ONE
 *     Text() per run at the flush points - a C-file line becomes
 *     1-2 graphics calls instead of 40-80 (their measured ~30x).
 *
 *     THE INPUT CURSOR.  A custom screen has no terminal cursor,
 *     so the cursor is DRAWN: a COMPLEMENT cell (an XOR'd 8x8 block
 *     on the window's RastPort) at the position cs_io_move tracked -
 *     TextStar's "complement-cell cursor" checklist item.  It is
 *     off-and-on around every blit (the off at the OLD drawn cell,
 *     the on at the new), so it follows the core's place_cursor
 *     contract: the idle edit: field, the ; command prompt, the
 *     verify questions.  Steady, the curs_set(1) equivalent.
 *
 *     INPUT.  IDCMP_RAWKEY + MapRawKey() (keymap.library V36): the
 *     fixed raw codes map straight to CS_KEY_* (the cursor keys
 *     0x4C/0x4D/0x4F/0x4E, Backspace 0x41, Return 0x44, the
 *     numeric Enter 0x43, Escape 0x45, Del 0x46 = CS_KEY_DC),
 *     everything else through MapRawKey (a Ctrl+letter maps to
 *     0x01-0x1A; a dead-key or Alt combo can map to several bytes:
 *     all of them queue).  Key-up events are replied and DISCARDED
 *     (TextStar's lesson: a key-up sitting in the port made the
 *     coalescing check see phantom input).  The peek CONSUMES (the
 *     io_vms/curses contract; the callers unread what they keep).
 *
 *     THE STACK: the vbcc startup reads __stack (defined below,
 *     32768) and grows the process stack itself - no "stack N"
 *     command needed (the parser recursion wants ~24 KB).
 *
 *     THE BUILD (cross, on the UNIX host - vbcc + the NDK 3.9):
 *         make -f Makefile.amiga
 *     (TESTS.OBJ compiles at -O0 there: the 4000-line run_tests
 *     chokes optimizing compilers - the DEC C 6.4 lesson, applied
 *     pre-emptively.)  THE VERIFY CHECKLIST (the first Amiga pass):
 *     - Ctrl+letter maps through MapRawKey to 0x01-0x1A (the
 *       ^S/^E/^X/^D/^Z movement set, ^Q/^B/^U/^W/^T/^R commands)
 *     - the pen-swap reverse reads on the target's topaz
 *     - the cursor marks ('>' '<' inverse cells)
 *     - PAL (640x256 = 80x32) vs NTSC (640x200 = 80x25) geometry
 *     - DisplayBeep as the bell (unused by the core today)
 *     - a big ;R (the settle loop's repaint path) under the stack
 *     - the CSD/CSV save/load round trip on an AmigaDOS volume
 * ####################################################################### */

#include <stdlib.h>
#include "stddef.h"
#include "cs.h"

#ifdef AMIGA

/* THE STACK (the user's verified vbcc mechanism, 2026-12-17): the
 * startup code reads this symbol and grows the process stack - no
 * "stack N" command needed at launch.  The parser recursion wants
 * ~24 KB; 32768 is comfortable. */
size_t __stack = 65536;

#include <string.h>
#include <exec/types.h>
#include <exec/ports.h>
#include <exec/lists.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <intuition/intuition.h>
#include <intuition/screens.h>
#include <graphics/gfx.h>
#include <graphics/rastport.h>
#include <graphics/text.h>
#include <devices/inputevent.h>
#include <devices/keymap.h>
#include <exec/avl.h>                   /* NDK 3.9 gap: the inline exec
                                         * header's AVL section needs it */
#include <inline/exec_protos.h>
#include <inline/dos_protos.h>
#include <intuition/classusr.h>         /* NDK 3.9 gap: Msg for the inline
                                         * intuition header's gadget part */
#include <inline/intuition_protos.h>
#include <inline/graphics_protos.h>
#include <inline/keymap_protos.h>

/* The library bases (the NDK's global-base convention): the proto
 * headers declare them as externs with these exact types; these are
 * the DEFINITIONS - EXCEPT DOSBase: the vbcc startup already defines
 * (and opens) it for the C library, so this file only USES it. */
struct IntuitionBase *IntuitionBase;
struct GfxBase *GfxBase;
struct Library *KeymapBase;
extern struct ExecBase *SysBase;        /* the vbcc startup defines it */
extern struct DosLibrary *DOSBase;      /* ditto: the inline dos protos'
                                         * Printf needs the declaration */

static struct Screen *the_screen;
static struct Window *the_window;
static struct RastPort *rp;             /* the BLIT TARGET only */
static struct BitMap *obm;              /* the offscreen backing plane */
static struct RastPort orp;             /* the drawing rastport */
static int obm_w, obm_h;                /* FreeRaster's exact sizes */
static struct TextFont *the_font;       /* topaz 8, a ROM font */
static struct TextAttr topaz = { "topaz.font", 8, FS_NORMAL, FPF_ROMFONT };

static int term_ok = 0;

/* the tracked cursor: crow/ccol = where the core put it; the DRAWN
 * complement block's position is tracked separately (the off must
 * XOR the OLD cell, the on the NEW one) */
static int crow, ccol;
static int cur_row, cur_col, cur_on = 0;

/* the dirty ROW BAND: the paints record the touched pixel rows; the
 * blit copies only the band (TextStar's the_touch_rows pattern) */
static long blit_y1 = 0x7FFFFFFF, blit_y2 = -1;

/* THE RUN COLLECTOR (TextStar's, kept): consecutive same-attribute
 * cells at contiguous columns batch into one Move+Text at the flush */
static char pend_buf[256];
static int pend_attr;
static int pend_n;
static int pend_row;                    /* the run's start cell */
static int pend_col;
static int pend_live = 0;

/* the input: the KEY FIFO (the translation's multi-byte output) +
 * the unread LIFO on top (the io_vms/curses contract) */
static int fifo[32];
static int fifo_n, fifo_head;
static int pushed[8];
static int npush = 0;
/* THE MOUSE CLICK (the user's navigation request, 2026-12-17): a
 * LEFT button down at MouseX/MouseY converts to CELL coordinates
 * (the topaz metrics) and queues the CS_KEY_CLICK pseudo-key; the
 * core's cs_click_nav reads the cell via cs_io_last_click and
 * places the sheet cursor there (the width-aware inverse of its
 * own layout).  The right button stays the menu strip. */
static int click_row = -1, click_col = -1;

/* THE SCREEN-BAR MENUS (the classic Intuition strip, the user's
 * spec 2026-12-17): the picked item INJECTS its key sequence into
 * the backend's fifo - "just as if the user typed the keys" (the
 * TextStar menu machinery, minus the separator/About sentinels:
 * CalcStar's four menus are all real items). */
struct menudata {
    char        *label;
    char        *shortcut;
    int         nkeys;
    unsigned char keys[2];
};

static struct menudata menu_file[] = {
    { "Help",   ";h", 2, { ';', 'h' } },
    { "Load",   ";l", 2, { ';', 'l' } },
    { "Merge",  ";m", 2, { ';', 'm' } },
    { "Save",   ";s", 2, { ';', 's' } },
    { "Print",  ";p", 2, { ';', 'p' } },
    { "Space",  ";?", 2, { ';', '?' } },
    { "Quit",   ";q", 2, { ';', 'q' } },
    { NULL, NULL, 0, { 0, 0 } }
};
static struct menudata menu_view[] = {
    { "Extend", ";*", 2, { ';', '*' } },
    { "Lock",   ";=", 2, { ';', '=' } },
    { NULL, NULL, 0, { 0, 0 } }
};
static struct menudata menu_commands[] = {
    { "Auto",   ";a", 2, { ';', 'a' } },
    { "Copy",   ";c", 2, { ';', 'c' } },
    { "Delete", ";d", 2, { ';', 'd' } },
    { "Edge",   ";e", 2, { ';', 'e' } },
    { "Format", ";f", 2, { ';', 'f' } },
    { "Insert", ";i", 2, { ';', 'i' } },
    { "Order",  ";o", 2, { ';', 'o' } },
    { "Recalc", ";r", 2, { ';', 'r' } },
    { "What",   ";w", 2, { ';', 'w' } },
    { "Go",     ";g", 2, { ';', 'g' } },
    { "Sort",   ";#", 2, { ';', '#' } },
    { NULL, NULL, 0, { 0, 0 } }
};
static struct menudata menu_misc[] = {
    { "Insert",             ";i", 2, { ';', 'i' } },
    { "Cursor Position",    "@",  1, { '@' } },
    { "Data Toggle",        "^",  1, { '^' } },
    { "Cancel",             "ESC", 1, { 27 } },
    { NULL, NULL, 0, { 0, 0 } }
};
static char *menu_titles[4] = { "File  ", "View  ", "Commands  ",
    "Misc  " };
static struct menudata *menu_items[4] = { menu_file, menu_view,
    menu_commands, menu_misc };
#define MENU_COUNT  4
#define ITEM_MAX    11      /* the Commands menu's size */

static struct Menu    the_menus[MENU_COUNT];
static struct MenuItem the_mitems[MENU_COUNT][ITEM_MAX];
static struct IntuiText the_mtexts[MENU_COUNT][ITEM_MAX][2];

int CS_COLS = 80, CS_LINES = 24;

#ifdef CS_AMIGA_TRACE
/* the ESC-trace instrument (the ESC-does-not-interrupt hunt): every
 * pump message, every translate result, every read/peek return is
 * appended to cs_trace.log when built with -DCS_AMIGA_TRACE.
 * Absent from the normal build. */
#include <stdio.h>
#include <stdarg.h>
static FILE *trc = NULL;
static void trc_log(const char *fmt, ...)
{
    va_list ap;
    if (trc == NULL) trc = fopen("cs_trace.log", "a");
    if (trc == NULL) return;
    va_start(ap, fmt);
    vfprintf(trc, fmt, ap);
    va_end(ap);
    fflush(trc);
}
#define TRC trc_log
#else
static void trc_log(const char *fmt, ...) { fmt = fmt; }
#define TRC trc_log
#endif

static void build_menus (void);

static void the_fatal (char *why);
static void the_geometry (void);
static void the_blit (int sync);
static void run_flush (void);
static void fifo_push (int k);
static void the_pump (int block);
static void the_translate (UWORD code, ULONG qual,
    struct InputEvent *ie);

/* ---- the fatal path: the teardown, the message, exit ---- */

static void the_fatal (char *why)
{
    cs_io_done ();
    Printf ("CalcStar: cannot set up the display (%s)\n",
        (LONG) why);
    exit (5);
}

/* ---- the geometry: the font's cell metrics are the truth ---- */

static void the_geometry (void)
{
    CS_COLS = the_window->Width / the_font->tf_XSize;
    CS_LINES = the_window->Height / the_font->tf_YSize;
    crow = 0; ccol = 0;
}

/* ---- the run collector + the blit ---- */

/* the pen half of TextStar's the_style (the soft-style half is not
 * needed: CalcStar has two attributes): the ink set per run flush -
 * the init's blank fill leaves the APen at the BACKGROUND pen, and
 * text drawn without the ink set is invisible (the first Amiga
 * pass's empty screen!) */
static void the_style (int attr)
{
    if (attr == CS_ATTR_REVERSE)
    {
        SetAPen (&orp, 3);              /* bright text on highlight */
        SetBPen (&orp, 2);
    }
    else
    {
        SetAPen (&orp, 1);              /* the dark ink on the board */
        SetBPen (&orp, 0);
    }
    SetDrMd (&orp, JAM2);
}

static void run_flush (void)
{
    long x, y;

    if (!pend_live) return;
    pend_live = 0;
    if (!term_ok || pend_n == 0) return;
    the_style (pend_attr);
    x = (long) (pend_col * the_font->tf_XSize);
    y = (long) (pend_row * the_font->tf_YSize
        + the_font->tf_Baseline);
    Move (&orp, x, y);
    Text (&orp, pend_buf, (long) pend_n);
}

/* the complement-cell cursor (TextStar's checklist item): the
 * INPUT cursor - the idle edit: field, the ; command prompt, the
 * verify questions - drawn as an XOR'd cell on the WINDOW rastport
 * (the backing bitmap stays cursor-free: the re-exposure repair
 * restores the imagery and the cursor comes back with the next
 * blit).  Steady, the curs_set(1) "just visible" equivalent. */
static void cursor_xor (int row, int col)
{
    long x, y;

    if (row < 0 || row >= CS_LINES) return;
    if (col < 0 || col >= CS_COLS) return;
    x = (long) (col * the_font->tf_XSize);
    y = (long) (row * the_font->tf_YSize);
    SetDrMd (rp, COMPLEMENT);
    RectFill (rp, x, y, x + the_font->tf_XSize - 1,
        y + the_font->tf_YSize - 1);
    SetDrMd (rp, JAM2);
}

static void the_blit (int sync)
{
    run_flush ();
    if (!term_ok || obm == NULL) return;
    if (fifo_n > 0 && !sync)
    {
        return;                         /* a burst in progress: coalesce */
    }
    if (cur_on)
    {
        cursor_xor (cur_row, cur_col);  /* the OLD drawn cell off */
        cur_on = 0;
    }
    if (blit_y1 <= blit_y2)
    {
        BltBitMapRastPort (obm, 0, blit_y1, rp, 0, blit_y1,
            (long) the_window->Width,
            blit_y2 - blit_y1 + 1, 0xC0);
        blit_y1 = 0x7FFFFFFF;           /* the band is spent */
        blit_y2 = -1;
    }
    cursor_xor (crow, ccol);            /* the NEW tracked cell on */
    cur_row = crow; cur_col = ccol;
    cur_on = 1;
}

/* the paints record the touched pixel rows */
static void the_touch_rows (long y1, long y2)
{
    if (y1 < blit_y1) blit_y1 = y1;
    if (y2 > blit_y2) blit_y2 = y2;
}

/* append cells to the pending run: a flush happens at every
 * non-contiguous moment (a different row, column, or attribute) */
static void paint (int y, int x, const char *s, int len, int attr)
{
    int i;

    if (!term_ok) { TRC ("paint: headless\n"); return; }
    if (y < 0 || y >= CS_LINES) return;
    for (i = 0; i < len; i++)
    {
        if (x + i >= CS_COLS) break;
        if (pend_live && (pend_attr != attr ||
            pend_row != y || pend_col + pend_n != x + i))
        {
            run_flush ();
        }
        if (!pend_live)
        {
            pend_attr = attr;
            pend_row = y;
            pend_col = x + i;
            pend_n = 0;
            pend_live = 1;
        }
        pend_buf[pend_n++] = s[i];
        the_touch_rows ((long) (y * the_font->tf_YSize),
            (long) (y * the_font->tf_YSize
                + the_font->tf_YSize - 1));
    }
}

/* compose the menu strip from the data tables: each pull-down's
 * width from its widest label+shortcut row, each item's select box
 * with the two-element IntuiText chain (the label left-aligned, the
 * shortcut right-aligned), the titles laid out with the running-
 * LeftEdge idiom - then SetMenuStrip (the strip renders in the
 * screen's title bar; the bar stays draggable).  Topaz is
 * monospaced: the pixel widths are the character counts times
 * tf_XSize.  Re-runnable: the structs are static and re-filled. */
static void build_menus (void)
{
    int m, i, wpx, itemh;
    struct MenuItem *items;
    struct IntuiText *texts;

    itemh = the_font->tf_YSize + 2;     /* the item box's vertical pad */
    {
        int runx = 0;
        for (m = 0; m < MENU_COUNT; m++)
        {
            wpx = 0;
            for (i = 0; menu_items[m][i].label != NULL; i++)
            {
                int cw = ((int) strlen (menu_items[m][i].label)
                    + (int) strlen (menu_items[m][i].shortcut) + 4)
                    * (int) the_font->tf_XSize;
                if (cw > wpx) wpx = cw;
            }
            items = the_mitems[m];
            for (i = 0; menu_items[m][i].label != NULL; i++)
            {
                items[i].NextItem =
                    (menu_items[m][i + 1].label != NULL)
                    ? &items[i + 1] : NULL;
                items[i].LeftEdge = 0;
                items[i].TopEdge = (WORD) (i * itemh);
                items[i].Width = (WORD) wpx;
                items[i].Height = (WORD) itemh;
                items[i].MutualExclude = 0;
                items[i].Flags = ITEMTEXT | ITEMENABLED | HIGHCOMP;
                items[i].Command = 0;
                items[i].SubItem = NULL;
                items[i].NextSelect = 0;
                texts = &the_mtexts[m][i][0];
                items[i].ItemFill = (APTR) texts;
                items[i].SelectFill = NULL;
                texts[0].NextText = &texts[1];
                texts[0].DrawMode = JAM2;
                texts[0].FrontPen = 3;
                texts[0].BackPen = 2;
                texts[0].LeftEdge = 4;
                texts[0].TopEdge = (itemh - the_font->tf_YSize) / 2;
                texts[0].IText = (UBYTE *) menu_items[m][i].label;
                texts[1].NextText = NULL;
                texts[1].DrawMode = JAM2;
                texts[1].FrontPen = 3;
                texts[1].BackPen = 2;
                texts[1].LeftEdge = (WORD) (wpx
                    - ((int) strlen (menu_items[m][i].shortcut) + 1)
                    * (int) the_font->tf_XSize);
                texts[1].TopEdge = (itemh - the_font->tf_YSize) / 2;
                texts[1].IText =
                    (UBYTE *) menu_items[m][i].shortcut;
            }
            the_menus[m].NextMenu =
                (m + 1 < MENU_COUNT) ? &the_menus[m + 1] : NULL;
            the_menus[m].LeftEdge = (WORD) runx;
            the_menus[m].TopEdge = 0;
            the_menus[m].Width = (WORD) (TextLength (rp,
                menu_titles[m], (long) strlen (menu_titles[m])) + 8);
            the_menus[m].Height = (WORD) itemh;
            the_menus[m].Flags = MENUENABLED;
            the_menus[m].MenuName = (BYTE *) menu_titles[m];
            the_menus[m].FirstItem = items;
            runx += the_menus[m].Width;
        }
    }
    SetMenuStrip (the_window, &the_menus[0]);
}

/* ============ the cs_io_ surface ============ */

void cs_io_init(void)
{
    static struct NewScreen ns;
    static struct NewWindow nw;

    IntuitionBase = (struct IntuitionBase *)
        OpenLibrary ((STRPTR) "intuition.library", 36L);
    if (IntuitionBase == NULL) the_fatal ("intuition.library v36");
    GfxBase = (struct GfxBase *)
        OpenLibrary ((STRPTR) "graphics.library", 36L);
    if (GfxBase == NULL) the_fatal ("graphics.library v36");
    KeymapBase = OpenLibrary ((STRPTR) "keymap.library", 36L);
    if (KeymapBase == NULL) the_fatal ("keymap.library v36");
    /* dos.library: the vbcc startup already opened it (DOSBase is
     * the C library's own); nothing to open, nothing to close. */

    ns.LeftEdge = 0;
    ns.TopEdge = 0;
    ns.Width = 640;
    ns.Height = 256;                    /* PAL; NTSC falls back below */
    ns.Depth = 2;                       /* 4 pens: the sage palette */
    ns.DetailPen = 3;                   /* the bar text: bright pen 3 */
    ns.BlockPen = 2;                    /* the bar/box fill: pen 2 */
    ns.ViewModes = HIRES;
    ns.Type = CUSTOMSCREEN;
    ns.Font = &topaz;
    ns.DefaultTitle = (UBYTE *) "CalcStar";
    ns.Gadgets = NULL;
    ns.CustomBitMap = NULL;
    the_screen = OpenScreen (&ns);
    if (the_screen == NULL)
    {
        ns.Height = 200;                /* NTSC: 80x25 cells */
        the_screen = OpenScreen (&ns);
    }
    if (the_screen == NULL) the_fatal ("OpenScreen (custom screen)");
    {
        UWORD cmap[4] = { 0x0BCB, 0x0232, 0x0565, 0x0DED };
        /* the 4-pen sage palette (the user's table, RGB4 words:
         * pen 0 the soft pale sage board, pen 1 the dark green-grey
         * ink, pen 2 the muted-sage highlight fills (title bar,
         * inverse background), pen 3 the bright grey-green text on
         * highlight) */
        LoadRGB4 (&the_screen->ViewPort, cmap, 4L);
    }

    nw.LeftEdge = 0;
    nw.TopEdge = the_screen->BarHeight + 1;   /* below the drag bar */
    nw.Width = the_screen->Width;
    nw.Height = the_screen->Height - (the_screen->BarHeight + 1);
    nw.DetailPen = -1;
    nw.BlockPen = -1;
    nw.IDCMPFlags = IDCMP_RAWKEY | IDCMP_MENUPICK
        | IDCMP_MOUSEBUTTONS;
    nw.Flags = BORDERLESS | SMART_REFRESH | NOCAREREFRESH | ACTIVATE;
    nw.FirstGadget = NULL;
    nw.CheckMark = NULL;
    nw.Title = (UBYTE *) NULL;
    nw.Screen = the_screen;
    nw.BitMap = NULL;
    nw.MinWidth = 100;
    nw.MinHeight = 45;
    nw.MaxWidth = the_screen->Width;
    nw.MaxHeight = the_screen->Height - (the_screen->BarHeight + 1);
    nw.Type = CUSTOMSCREEN;
    the_window = OpenWindow (&nw);
    if (the_window == NULL) the_fatal ("OpenWindow");
    rp = the_window->RPort;             /* the BLIT TARGET only */

    the_font = OpenFont (&topaz);
    if (the_font == NULL) the_fatal ("OpenFont (topaz 8)");

    /* the backing bitmap (the virtual-screen model; V36 primitives:
     * InitBitMap/AllocRaster, not the V39 AllocBitMap) */
    obm = (struct BitMap *) AllocMem ((long) sizeof (struct BitMap),
        MEMF_CLEAR);
    if (obm == NULL) the_fatal ("out of memory (the backing bitmap)");
    InitBitMap (obm, 2, the_window->Width, the_window->Height);
    obm_w = the_window->Width;
    obm_h = the_window->Height;
    {
        int pl;
        for (pl = 0; pl < 2; pl++)
        {
            obm->Planes[pl] = AllocRaster (the_window->Width,
                the_window->Height);
            if (obm->Planes[pl] == NULL)
                the_fatal ("out of memory (the backing raster)");
        }
    }
    InitRastPort (&orp);
    orp.BitMap = obm;
    SetFont (&orp, the_font);

    the_geometry ();
    build_menus ();
    SetAPen (&orp, 0);
    SetDrMd (&orp, JAM1);
    RectFill (&orp, 0, 0, (long) the_window->Width - 1,
        (long) the_window->Height - 1);         /* a blank board */
    the_style (CS_ATTR_NORMAL);                 /* the INK for the
                                 * first paint (the blank fill left
                                 * the APen at the background!) */
    blit_y1 = 0;
    blit_y2 = the_window->Height - 1;
    term_ok = 1;
}

void cs_io_done(void)
{
    if (term_ok) run_flush ();
    term_ok = 0;
    if (obm != NULL)
    {
        {
            int pl;
            for (pl = 0; pl < 2; pl++)
                if (obm->Planes[pl] != NULL)
                    FreeRaster (obm->Planes[pl], (long) obm_w,
                        (long) obm_h);
        }
        FreeMem (obm, (long) sizeof (struct BitMap));
        obm = NULL;
    }
    if (the_font != NULL)
    {
        CloseFont (the_font);
        the_font = NULL;
    }
    if (the_window != NULL)
    {
        ClearMenuStrip (the_window);    /* before the close: the strip
                                         * is bound to the window */
        CloseWindow (the_window);
        the_window = NULL;
    }
    if (the_screen != NULL)
    {
        CloseScreen (the_screen);
        the_screen = NULL;
    }
    if (KeymapBase != NULL) CloseLibrary (KeymapBase);
    if (GfxBase != NULL) CloseLibrary ((struct Library *) GfxBase);
    if (IntuitionBase != NULL)
        CloseLibrary ((struct Library *) IntuitionBase);
    KeymapBase = NULL;
    GfxBase = NULL;
    IntuitionBase = NULL;
}

void cs_io_move(int y, int x)
{
    crow = y; ccol = x;
}

void cs_io_putc_attr(int y, int x, int ch, int attr)
{
    char c = (char) ch;
    paint (y, x, &c, 1, attr);
}

void cs_io_puts_attr(int y, int x, const char *s, int n, int attr)
{
    paint (y, x, s, n, attr);
}

void cs_io_puts(int y, int x, const char *s)
{
    int len = 0;
    while (s[len] != '\0') len++;
    paint (y, x, s, len, CS_ATTR_NORMAL);
}

void cs_io_clr_eol(void)
{
    long y;
    int n;

    run_flush ();
    if (!term_ok) return;
    if (crow < 0 || crow >= CS_LINES) return;
    n = CS_COLS - ((ccol < 0) ? 0 : ccol);
    if (n <= 0) return;
    y = (long) (crow * the_font->tf_YSize);
    the_touch_rows (y, y + the_font->tf_YSize - 1);
    SetAPen (&orp, 0);
    SetDrMd (&orp, JAM1);
    RectFill (&orp, (long) ((ccol < 0 ? 0 : ccol)
        * the_font->tf_XSize), y,
        (long) the_window->Width - 1,
        y + the_font->tf_YSize - 1);
    SetDrMd (&orp, JAM2);
    /* clrtoeol does not move the cursor */
}

void cs_io_clear(void)
{
    run_flush ();
    if (!term_ok) return;
    SetAPen (&orp, 0);
    SetDrMd (&orp, JAM1);
    RectFill (&orp, 0, 0, (long) the_window->Width - 1,
        (long) the_window->Height - 1);
    SetDrMd (&orp, JAM2);
    blit_y1 = 0;
    blit_y2 = the_window->Height - 1;
}

void cs_io_refresh(void)
{
    run_flush ();
    the_blit (1);               /* the sync blit: the newest state */
}

void cs_io_nodelay(int on)
{
    /* on is unused BY DESIGN (vbcc's warning 153 trips on the
     * (void) cast - TextStar's note): the peek's poll IS the
     * non-blocking mechanism (the Intuition port's IsListEmpty
     * check) - the persistent mode has no Amiga equivalent
     * (the documented no-op, like VMS) */
    if (on == 12345) return;
}

/* ---- the input surface ---- */

static void fifo_push (int k)
{
    if (fifo_n >= (int) (sizeof (fifo) / sizeof (fifo[0]))) return;
    fifo[(fifo_head + fifo_n)
        % (int) (sizeof (fifo) / sizeof (fifo[0]))] = k;
    fifo_n++;
}

/* the IDCMP drain: the key-ups are replied and DISCARDED (they carry
 * no key; TextStar's coalescing lesson), the key-downs translate and
 * queue; block: Wait on the port's signal when the queue is empty */
static void the_pump (int block)
{
    struct IntuiMessage *im;
    struct InputEvent ie;
    ULONG qual;
    UWORD code;

    for (;;)
    {
        while ((im = (struct IntuiMessage *)
            GetMsg (the_window->UserPort)) != NULL)
        {
            TRC("pump: class=%04lx code=%04x qual=%08lx\n",
                (unsigned long) im->Class, (unsigned long) im->Code,
                (unsigned long) im->Qualifier);
            if (im->Class == IDCMP_REFRESHWINDOW)
            {
                /* the re-exposure repair: the imagery comes from
                 * the backing bitmap (no restore buffer) */
                ReplyMsg ((struct Message *) im);
                blit_y1 = 0;
                blit_y2 = the_window->Height - 1;
                the_blit (0);
                continue;
            }
            if (im->Class == IDCMP_MENUPICK)
            {
                /* THE MENU INJECTION: the picked item queues its
                 * key sequence - the core processes them exactly
                 * as if typed (the user's rule: "just as if the
                 * user typed in the corresponding keys").
                 * THE TWO-ESC PREFIX (the user's addition): a menu
                 * pick must first ESCAPE whatever context is open,
                 * THEN run - one ESC is not enough on the HELP
                 * (page 1 -> page 2); two ESCs land every context
                 * at the main screen: page 2 -> main, page 1 ->
                 * main, an entry cleared, a prompt cancelled,
                 * errpend cleared, idle idle, a run interrupted -
                 * and an ESC at idle is a no-op, so the uniform
                 * prefix is correct everywhere (TextStar needed
                 * context-awareness only because their prefix key
                 * was a live command in main; ours never is). */
                UWORD mcode = im->Code;
                int mn = MENUNUM (mcode);
                int ni = ITEMNUM (mcode);
                int j;

                ReplyMsg ((struct Message *) im);
                if (mn < MENU_COUNT && ni < ITEM_MAX
                    && menu_items[mn][ni].label != NULL
                    && menu_items[mn][ni].nkeys > 0)
                {
                    fifo_push (27);
                    fifo_push (27);
                    for (j = 0; j < menu_items[mn][ni].nkeys; j++)
                    {
                        fifo_push ((int)
                            menu_items[mn][ni].keys[j]);
                    }
                }
                continue;
            }
            if (im->Class == IDCMP_MOUSEBUTTONS)
            {
                int code = im->Code;
                ReplyMsg ((struct Message *) im);
                /* the LEFT button DOWN only (SELECTDOWN); the up
                 * events and the menu button are discarded */
                if ((code & IECODE_UP_PREFIX) == 0
                    && (code & 0x7F) == IECODE_LBUTTON)
                {
                    click_row = im->MouseY / the_font->tf_YSize;
                    click_col = im->MouseX / the_font->tf_XSize;
                    if (click_row >= CS_LINES) click_row = CS_LINES - 1;
                    if (click_col >= CS_COLS) click_col = CS_COLS - 1;
                    fifo_push (CS_KEY_CLICK);
                }
                continue;
            }
            if (im->Class != IDCMP_RAWKEY
                || (im->Code & IECODE_UP_PREFIX))
            {
                ReplyMsg ((struct Message *) im);
                continue;
            }
            code = im->Code;
            qual = im->Qualifier;
            ie.ie_NextEvent = NULL;
            ie.ie_Class = IECLASS_RAWKEY;
            ie.ie_SubClass = 0;
            ie.ie_Code = code;
            ie.ie_Qualifier = qual;
            ie.ie_EventAddress = *(APTR *) im->IAddress;
            ReplyMsg ((struct Message *) im);
            the_translate (code, qual, &ie);
            TRC("pump: translated raw=%04x (fifo_n=%d)\n",
                (unsigned long) code, fifo_n);
            if (fifo_n >= (int) (sizeof (fifo)
                / sizeof (fifo[0])))
            {
                return;         /* the queue is full: the port
                                 * keeps the rest */
            }
        }
        if (fifo_n > 0 || !block) return;
        Wait (1L << the_window->UserPort->mp_SigBit);
    }
}

/* one raw key event to key(s) in the FIFO: the documented-stable
 * fixed codes first (the cursor keys 0x4C/0x4D/0x4F/0x4E, BS 0x41,
 * Return 0x44, the numeric Enter 0x43, Esc 0x45, Del 0x46, Tab
 * 0x42), everything else through MapRawKey (a Ctrl+letter maps to
 * 0x01-0x1A; a dead-key or Alt combo can map to several bytes: all
 * of them queue) */
static void the_translate (UWORD code, ULONG qual,
    struct InputEvent *ie)
{
    static char buf[8];
    WORD n;
    int k, i;

    k = 0;
    switch (code)
    {
    case 0x4C: k = CS_KEY_UP; break;
    case 0x4D: k = CS_KEY_DOWN; break;
    case 0x4F: k = CS_KEY_LEFT; break;
    case 0x4E: k = CS_KEY_RIGHT; break;
    case 0x41: k = CS_KEY_BACKSPACE; break;
    case 0x44:                          /* Return */
    case 0x43:                          /* Enter (the numeric pad) */
        k = CS_KEY_ENTER;
        break;
    case 0x45: k = 27; break;           /* Escape: the raw byte */
    case 0x46: k = CS_KEY_DC; break;    /* Del / Remove */
    case 0x42: k = '\t'; break;         /* Tab */
    }
    if (k != 0)
    {
        TRC("translate: fixed code=%04x -> %d\n",
            (unsigned long) code, k);
        fifo_push (k);
        return;
    }
    n = MapRawKey (ie, buf, (WORD) sizeof (buf), NULL);
    TRC("translate: raw=%04x mapraw n=%d\n", (unsigned long) code, n);
    for (i = 0; i < n; i++)
    {
        fifo_push ((int) (unsigned char) buf[i]);
    }
    /* n <= 0: an unmappable key (a qualifier combo with no string)
     * - nothing queues */
}

/* blocking, translated; the fifo drains first, then the pump */
int cs_io_read_key(void)
{
    int k;

    if (!term_ok) { TRC ("read: headless\n"); return -1; }
    if (npush > 0)
    {
        k = pushed[--npush];
        TRC("read: pushback %d\n", k);
        return k;
    }
    the_pump (1);
    if (fifo_n == 0) return -1;
    k = fifo[fifo_head];
    fifo_head = (fifo_head + 1)
        % (int) (sizeof (fifo) / sizeof (fifo[0]));
    fifo_n--;
    TRC("read: %d (fifo_n=%d)\n", k, fifo_n);
    the_blit (1);               /* the catch-up AT the serve: the
                                 * queue reflects the true remainder */
    return k;
}

/* non-blocking: the next queued key or -1; CONSUMES (the callers
 * unread what they keep) */
int cs_io_peek_key(void)
{
    int k;

    if (!term_ok) { TRC ("peek: headless\n"); return -1; }
    if (npush > 0)
    {
        int k = pushed[--npush];
        TRC("peek: pushback %d\n", k);
        return k;
    }                                   /* CONSUMES (the io_vms/
                                * curses contract: the funnel's
                                * unread-after-peek pattern) */
    if (!term_ok) return 0;             /* the headless guard: no
                                         * cs_io_init, no window - the
                                         * scan must never dereference
                                         * (the --test settle driver
                                         * hits this via the countdown
                                         * pin's RECALC settle driver) */
    the_pump (0);
    if (fifo_n == 0) return -1;
    k = fifo[fifo_head];
    fifo_head = (fifo_head + 1)
        % (int) (sizeof (fifo) / sizeof (fifo[0]));
    fifo_n--;
    TRC("peek: %d (fifo_n=%d)\n", k, fifo_n);
    return k;
}

/* the last click's CELL coordinates (the CS_KEY_CLICK pseudo-key's
 * payload; the main loop's CS_KEY_CLICK case reads them) */
void cs_io_last_click(int *row, int *col)
{
    *row = click_row;
    *col = click_col;
}

/* push a TRANSLATED code back (LIFO, on top of the fifo) */
void cs_io_unread_key(int k)
{
    if (npush < (int) (sizeof (pushed) / sizeof (pushed[0])))
    {
        pushed[npush++] = k;
    }
}

/* THE ESC SCAN (the settle-loop / cs_poll_escape primitive; the
 * curses backend's comment carries the full rationale): drain the
 * pump, then scan the combined queue (the unread LIFO front first,
 * then the fifo); an ESC anywhere -> consume it and the keys before
 * it, return 1; none -> return 0 with the queue untouched. */
int cs_io_scan_esc(void)
{
    int buf[64];
    int n = 0, i, found;

    the_pump (0);
    while (npush > 0 && n < (int) (sizeof (buf) / sizeof (buf[0])))
        buf[n++] = pushed[--npush];
    while (fifo_n > 0 && n < (int) (sizeof (buf) / sizeof (buf[0])))
    {
        buf[n++] = fifo[fifo_head];
        fifo_head = (fifo_head + 1)
            % (int) (sizeof (fifo) / sizeof (fifo[0]));
        fifo_n--;
    }
    found = 0;
    for (i = 0; i < n; i++)
        if (buf[i] == 27) { found = 1; break; }
    if (!found)
    {
        /* re-queue in order (front-to-back): the fifo alone carries
         * them - the pushback stays empty, the order is preserved */
        for (i = 0; i < n; i++) fifo_push (buf[i]);
        return 0;
    }
    for (i = n - 1; i > 0; i--)
        if (buf[i] != 27) fifo_push (buf[i]);
        else break;
    return 1;
}

#endif /* AMIGA */
