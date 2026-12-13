/* descrip.h - DEC-shaped STUB for the macOS syntax gate of
 * src/io_vms.c (make vmscheck). Placeholder values and layout from
 * the documented VMS interfaces; the real header lives on the
 * target (SYS$LIBRARY / SYS$INCLUDE). Gate use only: compilation
 * type/signature checking, no behavior. */
#ifndef STUB_DESCRIP_H
#define STUB_DESCRIP_H

/* The fixed-length string descriptor (VAX layout: 2 + 1 + 1 + 4). */
struct dsc$descriptor_s
{
	unsigned short dsc$w_length;
	unsigned char  dsc$b_dtype;
	unsigned char  dsc$b_class;
	char          *dsc$a_pointer;
};

#define DSC$K_DTYPE_T	14		/* text */
#define DSC$K_CLASS_S	 1		/* fixed-length descriptor */

/* The $DESCRIPTOR macro (DEC's classic expansion, without the
 * readonly qualifier - the gate has no DEC C attributes). */
#define $DESCRIPTOR(name, str) \
	static struct dsc$descriptor_s name = { \
		(unsigned short) (sizeof (str) - 1), \
		DSC$K_DTYPE_T, DSC$K_CLASS_S, (char *) (str) }

#endif /* STUB_DESCRIP_H */
