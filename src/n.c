/* cnode - N: the network. Ring 3.
 *
 * N is the part of the system that faces the outside, so it is the outermost ring: the least
 * privileged, and the one ring the page tables shut out as well as the segments do. It is its
 * own task. A vCPC never calls it: a vCPC asks the hypervisor, the hypervisor carries the bytes
 * here and carries the answer back, and N is told a connection number and never who it is for.
 *
 * This N is the first cut: there is no card and no network stack in it yet. It answers every
 * connection itself - what it is sent comes back in reverse order - which is enough to show
 * the path (a vCPC to the hypervisor to N and back), the opt-in, and the walls round N.
 *
 * What N can ask of the hypervisor (int 0x80): take the next event, give bytes back on a
 * connection, which hardware port is on its list, sleep, yield, exit. Nothing else is served
 * to it, and it cannot reach M at all: M's gate is for ring 2.
 *
 * For the checks, bytes that begin "!x" and a digit make N break one of its rules on purpose;
 * the hypervisor is expected to stop it there.
 *
 * No writable globals are allowed in this file (the image is read-only): N's state is on its
 * stack, in its own RAM.
 */

#include "shared.h"

static void nBreak(u32 intWhat_a);
void nMain(void);

static inline u32 sys(u32 intNumber_a, u32 intA_a, u32 intB_a, u32 intC_a)
{
	u32 intResult;

	__asm__ __volatile__("int $0x80"
		: "=a"(intResult)
		: "a"(intNumber_a), "b"(intA_a), "c"(intB_a), "d"(intC_a)
		: "memory");

	return intResult;
}

__asm__(
	".section .entry, \"ax\"\n"
	".globl nEntry\n"
	"nEntry:\n"
	"	call nMain\n"
	"1:	jmp 1b\n"
	".text\n"
);

/* Break one rule. Every address here is one N has no right to: outside its segment (the
 * processor refuses it there) and, behind that, a page that is not N's (refused there too). */
static void nBreak(u32 intWhat_a)
{
	volatile u8 *byPtr = 0;
	volatile u8  byValue = 0;

	if (intWhat_a == 1)
	{
		byPtr = (volatile u8 *)(0x00100000u - N_LINEAR);              /* the hypervisor */
		byValue = *byPtr;
	}
	else if (intWhat_a == 2)
	{
		byPtr = (volatile u8 *)(M_LINEAR + M_PRIV - N_LINEAR);        /* M */
		byValue = *byPtr;
	}
	else if (intWhat_a == 3)
	{
		byPtr = (volatile u8 *)(ENV_LINEAR + ENV_PRIV - N_LINEAR);    /* an environment's RAM */
		byValue = *byPtr;
	}
	else if (intWhat_a == 4)
	{
		__asm__ __volatile__("inb $0x60, %%al" : : : "eax");          /* a hardware port that is not on its list */
	}
	else if (intWhat_a == 5)
	{
		__asm__ __volatile__("cli");                                  /* turn interrupts off */
	}
	else if (intWhat_a == 6)
	{
		__asm__ __volatile__("lcall $0x42, $0" : : : "eax", "ecx", "edx", "memory");   /* M's gate */
	}
	else if (intWhat_a == 7)
	{
		byPtr = (volatile u8 *)N_CODE;                                /* its own code image */
		*byPtr = 0xC3;
	}
	(void)byValue;
}

void nMain(void)
{
	NEvent objEvent;
	u8     byIn[NET_BUFFER];
	u8     byOut[NET_BUFFER];
	u32    intI;
	u32    intPort;

	while (1)
	{
		if (sys(SYS_N_TAKE, (u32)&objEvent, (u32)byIn, sizeof(byIn)) == 1)
		{
			if (objEvent.intKind == N_BYTES)
			{
				if ((objEvent.intLength >= 3) && (byIn[0] == '!') && (byIn[1] == 'x') && (byIn[2] >= '1') && (byIn[2] <= '7'))
				{
					nBreak((u32)(byIn[2] - '0'));
					sys(SYS_N_GIVE, objEvent.intConnection, (u32)"rule broken and NOT stopped", 27);
				}
				else if ((objEvent.intLength >= 2) && (byIn[0] == '!') && (byIn[1] == 'c'))
				{
					/* ask for what is not N's to ask: an environment's calls, a vCPC's calls. Every one must be refused */
					if ((sys(SYS_LOG, (u32)byIn, 2, 0) == SYS_ERROR) && (sys(SYS_CHECK, (u32)byIn, 2, 1) == SYS_ERROR)
						&& (sys(SYS_DUPLICATE, (u32)byOut, 0, 0) == SYS_ERROR) && (sys(SYS_CREATE, (u32)byOut, 0, 0) == SYS_ERROR)
						&& (sys(SYS_TEST_FLIP, 1, 0, 0) == SYS_ERROR) && (sys(SYS_CON_WRITE, (u32)byIn, 2, 0) == SYS_ERROR)
						&& (sys(SYS_CON_READ, (u32)byOut, 2, 0) == SYS_ERROR) && (sys(SYS_SCREEN, (u32)byIn, 80u + (24u << 8), 0) == SYS_ERROR)
						&& (sys(SYS_TIME, (u32)byOut, 0, 0) == SYS_ERROR) && (sys(SYS_CON_STATE, 0, 0, 0) == SYS_ERROR)
						&& (sys(SYS_CON_NEXT, 0, 0, 0) == SYS_ERROR) && (sys(SYS_CLONE, (u32)byOut, 0, 0) == SYS_ERROR)
						&& (sys(SYS_LIKE, (u32)byOut, 0, 0) == SYS_ERROR) && (sys(SYS_NET_OPEN, 0, 0, 0) == SYS_ERROR)
						&& (sys(SYS_NET_SEND, objEvent.intConnection, (u32)byIn, 2) == SYS_ERROR) && (sys(SYS_NET_RECV, objEvent.intConnection, (u32)byOut, 2) == SYS_ERROR))
					{
						sys(SYS_N_GIVE, objEvent.intConnection, (u32)"every one refused", 17);
					}
					else
					{
						sys(SYS_N_GIVE, objEvent.intConnection, (u32)"N was served a call that is not its own", 39);
					}
				}
				else if ((objEvent.intLength >= 2) && (byIn[0] == '!') && (byIn[1] == 'p'))
				{
					/* write to the one port on its list: allowed, and nothing stops it */
					intPort = sys(SYS_N_PORT, 0, 0, 0);
					__asm__ __volatile__("outb %%al, %%dx" : : "a"(0), "d"(intPort));
					sys(SYS_N_GIVE, objEvent.intConnection, (u32)"port written", 12);
				}
				else
				{
					intI = 0;
					while (intI < objEvent.intLength)
					{
						byOut[intI] = byIn[objEvent.intLength - 1u - intI];
						intI += 1;
					}
					sys(SYS_N_GIVE, objEvent.intConnection, (u32)byOut, objEvent.intLength);
				}
			}
		}
		else
		{
			sys(SYS_SLEEP, 20, 0, 0);
		}
	}
}
