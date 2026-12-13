/* smgstub.c - no-op SMG bodies for the LINK half of make vmscheck:
 * a compile-only gate cannot see a missing global definition (the
 * first VAX build failed exactly that way on TS_COLS/TS_LINES), so
 * the gate links the core (-DVMS objects) plus io_vms.o against
 * these and discards the result. The signatures mirror io_vms.c's
 * local prototypes; the '$' identifiers are the VMS idiom. Gate use
 * only: symbol resolution, no behavior. */

#include "descrip.h"

int smg$create_pasteboard (unsigned long *pb,
	struct dsc$descriptor_s *dev, unsigned long *rows,
	unsigned long *cols)
{
	*pb = 0;
	*rows = 24;
	*cols = 80;
	return (1);
}

int smg$create_virtual_keyboard (unsigned long *kbd)
{
	*kbd = 1;
	return (1);
}

int smg$create_virtual_display (unsigned long *rows, unsigned long *cols,
	unsigned long *id)
{
	*id = 1;
	return (1);
}

int smg$paste_virtual_display (unsigned long *id, unsigned long *pb,
	unsigned long *row, unsigned long *col)
{
	return (1);
}

int smg$delete_virtual_display (unsigned long *id)
{
	return (1);
}

int smg$delete_pasteboard (unsigned long *pb)
{
	return (1);
}

int smg$delete_virtual_keyboard (unsigned long *kbd)
{
	return (1);
}

int smg$put_chars (unsigned long *id, struct dsc$descriptor_s *text,
	unsigned long *row, unsigned long *col, unsigned long *flags,
	unsigned long *rend, unsigned long *complement,
	unsigned long *charset)
{
	return (1);
}

int smg$erase_display (unsigned long *id)
{
	return (1);
}

int smg$set_cursor_abs (unsigned long *id, unsigned long *row,
	unsigned long *col)
{
	return (1);
}

int smg$begin_pasteboard_update (unsigned long *pb)
{
	return (1);
}

int smg$end_pasteboard_update (unsigned long *pb)
{
	return (1);
}

int smg$read_keystroke (unsigned long *kbd, unsigned short *term,
	struct dsc$descriptor_s *prompt, unsigned long *timeout)
{
	return (1);
}

int smg$ring_bell (unsigned long *id)
{
	return (1);
}

int sys$assign (struct dsc$descriptor_s *dev, unsigned short *chan,
	unsigned long acmode, unsigned long *mbxnam)
{
	*chan = 1;
	return (1);
}

int sys$qiow (unsigned long efn, unsigned short chan, unsigned long func,
	unsigned short *iosb, void *astadr, void *astprm, void *p1,
	unsigned long p2, void *p3, void *p4, void *p5, void *p6)
{
	*iosb = 1;
	return (1);
}

int sys$dassgn (unsigned short chan)
{
	return (1);
}

int lib$disable_ctrl (unsigned long mask, unsigned long *oldmask)
{
	return (1);
}

int lib$enable_ctrl (unsigned long mask)
{
	return (1);
}
