/* cnode - link M's image at its address inside M's segment.
 * The image is mapped read-only, so it may hold code and constants only. */
ENTRY(mGate)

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

ASSERT(SIZEOF(.data) == 0, "M's image must have no writable globals (.data)")
ASSERT(SIZEOF(.bss) == 0, "M's image must have no writable globals (.bss)")
