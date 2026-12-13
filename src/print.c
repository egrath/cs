/* print.c - the Print command: reports to a .PRN file, the PRINTER
   device (written to CALCSTAR.PRN), ">file" comma-delimited export,
   or DISPLAY (console view) */
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "cs.h"

static void wait_space(void)
{
    int ch;
    for (;;) {
        ch = cs_io_read_key();
        if (cs_was_resize(ch)) continue;
        if (ch == ' ' || ch == 27) break;
    }
}

/* a row is a page break if the leading cell of the spoke is "/page" */
static int is_pagebreak_row(int row, int c1, int c2)
{
    Cell *c = cs_getcell(c1, row);
    if (c2 < c1) c2 = c1;
    return c && c->type == CE_TEXT && c->cont &&
           strncmp(c->cont, "/page", 5) == 0 && c->cont[5] == '\0';
}

/* cell print text: values right-justified formatted, text as displayed */
static void print_render(int col, int row, char *out, int width)
{
    Cell *c = cs_getcell(col, row);
    out[0] = '\0';
    memset(out, ' ', (size_t) width);
    out[width] = '\0';
    if (!c || c->type == CE_EMPTY || c->type == CE_ALLOC) return;
    if (c->type == CE_TEXT) {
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
            int len = (int) strlen(s);
            if (len > width) {
                memcpy(out, s, (size_t) width);
                out[width] = '\0';
            } else if (c->just == 'R') {
                memcpy(out + (width - len), s, (size_t) len);
            } else if (c->just == 'C') {
                memcpy(out + (width - len) / 2, s, (size_t) len);
            } else {
                memcpy(out, s, (size_t) len);
            }
        }
        return;
    }
    if (c->iserr) {
        sprintf(out, "%*s", width, "?n?");
        return;
    }
    if (c->strres) {
        /* a string result prints like text: the cell's own just.
         * The length is BOUNDED to the width (the user's report:
         * a 200-char loader-permitted result overran the render
         * buffer) */
        int len = (int) strlen(c->strres);
        int pad;
        if (len > width) len = width;
        pad = width - len;
        if (pad < 0) pad = 0;
        if (c->just == 'R') memcpy(out + pad, c->strres, (size_t) len);
        else if (c->just == 'C') memcpy(out + pad / 2, c->strres,
                                       (size_t) len);
        else memcpy(out, c->strres, (size_t) len);
        return;
    }
    if (cs_is_inputf(c)) {
        sprintf(out, "%*s", width, "In!");
        return;
    }
    {
        char buf[64];
        int prec = (c->prec >= 0) ? c->prec : colp[col];
        cs_fmt_num(&c->val, width, prec, 0, c->notation, buf,
                        (int) sizeof(buf));
        sprintf(out, "%*s", width, buf);
    }
}

/* the manual's printout filename rule (14-14): a text file gets ".TXT"
 * automatically IF NO OTHER EXTENSION is assigned by the user; the data
 * file gets the same treatment with ".DTA".  A typed extension (any
 * tail with a dot) is kept exactly as entered. */
static void print_name(const char *name, const char *ext, char *out, int outn)
{
    const char *dot = strrchr(name, '.');
    if (dot && dot != name && dot[1] != '\0') {
        int k = (int) strlen(name);
        if (k > outn - 1) k = outn - 1;
        memcpy(out, name, (size_t) k);
        out[k] = '\0';
        return;
    }
    {
        /* name + ext, capped to the output size */
        int k = (int) strlen(name), e = (int) strlen(ext);
        if (k > outn - 1) k = outn - 1;
        if (e > outn - 1 - k) e = outn - 1 - k;
        memcpy(out, name, (size_t) k);
        memcpy(out + k, ext, (size_t) e);
        out[k + e] = '\0';
    }
}

