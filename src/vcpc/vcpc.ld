/* cnode - link the vCPC program for an environment (PROG_VCPC).
 * Its code and constants are one read-only image at VCPC_CODE, shared by every vCPC. Its
 * variables live in each vCPC's own RAM at VCPC_DATA: their starting values are carried in
 * the image after the code (g_dataLoad) and copied there when a vCPC starts. Variables that
 * start at zero take no room in the image: an environment's RAM is all zeros when made. */
ENTRY(vcpcEntry)

SECTIONS
{
	. = 0x00800000;

	.text :
	{
		*(.entry)
		*(.text*)
		*(.rodata*)
		. = ALIGN(16);
	}
	g_dataLoad = .;

	. = 0x40001000;

	.data : AT(g_dataLoad)
	{
		g_dataStart = .;
		*(.data*)
		. = ALIGN(16);
		g_dataEnd = .;
	}

	.bss :
	{
		*(.bss*)
		*(COMMON)
		. = ALIGN(16);
		g_bssEnd = .;
	}

	/DISCARD/ :
	{
		*(.eh_frame*)
		*(.comment)
		*(.note*)
	}
}
