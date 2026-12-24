/* cnode - link N's image at its address inside N's segment.
 * The image is mapped read-only, so it may hold code and constants only. */
ENTRY(nEntry)

SECTIONS
{
	. = 0x00100000;

	.text :
	{
		*(.entry)
		*(.text*)
		*(.rodata*)
	}

	.data :
	{
		*(.data*)
	}

	.bss :
	{
		*(.bss*)
		*(COMMON)
	}

	/DISCARD/ :
	{
		*(.eh_frame*)
		*(.comment)
		*(.note*)
	}
}

ASSERT(SIZEOF(.data) == 0, "N's image must have no writable globals (.data)")
ASSERT(SIZEOF(.bss) == 0, "N's image must have no writable globals (.bss)")