void cs_print_cmd(void)
{
    char dest[64], tl[40], br[40], tmp[40];
    char path[64];
    int c1, r1, c2, r2;
    int form, stopp, pw, fix, noord, ntitle = 0;
    char titles[5][62];
    FILE *f = NULL;
    int console, delimited;
    int segStart[64], segEnd[64], nseg, seg;
    int col, row;

    if (cs_prompt_str("To which file?", "print.txt", dest, (int) sizeof(dest)) < 0)
        return;
    if (!dest[0]) return;
    console = (strcmp(dest, "DISPLAY") == 0);
    delimited = (dest[0] == '>' && dest[1] != '\0');
    if (console) {
        ;
    } else {
        /* resolve the output path FIRST, then the manual's overwrite
         * question - a "w" open would truncate an existing file before
         * the user could object */
        if (delimited) {
            /* data file export: "manual: a .DTA extension [is assigned]
             * automatically if no other extension is assigned" */
            print_name(dest + 1, ".DTA", path, (int) sizeof(path));
        } else if (strcmp(dest, "PRINTER") == 0) {
            strcpy(path, "CALCSTAR.PRN");
        } else {
            print_name(dest, ".TXT", path, (int) sizeof(path));
        }
        {
            FILE *probe = fopen(path, "rb");
            if (probe) {
                fclose(probe);
                /* user: 'File exists. Delete old file [y/n] ? ' */
                if (cs_prompt_yn("File exists. Delete old file [y/n] ?") != 1) {
                    /* 'n': the print aborts silently, no message */
                    return;
                }
            }
        }
    }

    if (cs_prompt_coord("top left corner :", "A1", tl, (int) sizeof(tl), 1) < 0)
        goto fail;
    if (!cs_parse_coord(tl, &c1, &r1)) { cs_msg("bad coord"); goto fail; }
    {
        /* the manual (14-12): the coordinate of the farthest right-hand
         * cell in the lowest row containing data is DISPLAYED as the
         * bottom right default */
        char cn[4];
        int d2r = r1, d2c = c1, rr, cc;
        /* bottom-most row containing data */
        for (rr = CS_MAXROW - 1; rr >= r1; rr--) {
            for (cc = c1; cc < CS_MAXCOL; cc++)
                { Cell *cl = cs_getcell(cc, rr);
                  if (cl && cl->type != CE_EMPTY) { d2r = rr; goto gothr; } }
        }
gothr:
        /* right-most column containing data */
        for (cc = CS_MAXCOL - 1; cc >= c1; cc--) {
            for (rr = r1; rr < CS_MAXROW; rr++)
                { Cell *cl = cs_getcell(cc, rr);
                  if (cl && cl->type != CE_EMPTY) { d2c = cc; goto gotc2; } }
        }
gotc2:
        cs_col_name(d2c, cn);
        sprintf(br, "%s%d", cn, d2r + 1);
    }
    /* a SEPARATE default buffer: cs_prompt_str copies default -> output
     * (aliasing them is UB) */
    {
        char dbr[24];
        strcpy(dbr, br);
        if (cs_prompt_coord("bottom right corner :", dbr, br, (int) sizeof(br), 1) < 0)
            goto fail;
    }
    if (!br[0]) {
        c2 = c1; r2 = r1;
        for (r2 = CS_MAXROW - 1; r2 >= r1; r2--) {
            for (col = 0; col < CS_MAXCOL; col++)
                { Cell *cl = cs_getcell(col, r2);
                  if (cl && cl->type != CE_EMPTY) goto gotrow; }
        }
gotrow:
        if (r2 < r1) r2 = r1;
        for (c2 = CS_MAXCOL - 1; c2 >= c1; c2--) {
            for (row = 0; row < CS_MAXROW; row++)
                { Cell *cl = cs_getcell(c2, row);
                  if (cl && cl->type != CE_EMPTY) goto gotcol; }
        }
gotcol:
        if (c2 < c1) c2 = c1;
    } else if (strchr(br, '>')) {
        int a1, b1, a2, b2;
        if (!cs_coord_text(br, &a1, &b1, &a2, &b2)) { cs_msg("bad range coord"); goto fail; }
        c1 = a1; r1 = b1; c2 = a2; r2 = b2;
    } else if (!cs_parse_coord(br, &c2, &r2)) {
        cs_msg("bad coord"); goto fail;
    }
    if (c2 < c1 || r2 < r1 || c2 >= CS_MAXCOL || r2 >= CS_MAXROW) {
        cs_msg("bad coord"); goto fail;
    }

    /* Form length editor: CONTINUOUS is the idle display; a digit
     * switches to the number field (only digits accepted, backspace
     * falls back to CONTINUOUS when the last digit goes), ESC cancels,
     * RETURN commits.  Out-of-range numbers hit the manual's
     * bad form length (1..66) and the question is re-asked. */
    {
        int ndig;
        for (;;) {
            char line[80];
            char shown[40];
            ndig = 0;
            form = 66;
            for (;;) {
                int ch;
                strcpy(shown, "CONTINUOUS");
                if (ndig) { tmp[ndig] = '\0'; strcpy(shown, tmp); }
                sprintf(line, "Form length : %s", shown);
                cs_draw_prompt_text(line, "");
                ch = cs_io_read_key();
                if (cs_was_resize(ch)) continue;
                if (ch == 27) goto fail;
                if (ch == '\n' || ch == '\r' || ch == CS_KEY_ENTER) break;
                if (ch == CS_KEY_BACKSPACE || ch == 8 || ch == 127) {
                    if (ndig > 0) tmp[--ndig] = '\0';
                    continue;
                }
                if (ch >= '0' && ch <= '9' &&
                    ndig < (int) sizeof(tmp) - 2) {
                    tmp[ndig++] = (char) ch;
                    tmp[ndig] = '\0';
                }
                /* any other key: silently rejected */
            }
            cs_draw();
            if (!ndig) break;                      /* CONTINUOUS = 66 */
            form = atoi(tmp);
            if (form >= 1 && form <= 66) break;    /* lines per page */
            cs_msg("bad form length");             /* re-ask */
        }
    }
    stopp = cs_prompt_yn("Stop on each page (y,n)?");
    cs_draw();
    if (stopp < 0) goto fail;
    if (cs_prompt_str("Printer width : ", "132", tmp, (int) sizeof(tmp)) < 0)
        goto fail;
    pw = atoi(tmp);
    if (pw < 10) pw = 132;
    if (pw > 240) pw = 240;             /* the upper bound (the user's
                                          * report: the heading
                                          * assembly buffer is 256) */
    /* manual 14-13: the prompt appears when A1 was NOT chosen as the
     * top left corner; otherwise the array prints as shown.  With A1
     * the answer is implicitly NO (the user's report, 2026-11-16:
     * the old fix = 1 default applied the fix-ordinates behavior to
     * the A1 case - the first data row duplicated as a "heading"
     * line, every data line indented by the ordinate margin) */
    fix = 0;
    noord = (c1 == 0 && r1 == 0);
    if (!noord) {
        fix = cs_prompt_yn("Fix ordinates (y,n)?");
        cs_draw();
        if (fix < 0) goto fail;
    }

    /* titles */
    for (;;) {
        if (ntitle >= 5) break;
        if (cs_prompt_str("Title > ", "", titles[ntitle], 62) < 0) break;
        if (!titles[ntitle][0]) break;
        ntitle++;       /* printing starts on an empty RETURN */
    }
    cs_draw();
    if (f != NULL && !delimited && strcmp(dest, "PRINTER") == 0) {
        int chx;
        cs_msg("Report printing...  Make sure printer and paper ready.");
        chx = cs_io_read_key();
        if (chx == 27) { cs_prompt_hide(); cs_draw(); return; }
        cs_prompt_hide();
        cs_draw();
    }

    /* a single column wider than the paper cannot print at all
     * (manual appendix: "data too wide") */
    for (col = c1; col <= c2; col++)
        if (colw[col] + 1 > pw) { cs_msg("data too wide"); goto fail; }

    /* split columns into segments that fit the width */
    nseg = 0;
    segStart[0] = c1;
    {
        int w = 0;
        seg = 0;
        for (col = c1; col <= c2; col++) {
            if (w + colw[col] > pw && segStart[seg] < col) {
                segEnd[seg++] = col - 1;
                if (seg >= 64) { seg--; break; }
                segStart[seg] = col;
                w = 0;
            }
            w += colw[col];
        }
        segEnd[seg] = c2;
        nseg = seg + 1;
    }

    /* the output file opens LAST (the user's report: the old "w"
     * open truncated an existing file BEFORE the range/options were
     * entered - a later cancel destroyed it).  The existence question
     * stays early (it destroys nothing). */
    if (!console) {
        f = fopen(path, "w");
        if (!f) { cs_msg("can't open"); return; }
    }

    for (seg = 0; seg < nseg; seg++) {
        int lines = 0;
        row = r1;
        while (row <= r2) {
            if (is_pagebreak_row(row, c1, c2)) {
                /* eject before continuing; the /page row itself is not printed */
                if (lines > 0) {
                    if (!console && !delimited) fputc('\f', f);
                    if (stopp == 1) wait_space();
                    lines = 0;
                }
                row++;
                continue;
            }
            if (lines == 0) {
                int t;
                if (delimited) {
                    ;
                } else {
                    for (t = 0; t < ntitle; t++) {
                        if (console) printf("%s\n", titles[t]);
                        else fprintf(f, "%s\n", titles[t]);
                        lines++;
                    }
                    /* ordinates: column headings; the A1 corner
                     * prints NONE (the array prints as shown) */
                    if ((console || f) && !noord) {
                        char line[256];
                        int n = 0;
                        if (fix) {
                            /* first header cell carries column A text */
                            ;
                        } else {
                            n = sprintf(line, "%6s", "");
                        }
                        for (col = segStart[seg]; col <= segEnd[seg]; col++) {
                            char rend[CS_MAX_W + 2];
                            if (fix)
                                print_render(col, r1, rend, colw[col] - 1);
                            else {
                                char cn[4];
                                cs_col_name(col, cn);
                                sprintf(rend, "%*s", colw[col] - 1, cn);
                            }
                            memcpy(line + n, rend, (size_t) (colw[col] - 1));
                            n += colw[col] - 1;
                            line[n] = '\0';
                        }
                        if (console) printf("%s\n", line);
                        else fprintf(f, "%s\n", line);
                        lines++;
                    }
                }
            }
            /* one sheet row */
            if (delimited) {
                int cc, firstf = 1;
                for (cc = segStart[seg]; cc <= segEnd[seg]; cc++) {
                    char rend[CS_MAX_W + 2];
                    char *p;
                    Cell *cl = cs_getcell(cc, row);
                    /* RFC-4180 style (the user's choice): TEXT values
                     * are quoted and their internal quotes doubled;
                     * numeric values stay bare.  The value is the
                     * rendered (width-bounded) field - the pre-existing
                     * display semantics */
                    int istext = cl && !cl->iserr &&
                                 (cl->type == CE_TEXT ||
                                  (cl->type == CE_NUM && cl->strres));
                    print_render(cc, row, rend, colw[cc] - 1);
                    if (!firstf) fputc(',', f);
                    firstf = 0;
                    p = rend;
                    while (*p == ' ') p++;
                    if (istext) {
                        const char *q = p;
                        fputc('"', f);
                        for (; *q; q++) {
                            if (*q == '"') fputc('"', f);
                            fputc(*q, f);
                        }
                        fputc('"', f);
                    } else {
                        fprintf(f, "%s", p);
                    }
                }
                fputc('\n', f);
            } else if (console) {
                char lab[16], rend[CS_MAX_W + 2];
                int cc;
                if (noord) {
                    lab[0] = '\0';         /* the A1 corner: no
                                              * ordinate margin */
                } else if (fix) {
                    Cell *h = cs_getcell(c1 - 1, row);
                    if (c1 > 0 && h && h->type != CE_EMPTY) {
                        lab[0] = '\0';
                        print_render(c1 - 1, row, lab, 6);
                        lab[6] = '\0';
                    } else sprintf(lab, "      ");
                } else sprintf(lab, " %4d ", row + 1);
                printf("%s", lab);
                for (cc = segStart[seg]; cc <= segEnd[seg]; cc++) {
                    print_render(cc, row, rend, colw[cc] - 1);
                    printf("%*s", colw[cc] - 1, rend);
                }
                printf("\n");
            } else {
                char lab[16], rend[CS_MAX_W + 2];
                int cc;
                if (noord) {
                    lab[0] = '\0';         /* the A1 corner: no
                                              * ordinate margin */
                } else if (fix) {
                    Cell *h = cs_getcell(c1 - 1, row);
                    if (c1 > 0 && h && h->type != CE_EMPTY) {
                        lab[0] = '\0';
                        print_render(c1 - 1, row, lab, 6);
                        lab[6] = '\0';
                    } else strcpy(lab, "      ");
                } else sprintf(lab, " %4d ", row + 1);
                fprintf(f, "%s", lab);
                for (cc = segStart[seg]; cc <= segEnd[seg]; cc++) {
                    print_render(cc, row, rend, colw[cc] - 1);
                    fprintf(f, "%*s", colw[cc] - 1, rend);
                }
                fputc('\n', f);
            }
            lines++;
            row++;
            if (row <= r2 && lines >= form - 2) {
                if (!console && !delimited) fputc('\f', f);
                if (stopp == 1) wait_space();
                lines = 0;

            }
        }
        if (seg < nseg - 1 && f && !delimited) fputc('\f', f);
    }

    if (!console && !delimited) {
        fprintf(f, "-** End of report\n");
    }
    if (f) fclose(f);
    if (console) {
        cs_msg("-** Hit space to continue");
        cs_draw();
        wait_space();
    } else {
        /* paints like any other transient message: the next key
         * dismisses it (no blocking) */
        cs_draw();
        /* manual 7.7: "End of report - Hit space to continue" ends the
         * print with ONE measured pause (the file itself keeps the
         * appendix's "-** End of report" trailer line) */
        cs_msg("End of report - Hit space to continue");
        wait_space();
    }
    cs_msg("");
    cs_draw();
    return;

fail:
    if (f) fclose(f);
    cs_draw();
}
