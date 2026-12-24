/* cnode - link the environment image at its address inside an environment's segment.
 * The image is mapped read-only into every environment, so it may hold code and constants
 * only: a writable global here would be shared between environments, and the build refuses one. */
ENTRY(userEntry)

SECTIONS
{
	. = 0x00400000;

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

ASSERT(SIZEOF(.data) == 0, "environment image must have no writable globals (.data)")
ASSERT(SIZEOF(.bss) == 0, "environment image must have no writable globals (.bss)")
