/* cnode - the hypervisor ("1."). Ring 0. Boots on the metal and owns the machine.
 *
 * Three rings are used:
 *   ring 0   the hypervisor (this file)
 *   ring 1   M.: the keys and the secured mailboxes (m.c)
 *   ring 2   the environments (user.c)
 *
 * Two mechanisms make the walls, and both are needed:
 *   - Segments. Ring 1 and ring 2 code and data segments have a base above the hypervisor's
 *     memory, so nothing in ring 1 or 2 can form an address that reaches the hypervisor.
 *     The ring 2 base is above all of M as well, so an environment cannot reach M. Paging
 *     alone cannot do this: to the page tables rings 0, 1 and 2 are all "supervisor".
 *   - Paging. Every environment has its own page directory holding only its own RAM, the
 *     shared read-only code image, and M. No other environment's RAM is in it. CR0.WP makes
 *     read-only pages read-only for every ring.
 *
 * RAM. The hypervisor keeps one pool of free pages. An environment's RAM comes out of it
 * when the environment is made. Everything else is M's: M's heap is given a page from the
 * pool the moment M first touches it, so the heap is as big as the RAM that is left.
 *
 * What an environment can ask the hypervisor (int 0x80): log, report a check, yield, exit,
 * "duplicate me" (another of me: a slightly different id, the keys I was started with) and
 * "create a new one of my type" (a new id, new keys). Everything to do with keys, stored
 * data and mailboxes it asks of M through a call gate, and the hypervisor is not involved.
 *
 * The hypervisor stops any environment that faults - including a fault M takes while
 * serving that environment - and carries on.
 *
 * ZOSCII core: MIT.
 */

#include "shared.h"

#define MAX_CONTEXTS     M_MAX_ENVS
#define IDENTITY_PDES    32u
#define IDENTITY_BYTES   0x08000000u
#define PHYS_START       0x01000000u
#define PAGE_BYTES       4096u
#define POOL_RESERVE     (4u * 1024u * 1024u)        /* kept back from M's heap for page tables and new environments */

#define STATE_FREE       0
#define STATE_RUNNABLE   1
#define STATE_EXITED     2
#define STATE_FAULTED    3

#define PTE_RO           0x01u                       /* present; read-only for every ring (CR0.WP) */
#define PTE_RW           0x03u                       /* present, writable; no ring 3 access */
#define PTE_USER_RO      0x05u                       /* present, read-only, ring 3 may read: N's code and nothing else */   /* <--- NEW */
#define PTE_USER_RW      0x07u                       /* present, writable, ring 3 may use: N's RAM and nothing else */   /* <--- NEW */
#define TSS_BYTES        104u                        /* the task segment itself; the port permission map follows it */   /* <--- NEW */
#define TSS_PORT_BYTES   8193u                       /* a bit for each of the 65536 ports, and the byte that ends the map */   /* <--- NEW */
#define NET_CONNS        16u                         /* connections between vCPCs and N at one time */   /* <--- NEW */
#define CONN_FREE        0u   /* <--- NEW */
#define CONN_OPEN        1u   /* <--- NEW */
#define CONN_CLOSING     2u                          /* its vCPC has let it go; N has not been told yet */   /* <--- NEW */

#define VEC_GP           13u
#define VEC_PF           14u
#define VEC_IRQ          32u                         /* hardware interrupts 0 to 15 arrive at vectors 32 to 47 */   /* <--- NEW */
#define VEC_TIMER        32u                         /* <--- NEW */
#define TIMER_HZ         100u                        /* a vCPC's turn ends at the next tick */   /* <--- NEW */
#define VEC_SYSCALL      128u
#define VEC_MRETURN      129u

#define EXPECTED_CHECKS  83                          /* <--- CHANGED (was 82: one more check, M making keys) */

#define CON_WRITE_MAX    4096u                       /* the most a vCPC may write to the console in one call */   /* <--- NEW */
#define KEY_RING         256u                        /* typed bytes waiting for the vCPC that has the console */   /* <--- NEW */
#define VGA_TEXT         0x000B8000u                 /* the PC's 80 x 25 text screen */   /* <--- NEW */
#define VGA_COLS         80u   /* <--- NEW */
#define VGA_ROWS         25u   /* <--- NEW */

typedef struct
{
	u32 intGs;
	u32 intFs;
	u32 intEs;
	u32 intDs;
	u32 intEdi;
	u32 intEsi;
	u32 intEbp;
	u32 intEspDummy;
	u32 intEbx;
	u32 intEdx;
	u32 intEcx;
	u32 intEax;
	u32 intVector;
	u32 intError;
	u32 intEip;
	u32 intCs;
	u32 intEflags;
	u32 intUserEsp;
	u32 intSs;
}
TrapFrame;

typedef struct
{
	char      strId[ENV_ID_BYTES];
	int       intState;
	int       intParent;
	int       intChildCount;
	u32       intProgram;
	u32       intPageDir;
	u32       intPrivatePhys;
	u32       intPrivateBytes;
	u32       intTester;
	u32       intExitCode;
	u32       intFaultVector;
	u32       intFaultAddr;
	u32       intFaultEip;
	u32       intFaultRing;
	u32       intCodeBase;                              /* its code image: where it sees it, where it is, how long */   /* <--- NEW */
	u32       intCodePhys;   /* <--- NEW */
	u32       intCodeBytes;   /* <--- NEW */
	u64       intWake;                                  /* asleep until the clock reaches this (0: not asleep) */   /* <--- NEW */
	u32       intPrivateBase;                           /* where it sees its own RAM (ENV_PRIV; N: N_PRIV) */   /* <--- NEW */
	u32       intRing;                                  /* 2 an environment, 3 N */   /* <--- NEW */
	int       blnNet;                                   /* a vCPC that has been given the network */   /* <--- NEW */
	int       blnControl;                               /* the control vCPC (0): the one the node's own asks are served to */   /* <--- NEW */
	int       blnSpare;                                 /* vCPC mode: it has ended and its place in the table may be used again */   /* <--- NEW */
	u32       intKids;                                  /* how many duplicates and like versions it has had: the next is this + 1, never used again */   /* <--- NEW */
	TrapFrame objFrame;
}
Context;

typedef struct   /* <--- NEW (a connection between a vCPC and N: the bytes waiting each way are the hypervisor's to keep) */
{
	u32  intNumber;
	u32  intState;
	int  intEnv;
	u8  *byToN;
	u32  intToNLen;
	u8  *byToE;
	u32  intToELen;
	int  blnToldOpen;
}
NetConn;

typedef struct
{
	u16 intLimit;
	u32 intBase;
}
__attribute__((packed)) TablePointer;

typedef struct
{
	u16 intOffsetLo;
	u16 intSelector;
	u8  byZero;
	u8  byType;
	u16 intOffsetHi;
}
__attribute__((packed)) IdtGate;

extern u8   g_byKernelEnd[];
extern u8   g_byMImage[];
extern u8   g_byMImageEnd[];
extern u8   g_byNImage[];   /* <--- NEW */
extern u8   g_byNImageEnd[];   /* <--- NEW */
extern u8   g_byTrapStackTop[];
extern u8   g_byUserImage[];
extern u8   g_byUserImageEnd[];
extern u8   g_byVcpcImage[];   /* <--- NEW */
extern u8   g_byVcpcImageEnd[];   /* <--- NEW */
extern u32  g_arrIrqStub[16];   /* <--- NEW */
extern u32  g_arrIsrStub[32];
extern u32  g_intIsrMReturn;
extern u32  g_intIsrSyscall;

extern void ctxEnter(TrapFrame *objFrame_a);
extern void ctxLeave(void) __attribute__((noreturn));
extern void gdtFlush(void *objPointer_a);
extern void idtLoad(void *objPointer_a);
extern void tssLoad(void);

static Context   g_arrContext[MAX_CONTEXTS];
static int       g_intContextCount = 0;
static int       g_intCurrent = -1;
static int       g_intTopNext = 2;

static u64       g_arrGdt[11];   /* <--- CHANGED (was 9: two more, N's code and data) */
static IdtGate   g_arrIdt[256];
static u32       g_arrKernelDir[1024] __attribute__((aligned(4096)));
static u32       g_arrTss[(TSS_BYTES + TSS_PORT_BYTES + 3u) / 4u];   /* <--- CHANGED (was 26 words: the port permission map follows the task segment) */

static TrapFrame g_objHyperFrame;
static int       g_blnHyper = 0;
static u32       g_intHeapPages = 0;
static u32       g_intLastCr2 = 0;
static u32       g_intMCodeBytes = 0;
static u32       g_intMCodePhys = 0;
static u32       g_intMPrivPhys = 0;
static u32       g_intPhysLimit = 0;
static u32       g_intPhysNext = PHYS_START;
static u32       g_intUserImageBytes = 0;
static u32       g_intUserImagePhys = 0;
static MState   *g_objMState = 0;

static u64       g_intRngState = 0;
static int       g_intFailed = 0;
static int       g_intPassed = 0;

/* vCPC mode ("vcpc" on the command line): the console, the clock, CyborgOS's files */   /* <--- NEW (to the end of this block) */
static u8        g_arrKeyRing[KEY_RING];
static u32       g_intKeyHead = 0;
static u32       g_intKeyTail = 0;
static int       g_blnKeyCtrl = 0;
static int       g_blnKeyExtended = 0;
static int       g_blnKeyShift = 0;
static int       g_blnKeyCaps = 0;
static int       g_blnVcpcMode = 0;
static u32       g_intBootSeconds = 0;
static u32       g_intHalts = 0;
static int       g_intConsole = -1;
static u32       g_intConsoleChanges = 0;
static u32       g_arrSpareBytes[MAX_CONTEXTS];
static u32       g_arrSparePhys[MAX_CONTEXTS];
static NetConn   g_arrConn[NET_CONNS];
static u32       g_intConnTurn = 0;
static int       g_blnEscHeld = 0;
static int       g_intControl = -1;
static u64       g_intEscAt = 0;
static u32       g_intStopped = 0;
static int       g_intNet = -1;
static u32       g_intNImageBytes = 0;
static u32       g_intNImagePhys = 0;
static u32       g_intPreempted = 0;
static u32       g_intSpares = 0;
static u32       g_intSysBytes = 0;
static u32       g_intSysPhys = 0;
static u32       g_intTicks = 0;
static u32       g_intTscPerMs = 0;
static u64       g_intTscStart = 0;
static u32       g_intVcpcImageBytes = 0;
static u32       g_intVcpcImagePhys = 0;
static char      g_strVcpcArgs[ARGS_MAX];

static void assertTrue(const char *strName_a, int blnCond_a);
static void checkReport(const char *strWho_a, const char *strText_a, u32 intLen_a, int blnOk_a);
static void clockCalibrate(void);   /* <--- NEW */
static u64 clockMicros(void);   /* <--- NEW */
static u32 clockSeconds(void);   /* <--- NEW */
static u32 cmosRead(u32 intRegister_a);   /* <--- NEW */
static void consoleDraw(const u8 *byCells_a, u32 intCols_a, u32 intRows_a, u32 intX_a, u32 intY_a);   /* <--- NEW */
static void consoleControl(void);   /* <--- NEW */
static void consoleInput(u32 intByte_a);   /* <--- NEW */
static void consoleKey(u32 intByte_a);   /* <--- NEW */
static void consoleNext(void);   /* <--- NEW */
static void consolePoll(void);   /* <--- NEW */
static void consoleScan(u32 intCode_a);   /* <--- NEW */
static u32 consoleTake(u8 *byRoom_a, u32 intMax_a);   /* <--- NEW */
static void consoleText(u32 intRow_a, const char *strText_a, const char *strMore_a);   /* <--- NEW */
static int contextBoot(int intParent_a, const char *strId_a, u32 intProgram_a, u32 intArg_a, u32 intBytes_a);
static void contextFrameReset(int intContext_a);
static void contextRun(int intContext_a);
static u64 divU64(u64 intValue_a, u32 intBy_a);   /* <--- NEW */
static void gdtInit(void);
static u64 gdtSegment(u32 intBase_a, u32 intLimit_a, u32 intAccess_a);
static void heapLimitSet(void);
static void hvChildId(int intParent_a, char *strOut_a);
static void hvSchedule(void);
static void hvStep(int intContext_a);
static int hvSyscall(int intContext_a);
static void idtInit(void);
static u32 keyGive(int intContext_a, u8 *byStart_a);
static int keyTraceFound(const u8 *byHay_a, u32 intHayLen_a, const u8 *byKey_a);
static void memCopy(u8 *byDst_a, const u8 *bySrc_a, u32 intLen_a);
static void memFill(u8 *byDst_a, u8 byValue_a, u32 intLen_a);
static int memFind(const u8 *byHay_a, u32 intHayLen_a, const u8 *byNeedle_a, u32 intNeedleLen_a);
static int memSame(const u8 *byA_a, const u8 *byB_a, u32 intLen_a);
static u8 *mHeap(u32 intOffset_a);
static u32 mHyper(u32 intOp_a, u32 intA_a, u32 intB_a);
static void mInit(void);
static void multibootRead(u32 *arrInfo_a);   /* <--- NEW */
static int netBoot(void);   /* <--- NEW */
static void netCloseAll(int intContext_a);   /* <--- NEW */
static NetConn *netConn(u32 intNumber_a);   /* <--- NEW */
static u32 netForN(u32 intNumber_a, u32 intA_a, u32 intB_a, u32 intC_a);   /* <--- NEW */
static u32 netForVcpc(int intContext_a, u32 intNumber_a, u32 intA_a, u32 intB_a, u32 intC_a);   /* <--- NEW */
static void netPorts(int blnAllow_a);   /* <--- NEW */
static void netToggle(void);   /* <--- NEW */
static u32 nodeAsk(u32 intOp_a, NodeAsk *objAsk_a);   /* <--- NEW */
static void numberText(u32 intValue_a, char *strOut_a);
static int pageMap(u32 intPageDir_a, u32 intVirt_a, u32 intPhys_a, u32 intBytes_a, u32 intFlags_a);
static void pagingInit(void);
static void panic(const char *strText_a, u32 intValue_a);
static u32 physAlloc(u32 intBytes_a);
static void probeRun(const char *strName_a, u32 intProgram_a, u32 intArg_a, u32 intBytes_a, u32 intVector_a, u32 intAddr_a, u32 intRing_a);
static void qmExit(int blnOk_a);
static void ramGive(int intContext_a);   /* <--- NEW */
static u32 ramTake(u32 intBytes_a);   /* <--- NEW */
static u32 rngByte(void);
static u32 rngNext(void);
static void runTests(void);
static void serialDec(u32 intValue_a);
static void serialHex(u32 intValue_a);
static void serialInit(void);
static void serialPutc(char chValue_a);
static void serialWrite(const char *strText_a);
static void serialWriteN(const char *strText_a, u32 intLen_a);
static void serialWriteRaw(const char *strText_a, u32 intLen_a);   /* <--- NEW */
static void strCopy(char *strDst_a, const char *strSrc_a, u32 intMax_a);
static u32 strLen(const char *strText_a);
static void testSection(const char *strName_a);
static void timerInit(void);   /* <--- NEW */
static u8 *userPtr(int intContext_a, u32 intPtr_a, u32 intLen_a, int blnWrite_a);
static int vcpcChildId(int intParent_a, char chKind_a, char *strOut_a);   /* <--- NEW */
static int vcpcClone(int intContext_a, char *strNew_a, int blnSelf_a);   /* <--- NEW */
static void vcpcEnd(int intContext_a);   /* <--- NEW */
static int vcpcLike(int intContext_a, char *strNew_a, const u8 *byArgs_a);   /* <--- NEW */
static void vcpcMain(void);   /* <--- NEW */

static inline u8 inb(u16 intPort_a)
{
	u8 byResult;

	__asm__ __volatile__("inb %1, %0" : "=a"(byResult) : "Nd"(intPort_a));

	return byResult;
}

static inline void outb(u16 intPort_a, u8 byValue_a)
{
	__asm__ __volatile__("outb %0, %1" : : "a"(byValue_a), "Nd"(intPort_a));
}

static inline u64 rdtsc(void)
{
	u32 intLo;
	u32 intHi;

	__asm__ __volatile__("rdtsc" : "=a"(intLo), "=d"(intHi));

	return ((u64)intHi << 32) | intLo;
}

static inline u32 readCr0(void)
{
	u32 intResult;

	__asm__ __volatile__("mov %%cr0, %0" : "=r"(intResult));

	return intResult;
}

static inline u32 readCr2(void)
{
	u32 intResult;

	__asm__ __volatile__("mov %%cr2, %0" : "=r"(intResult));

	return intResult;
}

static inline u32 readTr(void)
{
	u16 intResult;

	__asm__ __volatile__("str %0" : "=r"(intResult));

	return (u32)intResult;
}

static inline void writeCr3(u32 intValue_a)
{
	__asm__ __volatile__("mov %0, %%cr3" : : "r"(intValue_a));
}

static void assertTrue(const char *strName_a, int blnCond_a)
{
	checkReport("1", strName_a, strLen(strName_a), blnCond_a);
}

static void checkReport(const char *strWho_a, const char *strText_a, u32 intLen_a, int blnOk_a)
{
	if (blnOk_a)
	{
		g_intPassed += 1;
		serialWrite("  [PASS] ");
	}
	else
	{
		g_intFailed += 1;
		serialWrite("  [FAIL] ");
	}
	serialWrite(strWho_a);
	serialWrite(". ");
	serialWriteN(strText_a, intLen_a);
	serialWrite("\n");
}

/* How fast the cycle counter runs, measured against the PC's timer chip (channel 2, 10 ms). */   /* <--- NEW */
static void clockCalibrate(void)
{
	u64 intStart;
	u64 intEnd;
	u32 intLoops = 0;

	outb(0x61, (u8)((inb(0x61) & 0xFDu) | 0x01u));    /* timer 2 gate on, speaker off */
	outb(0x43, 0xB0);                                 /* channel 2, low then high byte, one shot */
	outb(0x42, 0x9C);                                 /* 11932 counts of 1193182 Hz = 10 ms */
	outb(0x42, 0x2E);
	intStart = rdtsc();
	while (((inb(0x61) & 0x20u) == 0) && (intLoops < 50000000u))
	{
		intLoops += 1;
	}
	intEnd = rdtsc();

	g_intTscPerMs = (u32)divU64(intEnd - intStart, 10u);
	if (g_intTscPerMs == 0)
	{
		g_intTscPerMs = 1000000u;
	}
	g_intTscStart = rdtsc();
}

/* Microseconds since the clock was set going. */   /* <--- NEW */
static u64 clockMicros(void)
{
	return divU64((rdtsc() - g_intTscStart) * 1000u, g_intTscPerMs);
}

/* The PC's own clock, as seconds since 1970; 0 if it gives nothing sensible. */   /* <--- NEW */
static u32 clockSeconds(void)
{
	static const u32 arrBefore[12] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
	u32 intResult = 0;
	u32 intTries = 0;
	u32 intB;
	u32 intSec;
	u32 intMin;
	u32 intHour;
	u32 intDay;
	u32 intMonth;
	u32 intYear;
	u32 intDays;

	while (((cmosRead(0x0A) & 0x80u) != 0) && (intTries < 100000u))   /* an update is in progress */
	{
		intTries += 1;
	}
	intSec = cmosRead(0x00);
	intMin = cmosRead(0x02);
	intHour = cmosRead(0x04);
	intDay = cmosRead(0x07);
	intMonth = cmosRead(0x08);
	intYear = cmosRead(0x09);
	intB = cmosRead(0x0B);

	if ((intB & 0x04u) == 0)                          /* the values are BCD */
	{
		intSec = ((intSec >> 4) * 10u) + (intSec & 15u);
		intMin = ((intMin >> 4) * 10u) + (intMin & 15u);
		intHour = (((intHour & 0x70u) >> 4) * 10u) + (intHour & 15u) + (intHour & 0x80u);
		intDay = ((intDay >> 4) * 10u) + (intDay & 15u);
		intMonth = ((intMonth >> 4) * 10u) + (intMonth & 15u);
		intYear = ((intYear >> 4) * 10u) + (intYear & 15u);
	}
	if (((intB & 0x02u) == 0) && ((intHour & 0x80u) != 0))   /* 12 hour clock, afternoon */
	{
		intHour = ((intHour & 0x7Fu) + 12u) % 24u;
	}
	intHour &= 0x7Fu;
	intYear += 2000u;

	if ((intMonth >= 1) && (intMonth <= 12) && (intDay >= 1) && (intDay <= 31) && (intHour < 24) && (intMin < 60) && (intSec < 62))
	{
		intDays = ((intYear - 1970u) * 365u) + ((intYear - 1969u) / 4u) + arrBefore[intMonth - 1u] + (intDay - 1u);
		if (((intYear % 4u) == 0) && (intMonth > 2))
		{
			intDays += 1;
		}
		intResult = (intDays * 86400u) + (intHour * 3600u) + (intMin * 60u) + intSec;
	}

	return intResult;
}

static u32 cmosRead(u32 intRegister_a)   /* <--- NEW */
{
	outb(0x70, (u8)intRegister_a);

	return (u32)inb(0x71);
}

/* The console goes to the control vCPC (Esc twice, or the vCPC that had it has ended). */   /* <--- NEW */
static void consoleControl(void)
{
	if (g_intConsole != g_intControl)
	{
		g_intConsole = g_intControl;
		g_intConsoleChanges += 1;
		g_intKeyHead = 0;
		g_intKeyTail = 0;
	}
}

/* A byte as it was typed. Esc is held back for a moment: a second Esc straight after it is the
 * hypervisor's own (the console goes to the control vCPC); anything else, and the Esc and the
 * byte both go to the vCPC that has the console (so a terminal's arrow keys are untouched). */   /* <--- NEW */
static void consoleInput(u32 intByte_a)
{
	if (g_blnEscHeld)
	{
		g_blnEscHeld = 0;
		if (intByte_a == 27u)
		{
			consoleControl();
		}
		else
		{
			consoleKey(27);
			consoleKey(intByte_a);
		}
	}
	else if (intByte_a == 27u)
	{
		g_blnEscHeld = 1;
		g_intEscAt = clockMicros();
	}
	else
	{
		consoleKey(intByte_a);
	}
}

/* Draw a vCPC's text page on the PC's text screen and put the cursor where the vCPC's is. */   /* <--- NEW */
static void consoleDraw(const u8 *byCells_a, u32 intCols_a, u32 intRows_a, u32 intX_a, u32 intY_a)
{
	u16 *arrScreen = (u16 *)VGA_TEXT;
	u32  intRow = 0;
	u32  intCol;
	u32  intCell;
	u32  intAt;

	while (intRow < VGA_ROWS)
	{
		intCol = 0;
		while (intCol < VGA_COLS)
		{
			intCell = ' ';
			if ((intRow < intRows_a) && (intCol < intCols_a))
			{
				intCell = byCells_a[(intRow * intCols_a) + intCol];
				if (intCell == 0)
				{
					intCell = ' ';
				}
			}
			arrScreen[(intRow * VGA_COLS) + intCol] = (u16)(0x0700u | intCell);
			intCol += 1;
		}
		intRow += 1;
	}

	if (intX_a >= VGA_COLS)
	{
		intX_a = VGA_COLS - 1u;
	}
	if (intY_a >= VGA_ROWS)
	{
		intY_a = VGA_ROWS - 1u;
	}
	intAt = (intY_a * VGA_COLS) + intX_a;
	outb(0x3D4, 0x0E);
	outb(0x3D5, (u8)(intAt >> 8));
	outb(0x3D4, 0x0F);
	outb(0x3D5, (u8)intAt);
}

/* One typed byte, kept for the vCPC that has the console. */   /* <--- NEW */
static void consoleKey(u32 intByte_a)
{
	u32 intNext = (g_intKeyHead + 1u) % KEY_RING;

	if (intNext != g_intKeyTail)
	{
		g_arrKeyRing[g_intKeyHead] = (u8)intByte_a;
		g_intKeyHead = intNext;
	}
}

/* The console goes to the next vCPC that is running (F12 on the keyboard, Control + ] on the
 * serial line, or when the vCPC that had it ends). Keys typed for the old one are dropped. */   /* <--- NEW */
static void consoleNext(void)
{
	int intI = 1;
	int intPick = -1;
	int intTry;

	while ((intI <= g_intContextCount) && (intPick < 0))
	{
		intTry = ((g_intConsole < 0 ? 0 : g_intConsole) + intI) % g_intContextCount;
		if ((g_arrContext[intTry].intState == STATE_RUNNABLE) && (g_arrContext[intTry].intProgram == PROG_VCPC))
		{
			intPick = intTry;
		}
		intI += 1;
	}

	if (intPick != g_intConsole)
	{
		g_intConsole = intPick;
		g_intConsoleChanges += 1;
		g_intKeyHead = 0;
		g_intKeyTail = 0;
	}
}

/* Look for typed bytes: the serial line (as they come) and the keyboard (scan codes). */   /* <--- NEW */
static void consolePoll(void)
{
	u32 intStatus;
	u32 intByte;
	u32 intLoops = 0;

	while (((inb(0x3F8 + 5) & 0x01u) != 0) && (intLoops < 64u))
	{
		intByte = inb(0x3F8);
		if (intByte == 0x1Du)
		{
			consoleNext();
		}
		else if (intByte == 0x1Cu)   /* <--- NEW (Control + \: the network given to, or taken from, the vCPC that has the console) */
		{
			netToggle();
		}
		else
		{
			consoleInput(intByte);   /* <--- CHANGED (was consoleKey: Esc twice is the hypervisor's) */
		}
		intLoops += 1;
	}

	intLoops = 0;
	intStatus = inb(0x64);
	while (((intStatus & 0x01u) != 0) && (intStatus != 0xFFu) && (intLoops < 64u))
	{
		intByte = inb(0x60);
		if ((intStatus & 0x20u) == 0)                 /* (a byte from the mouse port is dropped) */
		{
			consoleScan(intByte);
		}
		intStatus = inb(0x64);
		intLoops += 1;
	}

	if (g_blnEscHeld && ((clockMicros() - g_intEscAt) > 250000u))   /* (a single Esc: on its way after a quarter of a second) */
	{
		g_blnEscHeld = 0;
		consoleKey(27);
	}
}

/* One keyboard scan code (set 1, a US keyboard) turned into what a terminal would send:
 * the character, Control + a letter as its control code, the arrows as ESC [ A B C D. */   /* <--- NEW */
static void consoleScan(u32 intCode_a)
{
	static const char strPlain[] = "\0\0331234567890-=\b\tqwertyuiop[]\r\0asdfghjkl;'`\0\\zxcvbnm,./\0*\0 ";
	static const char strShift[] = "\0\033!@#$%^&*()_+\b\tQWERTYUIOP{}\r\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";
	u32 intKey = intCode_a & 0x7Fu;
	int blnDown = ((intCode_a & 0x80u) == 0);
	u32 intChar = 0;

	if (intCode_a == 0xE0u)
	{
		g_blnKeyExtended = 1;
	}
	else if (g_blnKeyExtended)
	{
		g_blnKeyExtended = 0;
		if (intKey == 0x1Du)
		{
			g_blnKeyCtrl = blnDown;
		}
		else if (blnDown)
		{
			if (intKey == 0x48u) { intChar = 'A'; }
			else if (intKey == 0x50u) { intChar = 'B'; }
			else if (intKey == 0x4Du) { intChar = 'C'; }
			else if (intKey == 0x4Bu) { intChar = 'D'; }
			if (intChar != 0)
			{
				consoleKey(27);
				consoleKey('[');
				consoleKey(intChar);
			}
			else if (intKey == 0x53u)
			{
				consoleKey(127);                      /* Delete */
			}
			else if (intKey == 0x1Cu)
			{
				consoleKey(13);                       /* the keypad's Enter */
			}
		}
	}
	else if ((intKey == 0x2Au) || (intKey == 0x36u))
	{
		g_blnKeyShift = blnDown;
	}
	else if (intKey == 0x1Du)
	{
		g_blnKeyCtrl = blnDown;
	}
	else if (blnDown)
	{
		if (intKey == 0x3Au)
		{
			g_blnKeyCaps = !g_blnKeyCaps;
		}
		else if (intKey == 0x58u)
		{
			consoleNext();                            /* F12 */
		}
		else if (intKey == 0x57u)   /* <--- NEW */
		{
			netToggle();                              /* F11 */
		}
		else if (intKey < (sizeof(strPlain) - 1u))
		{
			intChar = (u32)(u8)(g_blnKeyShift ? strShift[intKey] : strPlain[intKey]);
			if (g_blnKeyCaps && (intChar >= 'a') && (intChar <= 'z'))
			{
				intChar -= 32u;
			}
			else if (g_blnKeyCaps && (intChar >= 'A') && (intChar <= 'Z'))
			{
				intChar += 32u;
			}
			if (g_blnKeyCtrl && (intChar >= '@') && (intChar <= 'z'))
			{
				intChar &= 31u;
				consoleKey(intChar);
			}
			else if (intChar != 0)
			{
				consoleInput(intChar);   /* <--- CHANGED */
			}
		}
	}
}

/* Hand over the typed bytes that are waiting. */   /* <--- NEW */
static u32 consoleTake(u8 *byRoom_a, u32 intMax_a)
{
	u32 intResult = 0;

	while ((intResult < intMax_a) && (g_intKeyTail != g_intKeyHead))
	{
		byRoom_a[intResult] = g_arrKeyRing[g_intKeyTail];
		g_intKeyTail = (g_intKeyTail + 1u) % KEY_RING;
		intResult += 1;
	}

	return intResult;
}

/* One row of the PC's text screen written by the hypervisor itself (bright on blue). */   /* <--- NEW */
static void consoleText(u32 intRow_a, const char *strText_a, const char *strMore_a)
{
	u16 *arrScreen = (u16 *)VGA_TEXT;
	u32  intCol = 0;

	while (intCol < VGA_COLS)
	{
		arrScreen[(intRow_a * VGA_COLS) + intCol] = 0x1F20u;
		intCol += 1;
	}
	intCol = 1;
	while ((*strText_a != 0) && (intCol < (VGA_COLS - 1u)))
	{
		arrScreen[(intRow_a * VGA_COLS) + intCol] = (u16)(0x1F00u | (u8)*strText_a);
		strText_a += 1;
		intCol += 1;
	}
	while ((strMore_a != 0) && (*strMore_a != 0) && (intCol < (VGA_COLS - 1u)))
	{
		arrScreen[(intRow_a * VGA_COLS) + intCol] = (u16)(0x1F00u | (u8)*strMore_a);
		strMore_a += 1;
		intCol += 1;
	}
}

/* Make an environment: its own page directory, its own RAM, a boot block, a ring 2 start
 * frame. It starts with no keys; M is told about it and keys are given through M. */
static int contextBoot(int intParent_a, const char *strId_a, u32 intProgram_a, u32 intArg_a, u32 intBytes_a)
{
	int        intResult = -1;
	Context   *objContext;
	BootBlock *objBoot;
	u32        intDir;
	u32        intPrivate;
	u32        intI;
	int        blnOk;
	int        intPlace = -1;   /* <--- NEW */

	/* vCPC mode: the place of one that has ended is used again (its id is not), and its page
	 * directory with it when the new one is of the same kind and size */   /* <--- NEW (to the directory below) */
	intI = 0;
	while (g_blnVcpcMode && (intI < (u32)g_intContextCount) && (intPlace < 0))
	{
		if (g_arrContext[intI].blnSpare)
		{
			intPlace = (int)intI;
		}
		intI += 1;
	}

	if (((intPlace >= 0) || (g_intContextCount < (int)MAX_CONTEXTS)) && (intBytes_a >= LOGIC_RAM))   /* <--- CHANGED */
	{
		if ((intPlace >= 0) && (g_arrContext[intPlace].intProgram == intProgram_a) && (g_arrContext[intPlace].intPrivateBytes == intBytes_a))
		{
			intDir = g_arrContext[intPlace].intPageDir;
		}
		else
		{
			intDir = physAlloc(PAGE_BYTES);
		}
		intPrivate = ramTake(intBytes_a);   /* <--- NEW (vCPC mode: the RAM of one that has ended is used again) */
		if (intPrivate == 0)   /* <--- NEW */
		{
			intPrivate = physAlloc(intBytes_a);
		}

		if ((intDir != 0) && (intPrivate != 0))
		{
			/* the hypervisor and M are present in every directory; segments keep ring 2 out of both */
			intI = 0;
			while (intI < IDENTITY_PDES)
			{
				((u32 *)intDir)[intI] = g_arrKernelDir[intI];
				intI += 1;
			}
			intI = M_LINEAR >> 22;
			while (intI < ((M_LINEAR + M_SPAN) >> 22))
			{
				((u32 *)intDir)[intI] = g_arrKernelDir[intI];
				intI += 1;
			}

			if (intProgram_a == PROG_VCPC)   /* <--- NEW (this branch: a vCPC's code is the vCPC image, and it sees CyborgOS's files) */
			{
				blnOk = pageMap(intDir, ENV_LINEAR + VCPC_CODE, g_intVcpcImagePhys, g_intVcpcImageBytes, PTE_RO);
				if (g_intSysBytes > 0)
				{
					blnOk = blnOk && pageMap(intDir, ENV_LINEAR + ENV_SYS, g_intSysPhys, g_intSysBytes, PTE_RO);
				}
			}
			else
			{
				blnOk = pageMap(intDir, ENV_LINEAR + ENV_CODE, g_intUserImagePhys, g_intUserImageBytes, PTE_RO);
			}
			blnOk = blnOk && pageMap(intDir, ENV_LINEAR + ENV_PRIV, intPrivate, intBytes_a, PTE_RW);

			if (blnOk)
			{
				if (intPlace >= 0)   /* <--- NEW */
				{
					intResult = intPlace;
				}
				else
				{
					intResult = g_intContextCount;
					g_intContextCount += 1;
				}

				objContext = &g_arrContext[intResult];
				objContext->blnControl = 0;   /* <--- NEW */
				objContext->blnSpare = 0;   /* <--- NEW */
				objContext->intKids = 0;   /* <--- NEW */
				strCopy(objContext->strId, strId_a, sizeof(objContext->strId));
				objContext->intState = STATE_RUNNABLE;
				objContext->intParent = intParent_a;
				objContext->intChildCount = 0;
				objContext->intProgram = intProgram_a;
				objContext->intPageDir = intDir;
				objContext->intPrivatePhys = intPrivate;
				objContext->intPrivateBytes = intBytes_a;
				objContext->intTester = 0;
				objContext->intExitCode = 0;
				objContext->intFaultVector = 0;
				objContext->intFaultAddr = 0;
				objContext->intFaultEip = 0;
				objContext->intFaultRing = 0;
				objContext->intCodeBase = (intProgram_a == PROG_VCPC) ? VCPC_CODE : ENV_CODE;   /* <--- NEW */
				objContext->intCodePhys = (intProgram_a == PROG_VCPC) ? g_intVcpcImagePhys : g_intUserImagePhys;   /* <--- NEW */
				objContext->intCodeBytes = (intProgram_a == PROG_VCPC) ? g_intVcpcImageBytes : g_intUserImageBytes;   /* <--- NEW */
				objContext->intWake = 0;   /* <--- NEW */
				objContext->intPrivateBase = ENV_PRIV;   /* <--- NEW */
				objContext->intRing = 2;   /* <--- NEW */
				objContext->blnNet = 0;   /* <--- NEW */

				objBoot = (BootBlock *)intPrivate;
				objBoot->intProgram = intProgram_a;
				objBoot->intArg = intArg_a;
				objBoot->intPrivateBytes = intBytes_a;
				strCopy(objBoot->strId, strId_a, sizeof(objBoot->strId));
				if (intProgram_a == PROG_VCPC)   /* <--- NEW (this block) */
				{
					objBoot->intSysBytes = g_intSysBytes;
					objBoot->intBootSeconds = g_intBootSeconds;
					strCopy(objBoot->strArgs, g_strVcpcArgs, sizeof(objBoot->strArgs));
				}

				strCopy(g_objMState->arrId[intResult], strId_a, ENV_ID_BYTES);
				mHyper(H_ENV_INIT, (u32)intResult, 0);

				contextFrameReset(intResult);

				if (intParent_a >= 0)
				{
					g_arrContext[intParent_a].intChildCount += 1;
				}
			}
		}
	}

	return intResult;
}

static void contextFrameReset(int intContext_a)
{
	Context *objContext = &g_arrContext[intContext_a];

	memFill((u8 *)&objContext->objFrame, 0, sizeof(TrapFrame));
	objContext->objFrame.intGs = SEL_EDATA;
	objContext->objFrame.intFs = SEL_EDATA;
	objContext->objFrame.intEs = SEL_EDATA;
	objContext->objFrame.intDs = SEL_EDATA;
	objContext->objFrame.intSs = SEL_EDATA;
	objContext->objFrame.intCs = SEL_ECODE;
	objContext->objFrame.intEip = objContext->intCodeBase;   /* <--- CHANGED (was ENV_CODE: a vCPC starts in its own image) */
	objContext->objFrame.intEflags = 0x00000002u;   /* interrupts off, IOPL 0 */
	if (objContext->intProgram == PROG_VCPC)   /* <--- NEW (a vCPC runs with interrupts on, so the timer can end its turn; with IOPL 0 it cannot turn them off) */
	{
		objContext->objFrame.intEflags |= 0x00000200u;
	}
	objContext->objFrame.intUserEsp = ENV_PRIV + (objContext->intPrivateBytes & ~15u) - 16u;
}

/* Switch to the environment's address space, tell M who is running and how much RAM is
 * left for its heap, and run the environment in ring 2 until it traps. */
static void contextRun(int intContext_a)
{
	g_intCurrent = intContext_a;
	g_objMState->intCurrent = (u32)intContext_a;
	heapLimitSet();
	writeCr3(g_arrContext[intContext_a].intPageDir);
	if (g_arrContext[intContext_a].intProgram == PROG_NET)   /* <--- NEW (N's port list is in force only while N runs) */
	{
		netPorts(1);
	}
	ctxEnter(&g_arrContext[intContext_a].objFrame);
	netPorts(0);   /* <--- NEW */
	g_intCurrent = -1;
	g_objMState->intCurrent = M_MAX_ENVS;
	writeCr3((u32)g_arrKernelDir);
}

/* A 64 bit number divided by a 32 bit one (the hypervisor is built with no library under it). */   /* <--- NEW */
static u64 divU64(u64 intValue_a, u32 intBy_a)
{
	u32 intHigh = (u32)(intValue_a >> 32);
	u32 intLow = (u32)intValue_a;
	u32 intQuotientHigh = intHigh / intBy_a;
	u32 intRemainder = intHigh % intBy_a;
	u32 intQuotientLow;

	__asm__ __volatile__("divl %4" : "=a"(intQuotientLow), "=d"(intRemainder) : "a"(intLow), "d"(intRemainder), "rm"(intBy_a) : "cc");

	return (((u64)intQuotientHigh) << 32) | intQuotientLow;
}

static void gdtInit(void)
{
	TablePointer objPointer;
	u32          intBase = (u32)g_arrTss;
	u32          intLimit = (TSS_BYTES + TSS_PORT_BYTES) - 1u;   /* <--- CHANGED (the task segment and its port permission map) */

	memFill((u8 *)g_arrTss, 0, sizeof(g_arrTss));
	g_arrTss[1] = (u32)g_byTrapStackTop;            /* esp0: where a trap into ring 0 lands */
	g_arrTss[2] = SEL_KDATA;                        /* ss0 */
	g_arrTss[3] = M_PRIV + M_PRIV_BYTES - 16u;      /* esp1: M's stack, where the call gate lands */
	g_arrTss[4] = SEL_MDATA;                        /* ss1 */
	g_arrTss[25] = TSS_BYTES << 16;                 /* the port permission map follows */   /* <--- CHANGED (was: no map) */
	memFill(((u8 *)g_arrTss) + TSS_BYTES, 0xFF, TSS_PORT_BYTES);   /* every port refused */   /* <--- NEW */

	g_arrGdt[0] = 0;
	g_arrGdt[1] = gdtSegment(0, 0xFFFFFFFFu, 0x9Au);              /* ring 0 code: everything */
	g_arrGdt[2] = gdtSegment(0, 0xFFFFFFFFu, 0x92u);              /* ring 0 data: everything */
	g_arrGdt[3] = gdtSegment(M_LINEAR, M_SEG_LIMIT, 0xBAu);       /* ring 1 code: M and above */
	g_arrGdt[4] = gdtSegment(M_LINEAR, M_SEG_LIMIT, 0xB2u);       /* ring 1 data: M and above */
	g_arrGdt[5] = gdtSegment(ENV_LINEAR, ENV_SEG_LIMIT, 0xDAu);   /* ring 2 code: the environment only */
	g_arrGdt[6] = gdtSegment(ENV_LINEAR, ENV_SEG_LIMIT, 0xD2u);   /* ring 2 data: the environment only */
	g_arrGdt[7] = ((u64)(intLimit & 0xFFFFu))
	            | (((u64)(intBase & 0xFFFFFFu)) << 16)
	            | (((u64)0x89u) << 40)
	            | (((u64)((intLimit >> 16) & 0xFu)) << 48)
	            | (((u64)((intBase >> 24) & 0xFFu)) << 56);
	/* call gate: ring 2 may call it; it enters M's code segment at M's entry, in ring 1 */
	g_arrGdt[8] = ((u64)(M_CODE & 0xFFFFu))
	            | (((u64)(SEL_MCODE & 0xFFF8u)) << 16)
	            | (((u64)0xCCu) << 40)
	            | (((u64)(M_CODE >> 16)) << 48);

	g_arrGdt[9] = gdtSegment(N_LINEAR, N_SEG_LIMIT, 0xFAu);       /* ring 3 code: N only */   /* <--- NEW */
	g_arrGdt[10] = gdtSegment(N_LINEAR, N_SEG_LIMIT, 0xF2u);      /* ring 3 data: N only */   /* <--- NEW */

	objPointer.intLimit = (u16)(sizeof(g_arrGdt) - 1u);
	objPointer.intBase = (u32)g_arrGdt;
	gdtFlush(&objPointer);
	tssLoad();
}

/* A code or data segment descriptor with a base and a last valid offset (4 KiB granular). */
static u64 gdtSegment(u32 intBase_a, u32 intLimit_a, u32 intAccess_a)
{
	u32 intPages = intLimit_a >> 12;

	return ((u64)(intPages & 0xFFFFu))
	     | (((u64)(intBase_a & 0xFFFFFFu)) << 16)
	     | (((u64)(intAccess_a & 0xFFu)) << 40)
	     | (((u64)((intPages >> 16) & 0xFu)) << 48)
	     | (((u64)0xCu) << 52)
	     | (((u64)((intBase_a >> 24) & 0xFFu)) << 56);
}

/* Tell M how far its heap may grow: what it has used, plus the RAM still free in the pool,
 * less a little kept back for page tables and new environments. */
static void heapLimitSet(void)
{
	u32 intFree = g_intPhysLimit - g_intPhysNext;
	u32 intLimit = (g_objMState->intHeapUsed + (PAGE_BYTES - 1u)) & ~(PAGE_BYTES - 1u);

	if (intFree > POOL_RESERVE)
	{
		intLimit += intFree - POOL_RESERVE;
	}
	if (intLimit > M_HEAP_SPAN)
	{
		intLimit = M_HEAP_SPAN;
	}
	g_objMState->intHeapLimit = intLimit;
}

/* A child's id is its parent's id plus an instance number; the parent itself is instance 1,
 * so the first child of 2 is 2-2. */
static void hvChildId(int intParent_a, char *strOut_a)
{
	const char *strParent = g_arrContext[intParent_a].strId;
	u32         intNumber = (u32)g_arrContext[intParent_a].intChildCount + 2u;
	u32         intPos = 0;
	char        strDigits[12];
	int         intDigit = 0;

	while ((strParent[intPos] != 0) && (intPos < 12))
	{
		strOut_a[intPos] = strParent[intPos];
		intPos += 1;
	}
	strOut_a[intPos] = '-';
	intPos += 1;

	while (intNumber > 0)
	{
		strDigits[intDigit] = (char)('0' + (intNumber % 10u));
		intNumber /= 10u;
		intDigit += 1;
	}
	while (intDigit > 0)
	{
		intDigit -= 1;
		strOut_a[intPos] = strDigits[intDigit];
		intPos += 1;
	}
	strOut_a[intPos] = 0;
}

/* Run every runnable environment in turn until none is left. */
static void hvSchedule(void)
{
	int intRounds = 0;
	int intRan = 1;
	int intI;

	while ((intRan > 0) && (intRounds < 100000))
	{
		intRan = 0;
		intI = 0;
		while (intI < g_intContextCount)
		{
			if (g_arrContext[intI].intState == STATE_RUNNABLE)
			{
				hvStep(intI);
				intRan += 1;
			}
			intI += 1;
		}
		intRounds += 1;
	}

	if (intRan > 0)
	{
		panic("scheduler gave up with environments still running, rounds", (u32)intRounds);
	}
}

/* Run one environment until it gives up its turn: it yields, exits, or is stopped for a
 * fault. Any other hypervisor call is served and the environment carries straight on.
 * Calls to M do not come through here at all. */
static void hvStep(int intContext_a)
{
	Context *objContext = &g_arrContext[intContext_a];
	u32      intRing;
	int      blnAgain = 1;

	while (blnAgain)
	{
		contextRun(intContext_a);
		intRing = objContext->objFrame.intCs & 3u;

		if ((objContext->objFrame.intVector == VEC_SYSCALL) && (intRing == objContext->intRing))   /* <--- CHANGED (was == 2u: N calls from ring 3) */
		{
			blnAgain = hvSyscall(intContext_a);
		}
		else if ((objContext->objFrame.intVector == VEC_TIMER) && (intRing == objContext->intRing))   /* <--- CHANGED */   /* <--- NEW (this branch: the timer ended its turn; it carries on next time round) */
		{
			blnAgain = 0;
			g_intPreempted += 1;
		}
		else
		{
			blnAgain = 0;
			objContext->intState = STATE_FAULTED;
			objContext->intFaultVector = objContext->objFrame.intVector;
			objContext->intFaultAddr = g_intLastCr2;
			objContext->intFaultEip = objContext->objFrame.intEip;
			objContext->intFaultRing = intRing;

			serialWrite("  [1.] stopped ");
			serialWrite(objContext->strId);
			serialWrite(". : fault ");
			serialDec(objContext->intFaultVector);
			if (intRing == 1u)
			{
				serialWrite(" inside M. while serving it,");
			}
			if (objContext->intFaultVector == VEC_PF)
			{
				serialWrite(" touching linear ");
				serialHex(objContext->intFaultAddr);
			}
			serialWrite(" at ");
			serialHex(objContext->intFaultEip);
			serialWrite("\n");
			if (g_blnVcpcMode)   /* <--- NEW */
			{
				consoleText(VGA_ROWS - 1u, (objContext->intProgram == PROG_NET) ? "Cyborg Node - stopped for a fault: " : "Cyborg Node - stopped for a fault: vCPC ", objContext->strId);
			}
		}
	}
}

/* Serve one hypervisor call. Returns 1 if the environment keeps its turn, 0 if it gave it up. */
static int hvSyscall(int intContext_a)
{
	Context   *objContext = &g_arrContext[intContext_a];
	TrapFrame *objFrame = &objContext->objFrame;
	u32        intNumber = objFrame->intEax;
	u32        intA = objFrame->intEbx;
	u32        intB = objFrame->intEcx;
	u32        intC = objFrame->intEdx;
	u32        intResult = SYS_ERROR;
	u32        intKeys;
	u32        intItem;
	u32        intChunk;
	u8        *byText;
	char       strNew[ENV_ID_BYTES];
	int        intNew = -1;
	int        blnResult = 1;
	int        blnVcpc = (objContext->intProgram == PROG_VCPC);   /* <--- NEW */
	u8        *byArgs;   /* <--- NEW */
	u64        intMicros;   /* <--- NEW */

	if (objContext->intProgram == PROG_NET)   /* <--- NEW (this branch: N is served its own calls, sleep, yield and exit, and nothing else) */
	{
		if ((intNumber == SYS_N_TAKE) || (intNumber == SYS_N_GIVE) || (intNumber == SYS_N_PORT))
		{
			intResult = netForN(intNumber, intA, intB, intC);
		}
		else if (intNumber == SYS_SLEEP)
		{
			objContext->intWake = clockMicros() + ((u64)(intA > 60000u ? 60000u : intA) * 1000u);
			intResult = 0;
			blnResult = 0;
		}
		else if (intNumber == SYS_YIELD)
		{
			intResult = 0;
			blnResult = 0;
		}
		else if (intNumber == SYS_EXIT)
		{
			objContext->intState = STATE_EXITED;
			objContext->intExitCode = intA;
			intResult = 0;
			blnResult = 0;
		}
	}
	else if (blnVcpc && (intNumber >= SYS_NET_OPEN) && (intNumber <= SYS_NET_CLOSE))   /* <--- NEW (this branch: the network, for a vCPC that has been given it) */
	{
		intResult = netForVcpc(intContext_a, intNumber, intA, intB, intC);
	}
	else if (intNumber == SYS_EXIT)
	{
		objContext->intState = STATE_EXITED;
		objContext->intExitCode = intA;
		intResult = 0;
		blnResult = 0;
	}
	else if ((intNumber == SYS_LOG) || (intNumber == SYS_LOGNUM))
	{
		byText = userPtr(intContext_a, intA, intB, 0);
		if (byText != 0)
		{
			serialWrite("  [");
			serialWrite(objContext->strId);
			serialWrite(".] ");
			serialWriteN((const char *)byText, intB);
			if (intNumber == SYS_LOGNUM)
			{
				serialWrite(": ");
				serialDec(intC);
			}
			serialWrite("\n");
			intResult = 0;
		}
	}
	else if (intNumber == SYS_CHECK)
	{
		byText = userPtr(intContext_a, intA, intB, 0);
		if (byText != 0)
		{
			checkReport(objContext->strId, (const char *)byText, intB, intC != 0);
			intResult = 0;
		}
	}
	else if (intNumber == SYS_YIELD)
	{
		intResult = 0;
		blnResult = 0;
	}
	else if ((intNumber == SYS_DUPLICATE) || (intNumber == SYS_CREATE))
	{
		byText = userPtr(intContext_a, intA, ENV_ID_BYTES, 1);
		if (byText != 0)
		{
			if (intNumber == SYS_DUPLICATE)
			{
				/* another of the same: a slightly different id, the keys the original was started with */
				hvChildId(intContext_a, strNew);
				intNew = contextBoot(intContext_a, strNew, objContext->intProgram, intB, objContext->intPrivateBytes);
				if (intNew >= 0)
				{
					if (mHyper(H_ENV_DUPLICATE, (u32)intNew, (u32)intContext_a) != 0)
					{
						g_arrContext[intNew].intState = STATE_FREE;
						intNew = -1;
					}
				}
			}
			else
			{
				/* a new one of the same type: a new id, and as many new keys as the original was started with */
				numberText((u32)g_intTopNext, strNew);
				intNew = contextBoot(-1, strNew, objContext->intProgram, intB, objContext->intPrivateBytes);
				if (intNew >= 0)
				{
					g_intTopNext += 1;
					intKeys = mHyper(H_BOOT_COUNT, (u32)intContext_a, 0);
					while ((intKeys > 0) && (intKeys != M_ERROR))
					{
						keyGive(intNew, 0);
						intKeys -= 1;
					}
				}
			}
			if (intNew >= 0)
			{
				memCopy(byText, (const u8 *)g_arrContext[intNew].strId, ENV_ID_BYTES);
				intResult = 0;
			}
		}
	}
	else if (blnVcpc && (intNumber == SYS_CON_WRITE))   /* <--- NEW (from here to SYS_TEST_FLIP: what a vCPC asks) */
	{
		byText = (intB <= CON_WRITE_MAX) ? userPtr(intContext_a, intA, intB, 0) : 0;   /* (a longer piece is refused: the hypervisor writes it with interrupts off) */
		if (byText != 0)
		{
			if (g_intConsole == intContext_a)
			{
				serialWriteRaw((const char *)byText, intB);
			}
			intResult = 0;
		}
	}
	else if (blnVcpc && (intNumber == SYS_CON_READ))
	{
		intResult = 0;
		consolePoll();
		byText = userPtr(intContext_a, intA, intB, 1);
		if ((byText != 0) && (g_intConsole == intContext_a))
		{
			intResult = consoleTake(byText, intB);
		}
	}
	else if (blnVcpc && (intNumber == SYS_SCREEN))
	{
		intResult = 0;
		if (((intB & 255u) <= 160u) && ((intB >> 8) <= 64u))
		{
			byText = userPtr(intContext_a, intA, (intB & 255u) * (intB >> 8), 0);
			if ((byText != 0) && (g_intConsole == intContext_a))
			{
				consoleDraw(byText, intB & 255u, intB >> 8, intC & 255u, (intC >> 8) & 255u);
				intResult = 1;
			}
		}
	}
	else if (blnVcpc && (intNumber == SYS_TIME))
	{
		byText = userPtr(intContext_a, intA, 8, 1);
		if (byText != 0)
		{
			intMicros = clockMicros();
			memCopy(byText, (const u8 *)&intMicros, 8);
			intResult = 0;
		}
	}
	else if (blnVcpc && (intNumber == SYS_CON_STATE))
	{
		intResult = (g_intConsoleChanges << 1) | ((g_intConsole == intContext_a) ? 1u : 0u);
	}
	else if (blnVcpc && (intNumber == SYS_SLEEP))
	{
		objContext->intWake = clockMicros() + ((u64)(intA > 60000u ? 60000u : intA) * 1000u);
		intResult = 0;
		blnResult = 0;
	}
	else if (blnVcpc && (intNumber == SYS_CON_NEXT))
	{
		if (g_intConsole == intContext_a)
		{
			consoleNext();
		}
		intResult = 0;
	}
	else if (blnVcpc && (intNumber == SYS_CLONE))
	{
		/* "duplicate me": a full copy - memory, where it is, every key it holds; the copy carries
		 * on from this call with 1. Not for the control vCPC */
		byText = userPtr(intContext_a, intA, ENV_ID_BYTES, 1);
		if ((byText != 0) && (objContext->blnControl == 0))
		{
			intNew = vcpcClone(intContext_a, strNew, 1);
			if (intNew >= 0)
			{
				memCopy(byText, (const u8 *)strNew, ENV_ID_BYTES);
				intResult = 0;
			}
		}
	}
	else if (blnVcpc && (intNumber == SYS_LIKE))
	{
		/* "a like version of me": a fresh start, no keys yet; its command line the one given with
		 * the call, or the caller's own. Not for the control vCPC */
		byText = userPtr(intContext_a, intA, ENV_ID_BYTES, 1);
		byArgs = (intB != 0) ? userPtr(intContext_a, intB, ARGS_MAX, 0) : (u8 *)((BootBlock *)objContext->intPrivatePhys)->strArgs;
		if ((byText != 0) && (byArgs != 0) && (objContext->blnControl == 0))
		{
			intNew = vcpcLike(intContext_a, strNew, byArgs);
			if (intNew >= 0)
			{
				memCopy(byText, (const u8 *)strNew, ENV_ID_BYTES);
				intResult = 0;
			}
		}
	}
	else if (blnVcpc && (intNumber == SYS_NODE))
	{
		/* the node's own asks: served to the control vCPC and refused to every other */
		byText = userPtr(intContext_a, intB, sizeof(NodeAsk), 1);
		if ((byText != 0) && objContext->blnControl)
		{
			intResult = nodeAsk(intA, (NodeAsk *)byText);
		}
	}
	else if (intNumber == SYS_TEST_FLIP)
	{
		/* harness only: damage one stored byte, as only something outside the system could */
		if (objContext->intTester != 0)
		{
			intItem = g_objMState->intItemFirst;
			while ((intItem != 0) && (((MItem *)mHeap(intItem))->intHandle != intA))
			{
				intItem = ((MItem *)mHeap(intItem))->intNext;
			}
			if (intItem != 0)
			{
				intChunk = ((MItem *)mHeap(intItem))->intFirstChunk;
				intResult = ((MChunk *)mHeap(intChunk))->intLen;
				if (intB < intResult)
				{
					byText = mHeap(intChunk + sizeof(MChunk) + intB);
					*byText = (u8)(*byText ^ 0xFF);
				}
			}
		}
	}

	objFrame->intEax = intResult;

	return blnResult;
}

static void idtInit(void)
{
	TablePointer objPointer;
	u32          intI = 0;
	u32          intStub;

	memFill((u8 *)g_arrIdt, 0, sizeof(g_arrIdt));

	while (intI < 32)
	{
		intStub = g_arrIsrStub[intI];
		g_arrIdt[intI].intOffsetLo = (u16)(intStub & 0xFFFFu);
		g_arrIdt[intI].intSelector = SEL_KCODE;
		g_arrIdt[intI].byZero = 0;
		g_arrIdt[intI].byType = 0x8E;               /* interrupt gate, reachable from ring 0 only */
		g_arrIdt[intI].intOffsetHi = (u16)(intStub >> 16);
		intI += 1;
	}

	intI = 0;   /* <--- NEW (this loop: the hardware interrupts; only the hypervisor takes them) */
	while (intI < 16)
	{
		intStub = g_arrIrqStub[intI];
		g_arrIdt[VEC_IRQ + intI].intOffsetLo = (u16)(intStub & 0xFFFFu);
		g_arrIdt[VEC_IRQ + intI].intSelector = SEL_KCODE;
		g_arrIdt[VEC_IRQ + intI].byZero = 0;
		g_arrIdt[VEC_IRQ + intI].byType = 0x8E;
		g_arrIdt[VEC_IRQ + intI].intOffsetHi = (u16)(intStub >> 16);
		intI += 1;
	}

	intStub = g_intIsrSyscall;
	g_arrIdt[VEC_SYSCALL].intOffsetLo = (u16)(intStub & 0xFFFFu);
	g_arrIdt[VEC_SYSCALL].intSelector = SEL_KCODE;
	g_arrIdt[VEC_SYSCALL].byZero = 0;
	g_arrIdt[VEC_SYSCALL].byType = 0xEE;            /* an environment may call it */
	g_arrIdt[VEC_SYSCALL].intOffsetHi = (u16)(intStub >> 16);

	intStub = g_intIsrMReturn;
	g_arrIdt[VEC_MRETURN].intOffsetLo = (u16)(intStub & 0xFFFFu);
	g_arrIdt[VEC_MRETURN].intSelector = SEL_KCODE;
	g_arrIdt[VEC_MRETURN].byZero = 0;
	g_arrIdt[VEC_MRETURN].byType = 0xAE;            /* M may call it (ring 1); an environment may not */
	g_arrIdt[VEC_MRETURN].intOffsetHi = (u16)(intStub >> 16);

	objPointer.intLimit = (u16)(sizeof(g_arrIdt) - 1u);
	objPointer.intBase = (u32)g_arrIdt;
	idtLoad(&objPointer);
}

/* Start an environment with one more key: 128 KiB made here and handed to M through M's
 * hand-over buffer, which M wipes once it has the key. These are test keys from the
 * hypervisor's own generator; real keys are meant to be handed in from outside. If
 * byStart_a is given, the first 128 bytes are copied there for the harness. Returns the
 * key's handle, or 0. */
static u32 keyGive(int intContext_a, u8 *byStart_a)
{
	u8 *byXfer = (u8 *)(g_intMPrivPhys + (M_XFER - M_PRIV));
	u32 intResult;
	u32 intI = 0;

	while (intI < KEY_BYTES)
	{
		byXfer[intI] = (u8)rngByte();
		intI += 1;
	}
	if (byStart_a != 0)
	{
		memCopy(byStart_a, byXfer, 128);
	}

	intResult = mHyper(H_KEY_NEW, (u32)intContext_a, 0);
	if (intResult == M_ERROR)
	{
		intResult = 0;
	}

	return intResult;
}

/* Is the start of a key - its first 128 bytes, or those bytes spread out as nibbles -
 * anywhere in this memory? */
static int keyTraceFound(const u8 *byHay_a, u32 intHayLen_a, const u8 *byKey_a)
{
	u8  byNibbles[256];
	int blnResult = 0;
	u32 intI = 0;

	while (intI < 128)
	{
		byNibbles[intI * 2u] = (u8)(byKey_a[intI] >> 4);
		byNibbles[(intI * 2u) + 1u] = (u8)(byKey_a[intI] & 15);
		intI += 1;
	}

	if (memFind(byHay_a, intHayLen_a, byKey_a, 128))
	{
		blnResult = 1;
	}
	if (memFind(byHay_a, intHayLen_a, byNibbles, 256))
	{
		blnResult = 1;
	}

	return blnResult;
}

static void memCopy(u8 *byDst_a, const u8 *bySrc_a, u32 intLen_a)
{
	u32 intI = 0;

	while (intI < intLen_a)
	{
		byDst_a[intI] = bySrc_a[intI];
		intI += 1;
	}
}

static void memFill(u8 *byDst_a, u8 byValue_a, u32 intLen_a)
{
	u32 intI = 0;

	while (intI < intLen_a)
	{
		byDst_a[intI] = byValue_a;
		intI += 1;
	}
}

static int memFind(const u8 *byHay_a, u32 intHayLen_a, const u8 *byNeedle_a, u32 intNeedleLen_a)
{
	int blnResult = 0;
	u32 intI = 0;

	if ((intNeedleLen_a > 0) && (intNeedleLen_a <= intHayLen_a))
	{
		while ((intI <= (intHayLen_a - intNeedleLen_a)) && (blnResult == 0))
		{
			if (memSame(&byHay_a[intI], byNeedle_a, intNeedleLen_a))
			{
				blnResult = 1;
			}
			intI += 1;
		}
	}

	return blnResult;
}

static int memSame(const u8 *byA_a, const u8 *byB_a, u32 intLen_a)
{
	int blnResult = 1;
	u32 intI = 0;

	while ((intI < intLen_a) && blnResult)
	{
		if (byA_a[intI] != byB_a[intI])
		{
			blnResult = 0;
		}
		intI += 1;
	}

	return blnResult;
}

/* The hypervisor's own address for something on M's heap. Ring 0 reaches all of M. */
static u8 *mHeap(u32 intOffset_a)
{
	return (u8 *)(M_LINEAR + M_HEAP + intOffset_a);
}

/* Ask M to do something for the hypervisor: enter M in ring 1 at its hypervisor entry, on
 * M's own stack, and come back when M returns through int 0x81. */
static u32 mHyper(u32 intOp_a, u32 intA_a, u32 intB_a)
{
	g_objMState->intHOp = intOp_a;
	g_objMState->intHA = intA_a;
	g_objMState->intHB = intB_a;
	g_objMState->intHResult = M_ERROR;
	heapLimitSet();

	memFill((u8 *)&g_objHyperFrame, 0, sizeof(TrapFrame));
	g_objHyperFrame.intGs = SEL_MDATA;
	g_objHyperFrame.intFs = SEL_MDATA;
	g_objHyperFrame.intEs = SEL_MDATA;
	g_objHyperFrame.intDs = SEL_MDATA;
	g_objHyperFrame.intSs = SEL_MDATA;
	g_objHyperFrame.intCs = SEL_MCODE;
	g_objHyperFrame.intEip = M_HYPER_ENTRY;
	g_objHyperFrame.intEflags = 0x00000002u;
	g_objHyperFrame.intUserEsp = M_PRIV + M_PRIV_BYTES - 16u;

	g_blnHyper = 1;
	ctxEnter(&g_objHyperFrame);
	g_blnHyper = 0;

	if (g_objHyperFrame.intVector != VEC_MRETURN)
	{
		serialWrite("\n*** fault ");
		serialDec(g_objHyperFrame.intVector);
		serialWrite(" inside M. while serving the hypervisor, at ");
		serialHex(g_objHyperFrame.intEip);
		panic("address", g_intLastCr2);
	}

	return g_objMState->intHResult;
}

/* Place M.: its code read-only and its fixed RAM, at M's linear addresses. Every page table
 * for M's whole range is made now and shared by every page directory, so M is the same M
 * everywhere and a page added to its heap later appears in every environment at once. The
 * heap itself gets no RAM yet: pages arrive as M touches them. */
static void mInit(void)
{
	u32 intPde = M_LINEAR >> 22;
	u32 intTable;
	int blnOk = 1;

	while (blnOk && (intPde < ((M_LINEAR + M_SPAN) >> 22)))
	{
		intTable = physAlloc(PAGE_BYTES);
		if (intTable == 0)
		{
			blnOk = 0;
		}
		else
		{
			g_arrKernelDir[intPde] = intTable | PTE_RW;
		}
		intPde += 1;
	}

	g_intMCodeBytes = (u32)(g_byMImageEnd - g_byMImage);
	g_intMCodePhys = physAlloc(g_intMCodeBytes);
	g_intMPrivPhys = physAlloc(M_PRIV_BYTES);
	if ((blnOk == 0) || (g_intMCodePhys == 0) || (g_intMPrivPhys == 0))
	{
		panic("not enough RAM for M, bytes", g_intMCodeBytes + M_PRIV_BYTES);
	}
	memCopy((u8 *)g_intMCodePhys, g_byMImage, g_intMCodeBytes);

	blnOk = pageMap((u32)g_arrKernelDir, M_LINEAR + M_CODE, g_intMCodePhys, g_intMCodeBytes, PTE_RO);
	blnOk = blnOk && pageMap((u32)g_arrKernelDir, M_LINEAR + M_PRIV, g_intMPrivPhys, M_PRIV_BYTES, PTE_RW);
	if (blnOk == 0)
	{
		panic("could not map M", 0);
	}
	writeCr3((u32)g_arrKernelDir);

	g_objMState = (MState *)g_intMPrivPhys;
	g_objMState->intSeed = rngNext();
	g_objMState->intCurrent = M_MAX_ENVS;
}

/* What the loader handed over: the command line and the modules.
 *   - "vcpc" as the first word (after the image's name, when the loader puts that first):
 *     vCPC mode, and the rest of the line is the control vCPC's own command line
 *   - the first module is CyborgOS's files (build/sys.img); it is copied into the pool
 * Anything the loader put where the page pool starts is stepped over first. */   /* <--- NEW */
static void multibootRead(u32 *arrInfo_a)
{
	const char *strLine = 0;
	u32        *arrModule;
	u32         intTop = 0;
	u32         intI = 0;
	u32         intStart = 0;
	u32         intBytes = 0;

	if ((arrInfo_a[0] & 4u) != 0)
	{
		strLine = (const char *)arrInfo_a[4];
		while (*strLine == ' ')
		{
			strLine += 1;
		}
		if ((memSame((const u8 *)strLine, (const u8 *)"vcpc", 4) == 0) || ((strLine[4] != 0) && (strLine[4] != ' ')))
		{
			while ((*strLine != 0) && (*strLine != ' '))
			{
				strLine += 1;                         /* the image's own name (QEMU puts it first; GRUB leaves it out) */
			}
			while (*strLine == ' ')
			{
				strLine += 1;
			}
		}
		if (memSame((const u8 *)strLine, (const u8 *)"vcpc", 4) && ((strLine[4] == 0) || (strLine[4] == ' ')))
		{
			g_blnVcpcMode = 1;
			strLine += 4;
			while (*strLine == ' ')
			{
				strLine += 1;
			}
			strCopy(g_strVcpcArgs, strLine, sizeof(g_strVcpcArgs));
		}
	}
	if (g_blnVcpcMode && (g_strVcpcArgs[0] == 0))
	{
		strCopy(g_strVcpcArgs, "--sys /sys --sys /sys/C --data /data --tty", sizeof(g_strVcpcArgs));
	}

	if (((arrInfo_a[0] & 8u) != 0) && (arrInfo_a[5] > 0))
	{
		arrModule = (u32 *)arrInfo_a[6];
		intStart = arrModule[0];
		intBytes = arrModule[1] - arrModule[0];
		while (intI < arrInfo_a[5])
		{
			if (arrModule[(intI * 4u) + 1u] > intTop)
			{
				intTop = arrModule[(intI * 4u) + 1u];
			}
			intI += 1;
		}
	}
	if (intTop > g_intPhysNext)
	{
		g_intPhysNext = (intTop + (PAGE_BYTES - 1u)) & ~(PAGE_BYTES - 1u);
	}

	if (intBytes > 0)
	{
		g_intSysPhys = physAlloc(intBytes);
		if (g_intSysPhys == 0)
		{
			panic("not enough RAM for CyborgOS's files, bytes", intBytes);
		}
		memCopy((u8 *)g_intSysPhys, (const u8 *)intStart, intBytes);
		g_intSysBytes = intBytes;
	}
}

/* Start N: ring 3, a page directory holding the hypervisor's own map (not reachable from
 * ring 3: neither by N's segments nor by its page tables) and N's code and RAM, which are the
 * only pages in the machine marked for ring 3. N is not an environment: it has no keys and M
 * is never told about it. Returns its place in the table, or -1. */   /* <--- NEW */
static int netBoot(void)
{
	int      intResult = -1;
	Context *objContext;
	u32      intDir;
	u32      intPrivate;
	u32      intI = 0;

	if (g_intContextCount < (int)MAX_CONTEXTS)
	{
		g_intNImageBytes = (u32)(g_byNImageEnd - g_byNImage);
		g_intNImagePhys = physAlloc(g_intNImageBytes);
		intDir = physAlloc(PAGE_BYTES);
		intPrivate = physAlloc(N_RAM);

		if ((g_intNImagePhys != 0) && (intDir != 0) && (intPrivate != 0))
		{
			memCopy((u8 *)g_intNImagePhys, g_byNImage, g_intNImageBytes);
			while (intI < IDENTITY_PDES)
			{
				((u32 *)intDir)[intI] = g_arrKernelDir[intI];
				intI += 1;
			}

			if (pageMap(intDir, N_LINEAR + N_CODE, g_intNImagePhys, g_intNImageBytes, PTE_USER_RO)
				&& pageMap(intDir, N_LINEAR + N_PRIV, intPrivate, N_RAM, PTE_USER_RW))
			{
				intResult = g_intContextCount;
				g_intContextCount += 1;

				objContext = &g_arrContext[intResult];
				memFill((u8 *)objContext, 0, sizeof(Context));
				strCopy(objContext->strId, "N", sizeof(objContext->strId));
				objContext->intState = STATE_RUNNABLE;
				objContext->intParent = -1;
				objContext->intProgram = PROG_NET;
				objContext->intPageDir = intDir;
				objContext->intPrivatePhys = intPrivate;
				objContext->intPrivateBytes = N_RAM;
				objContext->intPrivateBase = N_PRIV;
				objContext->intCodeBase = N_CODE;
				objContext->intCodePhys = g_intNImagePhys;
				objContext->intCodeBytes = g_intNImageBytes;
				objContext->intRing = 3;

				objContext->objFrame.intGs = SEL_NDATA;
				objContext->objFrame.intFs = SEL_NDATA;
				objContext->objFrame.intEs = SEL_NDATA;
				objContext->objFrame.intDs = SEL_NDATA;
				objContext->objFrame.intSs = SEL_NDATA;
				objContext->objFrame.intCs = SEL_NCODE;
				objContext->objFrame.intEip = N_CODE;
				objContext->objFrame.intEflags = 0x00000202u;   /* interrupts on, IOPL 0 */
				objContext->objFrame.intUserEsp = N_PRIV + N_RAM - 16u;
			}
		}
	}

	return intResult;
}

/* Close an environment's connections (it ended, or gave them up): N is told each has closed. */   /* <--- NEW */
static void netCloseAll(int intContext_a)
{
	u32 intI = 0;

	while (intI < NET_CONNS)
	{
		if ((g_arrConn[intI].intState == CONN_OPEN) && (g_arrConn[intI].intEnv == intContext_a))
		{
			g_arrConn[intI].intState = CONN_CLOSING;
			g_arrConn[intI].intToELen = 0;
		}
		intI += 1;
	}
	if (g_intNet >= 0)
	{
		g_arrContext[g_intNet].intWake = 0;
	}
}

/* A connection's number is its place in the table plus 1, and a turn count above that, so a
 * number from a connection that has gone is not taken for the one now in its place. */   /* <--- NEW */
static NetConn *netConn(u32 intNumber_a)
{
	NetConn *objResult = 0;
	u32      intSlot = (intNumber_a & 0xFFu);

	if ((intSlot >= 1) && (intSlot <= NET_CONNS) && (g_arrConn[intSlot - 1u].intNumber == intNumber_a))
	{
		objResult = &g_arrConn[intSlot - 1u];
	}

	return objResult;
}

/* What N asks: the next event, bytes to give back, which port is on its list. */   /* <--- NEW */
static u32 netForN(u32 intNumber_a, u32 intA_a, u32 intB_a, u32 intC_a)
{
	NetConn *objConn;
	NEvent   objEvent;
	u8      *byText;
	u8      *byEvent;
	u32      intResult = SYS_ERROR;
	u32      intI = 0;
	u32      intLen;

	if (intNumber_a == SYS_N_TAKE)
	{
		intResult = 0;
		byEvent = userPtr(g_intNet, intA_a, sizeof(NEvent), 1);
		byText = userPtr(g_intNet, intB_a, intC_a, 1);
		while ((byEvent != 0) && (byText != 0) && (intI < NET_CONNS) && (intResult == 0))
		{
			objConn = &g_arrConn[intI];
			objEvent.intConnection = objConn->intNumber;
			objEvent.intLength = 0;
			if ((objConn->intState != CONN_FREE) && (objConn->blnToldOpen == 0))
			{
				objConn->blnToldOpen = 1;
				objEvent.intKind = N_OPENED;
				intResult = 1;
			}
			else if ((objConn->intState != CONN_FREE) && (objConn->intToNLen > 0))
			{
				intLen = (objConn->intToNLen < intC_a) ? objConn->intToNLen : intC_a;
				memCopy(byText, objConn->byToN, intLen);
				memCopy(objConn->byToN, objConn->byToN + intLen, objConn->intToNLen - intLen);
				objConn->intToNLen -= intLen;
				objEvent.intKind = N_BYTES;
				objEvent.intLength = intLen;
				intResult = 1;
			}
			else if (objConn->intState == CONN_CLOSING)
			{
				objConn->intState = CONN_FREE;
				objEvent.intKind = N_CLOSED;
				intResult = 1;
			}
			if (intResult == 1)
			{
				memCopy(byEvent, (const u8 *)&objEvent, sizeof(NEvent));
			}
			intI += 1;
		}
	}
	else if (intNumber_a == SYS_N_GIVE)
	{
		objConn = netConn(intA_a);
		byText = userPtr(g_intNet, intB_a, intC_a, 0);
		if ((objConn != 0) && (byText != 0) && (objConn->intState == CONN_OPEN))
		{
			intLen = NET_BUFFER - objConn->intToELen;
			if (intLen > intC_a)
			{
				intLen = intC_a;
			}
			memCopy(objConn->byToE + objConn->intToELen, byText, intLen);
			objConn->intToELen += intLen;
			g_arrContext[objConn->intEnv].intWake = 0;
			intResult = intLen;
		}
	}
	else if (intNumber_a == SYS_N_PORT)
	{
		intResult = N_PORT;
	}

	return intResult;
}

/* What a vCPC asks of the network. It is served only if it has been given the network and N
 * is running; the hypervisor keeps the bytes each way and N never learns whose they are. */   /* <--- NEW */
static u32 netForVcpc(int intContext_a, u32 intNumber_a, u32 intA_a, u32 intB_a, u32 intC_a)
{
	NetConn *objConn;
	u8      *byText;
	u32      intResult = SYS_ERROR;
	u32      intI = 0;
	u32      intLen;

	if (g_arrContext[intContext_a].blnNet && (g_intNet >= 0) && (g_arrContext[g_intNet].intState == STATE_RUNNABLE))
	{
		if (intNumber_a == SYS_NET_OPEN)
		{
			while ((intI < NET_CONNS) && (intResult == SYS_ERROR))
			{
				objConn = &g_arrConn[intI];
				if (objConn->intState == CONN_FREE)
				{
					if (objConn->byToN == 0)
					{
						objConn->byToN = (u8 *)physAlloc(NET_BUFFER);
						objConn->byToE = (u8 *)physAlloc(NET_BUFFER);
					}
					if ((objConn->byToN != 0) && (objConn->byToE != 0))
					{
						g_intConnTurn += 1;
						objConn->intNumber = (g_intConnTurn << 8) | (intI + 1u);
						objConn->intEnv = intContext_a;
						objConn->intState = CONN_OPEN;
						objConn->intToNLen = 0;
						objConn->intToELen = 0;
						objConn->blnToldOpen = 0;
						intResult = objConn->intNumber;
					}
				}
				intI += 1;
			}
		}
		else
		{
			objConn = netConn(intA_a);
			if ((objConn != 0) && (objConn->intState == CONN_OPEN) && (objConn->intEnv == intContext_a))
			{
				if (intNumber_a == SYS_NET_SEND)
				{
					byText = userPtr(intContext_a, intB_a, intC_a, 0);
					if (byText != 0)
					{
						intLen = NET_BUFFER - objConn->intToNLen;
						if (intLen > intC_a)
						{
							intLen = intC_a;
						}
						memCopy(objConn->byToN + objConn->intToNLen, byText, intLen);
						objConn->intToNLen += intLen;
						intResult = intLen;
					}
				}
				else if (intNumber_a == SYS_NET_RECV)
				{
					byText = userPtr(intContext_a, intB_a, intC_a, 1);
					if (byText != 0)
					{
						intLen = (objConn->intToELen < intC_a) ? objConn->intToELen : intC_a;
						memCopy(byText, objConn->byToE, intLen);
						memCopy(objConn->byToE, objConn->byToE + intLen, objConn->intToELen - intLen);
						objConn->intToELen -= intLen;
						intResult = intLen;
					}
				}
				else if (intNumber_a == SYS_NET_CLOSE)
				{
					objConn->intState = CONN_CLOSING;
					objConn->intToELen = 0;
					intResult = 0;
				}
			}
		}
		g_arrContext[g_intNet].intWake = 0;
	}

	return intResult;
}

/* N's port list: the hardware ports N may use, as bits in the task segment's permission map
 * (0 = allowed). It is put there only while N runs; for everything else every port is refused. */   /* <--- NEW */
static void netPorts(int blnAllow_a)
{
	u8 *byMap = ((u8 *)g_arrTss) + TSS_BYTES;

	if (blnAllow_a)
	{
		byMap[N_PORT >> 3] = (u8)(byMap[N_PORT >> 3] & ~(1u << (N_PORT & 7u)));
	}
	else
	{
		byMap[N_PORT >> 3] = 0xFF;
	}
}

/* The person at the console gives the network to the vCPC that has the console, or takes it
 * back (F11, or Control + \ on the serial line). Taking it back closes its connections. */   /* <--- NEW */
static void netToggle(void)
{
	if ((g_intConsole >= 0) && (g_arrContext[g_intConsole].blnControl == 0))   /* (never the control vCPC) */
	{
		g_arrContext[g_intConsole].blnNet = !g_arrContext[g_intConsole].blnNet;
		if (g_arrContext[g_intConsole].blnNet == 0)
		{
			netCloseAll(g_intConsole);
		}
		serialWrite("\n[H] the network is ");
		serialWrite(g_arrContext[g_intConsole].blnNet ? "given to " : "taken from ");
		serialWrite(g_arrContext[g_intConsole].strId);
		serialWrite(".\n");
		g_intConsoleChanges += 1;
	}
}

/* a number as text */
static void numberText(u32 intValue_a, char *strOut_a)
{
	char strDigits[12];
	int  intDigit = 0;
	int  intPos = 0;

	if (intValue_a == 0)
	{
		strDigits[intDigit] = '0';
		intDigit += 1;
	}
	while (intValue_a > 0)
	{
		strDigits[intDigit] = (char)('0' + (intValue_a % 10u));
		intValue_a /= 10u;
		intDigit += 1;
	}
	while (intDigit > 0)
	{
		intDigit -= 1;
		strOut_a[intPos] = strDigits[intDigit];
		intPos += 1;
	}
	strOut_a[intPos] = 0;
}

/* What the control vCPC asks about the node: list the environments, make a new client, a
 * duplicate or a like version of one, end one, give or take the network, pass the console.
 * None of it reads another environment's memory or keys. */   /* <--- NEW */
static u32 nodeAsk(u32 intOp_a, NodeAsk *objAsk_a)
{
	Context *objContext;
	u32      intResult = NODE_OK;
	int      intTarget = -1;
	int      intNew = -1;
	int      intI = 0;

	objAsk_a->strId[ENV_ID_BYTES - 1u] = 0;
	objAsk_a->strArgs[ARGS_MAX - 1u] = 0;

	if (intOp_a == NODE_LIST)
	{
		if (objAsk_a->intIndex >= (u32)g_intContextCount)
		{
			intResult = NODE_END;
		}
		else if (g_arrContext[objAsk_a->intIndex].intState != STATE_RUNNABLE)
		{
			intResult = NODE_NONE;
		}
		else
		{
			objContext = &g_arrContext[objAsk_a->intIndex];
			strCopy(objAsk_a->strNew, objContext->strId, ENV_ID_BYTES);
			objAsk_a->intKind = (objContext->intProgram == PROG_NET) ? KIND_NETWORK : (objContext->blnControl ? KIND_CONTROL : KIND_CLIENT);
			objAsk_a->intNet = (u32)objContext->blnNet;
			objAsk_a->intConsole = (g_intConsole == (int)objAsk_a->intIndex) ? 1u : 0u;
			objAsk_a->intRam = objContext->intPrivateBytes;
		}
	}
	else if (intOp_a == NODE_NEW)
	{
		numberText((u32)g_intTopNext, objAsk_a->strNew);
		intNew = contextBoot(-1, objAsk_a->strNew, PROG_VCPC, 0, VCPC_ENV_RAM);
		if (intNew < 0)
		{
			intResult = NODE_FULL;
		}
		else
		{
			g_intTopNext += 1;
			strCopy(((BootBlock *)g_arrContext[intNew].intPrivatePhys)->strArgs,
				(objAsk_a->strArgs[0] != 0) ? objAsk_a->strArgs : "--sys /sys --sys /sys/C --data /data --tty", ARGS_MAX);
		}
	}
	else
	{
		while ((intI < g_intContextCount) && (intTarget < 0))
		{
			if ((g_arrContext[intI].intState == STATE_RUNNABLE) && (g_arrContext[intI].intProgram == PROG_VCPC)
				&& (strLen(g_arrContext[intI].strId) == strLen(objAsk_a->strId))
				&& memSame((const u8 *)g_arrContext[intI].strId, (const u8 *)objAsk_a->strId, strLen(objAsk_a->strId)))
			{
				intTarget = intI;
			}
			intI += 1;
		}

		if (intTarget < 0)
		{
			intResult = NODE_NONE;
		}
		else if (intOp_a == NODE_GO)
		{
			if (g_intConsole != intTarget)
			{
				g_intConsole = intTarget;
				g_intConsoleChanges += 1;
				g_intKeyHead = 0;
				g_intKeyTail = 0;
			}
		}
		else if (g_arrContext[intTarget].blnControl)
		{
			intResult = NODE_NO;
		}
		else if ((intOp_a == NODE_DUP) || (intOp_a == NODE_LIKE))
		{
			if ((g_arrContext[intTarget].intKids >= 65535u) || ((strLen(g_arrContext[intTarget].strId) + 8u) > ENV_ID_BYTES))
			{
				intResult = NODE_DEEP;
			}
			else
			{
				intNew = (intOp_a == NODE_DUP) ? vcpcClone(intTarget, objAsk_a->strNew, 0)
					: vcpcLike(intTarget, objAsk_a->strNew, (const u8 *)((BootBlock *)g_arrContext[intTarget].intPrivatePhys)->strArgs);
				if (intNew < 0)
				{
					intResult = NODE_FULL;
				}
			}
		}
		else if (intOp_a == NODE_KILL)
		{
			g_arrContext[intTarget].intState = STATE_EXITED;
			vcpcEnd(intTarget);
		}
		else if (intOp_a == NODE_NET)
		{
			g_arrContext[intTarget].blnNet = (objAsk_a->intOn != 0);
			if (objAsk_a->intOn == 0)
			{
				netCloseAll(intTarget);
			}
		}
		else
		{
			intResult = SYS_ERROR;
		}
	}

	return intResult;
}

/* Map a range into one page directory with 4 KiB pages. */
static int pageMap(u32 intPageDir_a, u32 intVirt_a, u32 intPhys_a, u32 intBytes_a, u32 intFlags_a)
{
	u32 *arrDir = (u32 *)intPageDir_a;
	u32 *arrTable;
	u32  intPages = (intBytes_a + (PAGE_BYTES - 1u)) / PAGE_BYTES;
	u32  intDone = 0;
	u32  intVirt;
	u32  intPde;
	u32  intPte;
	u32  intTable;
	int  blnResult = 1;

	while (blnResult && (intDone < intPages))
	{
		intVirt = intVirt_a + (intDone * PAGE_BYTES);
		intPde = intVirt >> 22;
		intPte = (intVirt >> 12) & 1023u;

		if ((arrDir[intPde] & 1u) == 0)
		{
			intTable = physAlloc(PAGE_BYTES);
			if (intTable == 0)
			{
				blnResult = 0;
			}
			else
			{
				arrDir[intPde] = intTable | PTE_RW | (intFlags_a & 0x04u);   /* <--- CHANGED (a table of N's pages is marked for ring 3 too) */
			}
		}

		if (blnResult)
		{
			arrTable = (u32 *)(arrDir[intPde] & 0xFFFFF000u);
			arrTable[intPte] = (intPhys_a + (intDone * PAGE_BYTES)) | intFlags_a;
		}

		intDone += 1;
	}

	return blnResult;
}

/* The hypervisor's own view: low memory identity-mapped with 4 MiB pages. */
static void pagingInit(void)
{
	u32 intCr0;
	u32 intCr4;
	u32 intI = 0;

	while (intI < 1024)
	{
		if (intI < IDENTITY_PDES)
		{
			g_arrKernelDir[intI] = (intI * 0x400000u) | 0x83u;   /* present | rw | 4 MiB */
		}
		else
		{
			g_arrKernelDir[intI] = 0;
		}
		intI += 1;
	}

	writeCr3((u32)g_arrKernelDir);

	__asm__ __volatile__("mov %%cr4, %0" : "=r"(intCr4));
	intCr4 |= 0x00000010u;   /* CR4.PSE */
	__asm__ __volatile__("mov %0, %%cr4" : : "r"(intCr4));

	intCr0 = readCr0();
	intCr0 |= 0x80010000u;   /* CR0.PG and CR0.WP: read-only pages are read-only in every ring */
	__asm__ __volatile__("mov %0, %%cr0" : : "r"(intCr0));
}

static void panic(const char *strText_a, u32 intValue_a)
{
	serialWrite("\n*** HYPERVISOR PANIC: ");
	serialWrite(strText_a);
	serialWrite(" ");
	serialHex(intValue_a);
	serialWrite("\nCNODE_HALT\n");
	qmExit(0);

	while (1)
	{
		__asm__ __volatile__("cli; hlt");
	}
}

/* Hand out zeroed physical memory in whole pages. Returns 0 when there is none left. */
static u32 physAlloc(u32 intBytes_a)
{
	u32 intResult = 0;
	u32 intRound = (intBytes_a + (PAGE_BYTES - 1u)) & ~(PAGE_BYTES - 1u);

	if ((intRound > 0) && ((g_intPhysNext + intRound) <= g_intPhysLimit))
	{
		intResult = g_intPhysNext;
		g_intPhysNext += intRound;
		memFill((u8 *)intResult, 0, intRound);
	}

	return intResult;
}

/* Start an environment that breaks one rule, and check the hypervisor stopped it the
 * expected way: which fault, where, and in which ring it happened. */
static void probeRun(const char *strName_a, u32 intProgram_a, u32 intArg_a, u32 intBytes_a, u32 intVector_a, u32 intAddr_a, u32 intRing_a)
{
	char strId[ENV_ID_BYTES];
	int  intContext;
	int  intSteps = 0;
	int  blnOk = 0;

	numberText((u32)g_intTopNext, strId);
	g_intTopNext += 1;
	intContext = contextBoot(-1, strId, intProgram_a, intArg_a, intBytes_a);

	if (intContext >= 0)
	{
		keyGive(intContext, 0);
		while ((g_arrContext[intContext].intState == STATE_RUNNABLE) && (intSteps < 16))
		{
			hvStep(intContext);
			intSteps += 1;
		}

		blnOk = (g_arrContext[intContext].intState == STATE_FAULTED)
		     && (g_arrContext[intContext].intFaultVector == intVector_a)
		     && (g_arrContext[intContext].intFaultRing == intRing_a);
		if (blnOk && (intVector_a == VEC_PF))
		{
			blnOk = (g_arrContext[intContext].intFaultAddr == intAddr_a);
		}
	}

	assertTrue(strName_a, blnOk);
}

static void qmExit(int blnOk_a)
{
	/* isa-debug-exit: exit code = (value << 1) | 1, so 0x10 -> 33 (ok), 0x11 -> 35 (fail) */
	if (blnOk_a)
	{
		outb(0xF4, 0x10);
	}
	else
	{
		outb(0xF4, 0x11);
	}
}

/* vCPC mode: an environment that has ended gives its RAM back, to be used by the next one
 * made with the same size. (The test harness never calls this: it looks at what ended
 * environments left in their RAM.) */   /* <--- NEW */
static void ramGive(int intContext_a)
{
	Context *objContext = &g_arrContext[intContext_a];

	if ((objContext->intPrivatePhys != 0) && (g_intSpares < MAX_CONTEXTS))
	{
		g_arrSparePhys[g_intSpares] = objContext->intPrivatePhys;
		g_arrSpareBytes[g_intSpares] = objContext->intPrivateBytes;
		g_intSpares += 1;
		objContext->intPrivatePhys = 0;
	}
}

/* RAM given back by an ended environment, of exactly this size and wiped; 0 if there is none. */   /* <--- NEW */
static u32 ramTake(u32 intBytes_a)
{
	u32 intResult = 0;
	u32 intI = 0;

	while ((intI < g_intSpares) && (intResult == 0))
	{
		if (g_arrSpareBytes[intI] == intBytes_a)
		{
			intResult = g_arrSparePhys[intI];
			g_intSpares -= 1;
			g_arrSparePhys[intI] = g_arrSparePhys[g_intSpares];
			g_arrSpareBytes[intI] = g_arrSpareBytes[g_intSpares];
			memFill((u8 *)intResult, 0, intBytes_a);
		}
		intI += 1;
	}

	return intResult;
}

static u32 rngByte(void)
{
	return rngNext() & 0xFFu;
}

static u32 rngNext(void)
{
	u64 intX = g_intRngState;

	intX ^= intX << 13;
	intX ^= intX >> 7;
	intX ^= intX << 17;
	g_intRngState = intX;

	return (u32)(intX >> 11);
}

static void runTests(void)
{
	u8       byStartA[128];
	u8       byStartB[128];
	char     strLate[ENV_ID_BYTES];
	Context *objTwo;
	Context *objDup;
	Context *objNew;
	u32      intTwoMarker;
	u32      intPoolBefore;
	u32      intKeyA;
	u32      intKeyB;
	int      intTwo;
	int      intOutsider;
	int      intDup = -1;
	int      intNew = -1;
	int      intLate;
	int      intI;
	int      blnWiped;

	testSection("1. the hypervisor, ring 0");
	assertTrue("paging is on (CR0.PG) and read-only applies to every ring (CR0.WP)", (readCr0() & 0x80010000u) == 0x80010000u);
	assertTrue("own task segment is loaded (traps land on the hypervisor's stack, the gate on M's)", readTr() == (SEL_TSS & 0xFFF8u));
	assertTrue("M and the environment image are in place; M's heap has no RAM yet", (g_intMCodePhys != 0) && (g_intUserImagePhys != 0) && (g_intHeapPages == 0));

	testSection("environments, ring 2: 2. started with two keys, 3. with one of its own");
	intPoolBefore = g_intPhysNext;
	intTwo = contextBoot(-1, "2", PROG_GUEST, ROLE_FIRST, VCPC_RAM);
	intOutsider = contextBoot(-1, "3", PROG_OUTSIDER, 0, LOGIC_RAM);
	g_intTopNext = 4;
	if ((intTwo < 0) || (intOutsider < 0))
	{
		panic("cannot continue without the environments", 0);
	}
	intKeyA = keyGive(intTwo, byStartA);
	intKeyB = keyGive(intTwo, byStartB);
	blnWiped = (keyTraceFound((const u8 *)(g_intMPrivPhys + (M_XFER - M_PRIV)), KEY_BYTES, byStartB) == 0);
	assertTrue("2 and 3 started; the hypervisor handed their keys (128 KiB each) to M and kept none",
		(intKeyA != 0) && (intKeyB != 0) && (intKeyA != intKeyB) && (keyGive(intOutsider, 0) != 0)
		&& (g_objMState->arrKeyCount[intTwo] == 2) && (g_objMState->arrKeyCount[intOutsider] == 1)
		&& blnWiped);
	assertTrue("M's heap took its RAM from the pool as it filled", (g_intHeapPages > 0) && (g_intPhysNext > intPoolBefore));

	hvSchedule();

	intI = 0;
	while (intI < g_intContextCount)
	{
		if (memSame((const u8 *)g_arrContext[intI].strId, (const u8 *)"2-2", 4))
		{
			intDup = intI;
		}
		if (memSame((const u8 *)g_arrContext[intI].strId, (const u8 *)"4", 2))
		{
			intNew = intI;
		}
		intI += 1;
	}

	testSection("1. checks what happened");
	objTwo = &g_arrContext[intTwo];
	assertTrue("2 ran to completion", (objTwo->intState == STATE_EXITED) && (objTwo->intExitCode == 0));
	assertTrue("3 ran to completion", (g_arrContext[intOutsider].intState == STATE_EXITED) && (g_arrContext[intOutsider].intExitCode == 0));
	assertTrue("2-2 and 4 exist: 2-2's parent is 2, 4 has none", (intDup >= 0) && (intNew >= 0)
		&& (g_arrContext[intDup >= 0 ? intDup : 0].intParent == intTwo) && (g_arrContext[intNew >= 0 ? intNew : 0].intParent == -1));
	if ((intDup >= 0) && (intNew >= 0))
	{
		objDup = &g_arrContext[intDup];
		objNew = &g_arrContext[intNew];
		assertTrue("2-2 and 4 ran to completion", (objDup->intState == STATE_EXITED) && (objDup->intExitCode == 0)
			&& (objNew->intState == STATE_EXITED) && (objNew->intExitCode == 0));
		assertTrue("the environments ran in ring 2", (objTwo->objFrame.intCs == SEL_ECODE) && (objDup->objFrame.intCs == SEL_ECODE)
			&& (objNew->objFrame.intCs == SEL_ECODE) && (g_arrContext[intOutsider].objFrame.intCs == SEL_ECODE));
		assertTrue("M ran in ring 1, entered through the gate", (g_objMState->intLastCs == SEL_MCODE) && (g_objMState->intCalls > 0));
		assertTrue("2, 2-2, 3 and 4 each have their own page directory and their own RAM",
			(objTwo->intPageDir != objDup->intPageDir) && (objTwo->intPageDir != objNew->intPageDir) && (objDup->intPageDir != objNew->intPageDir)
			&& (g_arrContext[intOutsider].intPageDir != objTwo->intPageDir)
			&& (objTwo->intPrivatePhys != objDup->intPrivatePhys) && (objTwo->intPrivatePhys != objNew->intPrivatePhys));
		assertTrue("same address, different contents: 2's and 2-2's markers are each in their own RAM",
			(*((u32 *)(objTwo->intPrivatePhys + MARKER_OFFSET)) == MARKER_FIRST)
			&& (*((u32 *)(objDup->intPrivatePhys + MARKER_OFFSET)) == MARKER_SECOND));
		assertTrue("M's record of what each was started with: 2 two keys, 2-2 the same two, 4 two others",
			(g_objMState->arrBootCount[intTwo] == 2) && (g_objMState->arrBootCount[intDup] == 2) && (g_objMState->arrBootCount[intNew] == 2)
			&& (((MKeyLink *)mHeap(g_objMState->arrBootFirst[intTwo]))->intKey == ((MKeyLink *)mHeap(g_objMState->arrBootFirst[intDup]))->intKey)
			&& (((MKeyLink *)mHeap(g_objMState->arrBootFirst[intTwo]))->intKey != ((MKeyLink *)mHeap(g_objMState->arrBootFirst[intNew]))->intKey));
		assertTrue("no environment's RAM holds any part of a key the hypervisor handed to M",
			(keyTraceFound((const u8 *)objTwo->intPrivatePhys, objTwo->intPrivateBytes, byStartA) == 0)
			&& (keyTraceFound((const u8 *)objTwo->intPrivatePhys, objTwo->intPrivateBytes, byStartB) == 0)
			&& (keyTraceFound((const u8 *)objDup->intPrivatePhys, objDup->intPrivateBytes, byStartA) == 0)
			&& (keyTraceFound((const u8 *)objDup->intPrivatePhys, objDup->intPrivateBytes, byStartB) == 0)
			&& (keyTraceFound((const u8 *)objNew->intPrivatePhys, objNew->intPrivateBytes, byStartA) == 0)
			&& (keyTraceFound((const u8 *)g_arrContext[intOutsider].intPrivatePhys, g_arrContext[intOutsider].intPrivateBytes, byStartA) == 0));
	}
	else
	{
		assertTrue("2-2 and 4 ran to completion", 0);
	}
	assertTrue("on M's heap what was sent or stored under keys is not readable, and what was sent without keys is",
		(memFind(mHeap(0), g_objMState->intHeapUsed, (const u8 *)"ping: the first thing 2 stored", 30) == 0)
		&& (memFind(mHeap(0), g_objMState->intHeapUsed, (const u8 *)"a message under the two keys", 28) == 0)
		&& (memFind(mHeap(0), g_objMState->intHeapUsed, (const u8 *)"stored under one key used", 25) == 0)
		&& (memFind(mHeap(0), g_objMState->intHeapUsed, (const u8 *)"a note anyone who knows this mailbox may read", 45) != 0));
	assertTrue("M holds what the environments left: data, mailboxes, messages, and every key exactly once",
		(g_objMState->intItems == 7) && (g_objMState->intBoxes == 6) && (g_objMState->intMessages == 10) && (g_objMState->intKeys == 7));   /* <--- CHANGED (7 items, was 6: what 2 stored under the two keys M made for it, which 2 then removed) */
	serialWrite("  [1.] M's heap: ");
	serialDec(g_objMState->intHeapUsed);
	serialWrite(" bytes used, ");
	serialDec(g_intHeapPages * PAGE_BYTES);
	serialWrite(" bytes of RAM given to it so far\n");

	testSection("environments that break a rule are stopped by 1");
	intTwoMarker = objTwo->intPrivatePhys + MARKER_OFFSET;
	probeRun("reading another environment's RAM is stopped (outside its segment)",
		PROG_PROBE_READ, intTwoMarker, LOGIC_RAM, VEC_GP, 0, 2);
	probeRun("writing to hypervisor memory is stopped (outside its segment)",
		PROG_PROBE_WRITE, 0x00100000u, LOGIC_RAM, VEC_GP, 0, 2);
	probeRun("reading M's own RAM is stopped (outside its segment)",
		PROG_PROBE_READ, M_LINEAR + M_PRIV, LOGIC_RAM, VEC_GP, 0, 2);
	probeRun("reading M's heap, where the keys and mailboxes are, is stopped (outside its segment)",
		PROG_PROBE_READ, M_LINEAR + M_HEAP + 64u, LOGIC_RAM, VEC_GP, 0, 2);
	probeRun("writing to M's heap is stopped (outside its segment)",
		PROG_PROBE_WRITE, M_LINEAR + M_HEAP + 4u, LOGIC_RAM, VEC_GP, 0, 2);
	probeRun("running a privileged instruction is stopped",
		PROG_PROBE_PRIV, 0, LOGIC_RAM, VEC_GP, 0, 2);
	probeRun("a vCPC-sized environment touching the first byte past its RAM is stopped (page fault there)",
		PROG_PROBE_PAST_END, 0, VCPC_RAM, VEC_PF, ENV_LINEAR + ENV_PRIV + VCPC_RAM, 2);
	probeRun("writing to the shared code image is stopped (page fault there)",
		PROG_PROBE_CODE, 0, LOGIC_RAM, VEC_PF, ENV_LINEAR + ENV_CODE, 2);
	probeRun("reading a hardware port directly is stopped",
		PROG_PROBE_IO, 0, LOGIC_RAM, VEC_GP, 0, 2);
	probeRun("loading M's data segment is stopped",
		PROG_PROBE_SEG, 0, LOGIC_RAM, VEC_GP, 0, 2);
	probeRun("entering M's code without the gate is stopped",
		PROG_PROBE_JUMP, 0, LOGIC_RAM, VEC_GP, 0, 2);
	probeRun("handing M an address with nothing behind it stops the caller (page fault inside M)",
		PROG_PROBE_MPTR, 0, LOGIC_RAM, VEC_PF, ENV_LINEAR + ENV_PRIV - 0x00100000u, 1);

	testSection("after the violations");
	assertTrue("2's RAM is untouched", *((u32 *)intTwoMarker) == MARKER_FIRST);
	assertTrue("M holds exactly what it held before: no data, mailbox or message appeared or went",
		(g_objMState->intItems == 7) && (g_objMState->intBoxes == 6) && (g_objMState->intMessages == 10));   /* <--- CHANGED (7 items, was 6) */
	numberText((u32)g_intTopNext, strLate);
	g_intTopNext += 1;
	intLate = contextBoot(-1, strLate, PROG_LATE, 0, LOGIC_RAM);
	if (intLate >= 0)
	{
		mHyper(H_ENV_DUPLICATE, (u32)intLate, (u32)intTwo);
		g_arrContext[intLate].intTester = 1;
	}
	hvSchedule();
	assertTrue("the last environment ran to completion", (intLate >= 0) && (g_arrContext[intLate >= 0 ? intLate : 0].intState == STATE_EXITED)
		&& (g_arrContext[intLate >= 0 ? intLate : 0].intExitCode == 0));
	assertTrue("every expected check ran (none skipped silently)", (g_intPassed + g_intFailed) == (EXPECTED_CHECKS - 1));
}

static void serialDec(u32 intValue_a)
{
	char strBuf[12];
	int  intPos = 11;

	strBuf[intPos] = 0;
	intPos -= 1;

	if (intValue_a == 0)
	{
		strBuf[intPos] = '0';
		intPos -= 1;
	}

	while (intValue_a > 0)
	{
		strBuf[intPos] = (char)('0' + (intValue_a % 10u));
		intValue_a /= 10u;
		intPos -= 1;
	}

	serialWrite(&strBuf[intPos + 1]);
}

static void serialHex(u32 intValue_a)
{
	const char *strDigits = "0123456789ABCDEF";
	int         intShift = 28;

	serialWrite("0x");
	while (intShift >= 0)
	{
		serialPutc(strDigits[(intValue_a >> intShift) & 15u]);
		intShift -= 4;
	}
}

static void serialInit(void)
{
	outb(0x3F8 + 1, 0x00);
	outb(0x3F8 + 3, 0x80);
	outb(0x3F8 + 0, 0x03);
	outb(0x3F8 + 1, 0x00);
	outb(0x3F8 + 3, 0x03);
	outb(0x3F8 + 2, 0xC7);
	outb(0x3F8 + 4, 0x0B);
}

static void serialPutc(char chValue_a)
{
	while ((inb(0x3F8 + 5) & 0x20) == 0)
	{
	}

	outb(0x3F8, (u8)chValue_a);
}

static void serialWrite(const char *strText_a)
{
	serialWriteN(strText_a, strLen(strText_a));
}

static void serialWriteN(const char *strText_a, u32 intLen_a)
{
	u32 intI = 0;

	while (intI < intLen_a)
	{
		if (strText_a[intI] == '\n')
		{
			serialPutc('\r');
		}
		serialPutc(strText_a[intI]);
		intI += 1;
	}
}

/* Bytes for the serial console exactly as a vCPC wrote them (no line-end changes). */   /* <--- NEW */
static void serialWriteRaw(const char *strText_a, u32 intLen_a)
{
	u32 intI = 0;

	while (intI < intLen_a)
	{
		serialPutc(strText_a[intI]);
		intI += 1;
	}
}

static void strCopy(char *strDst_a, const char *strSrc_a, u32 intMax_a)
{
	u32 intI = 0;

	while ((strSrc_a[intI] != 0) && (intI < (intMax_a - 1u)))
	{
		strDst_a[intI] = strSrc_a[intI];
		intI += 1;
	}
	while (intI < intMax_a)
	{
		strDst_a[intI] = 0;
		intI += 1;
	}
}

static u32 strLen(const char *strText_a)
{
	u32 intResult = 0;

	while (strText_a[intResult] != 0)
	{
		intResult += 1;
	}

	return intResult;
}

static void testSection(const char *strName_a)
{
	serialWrite("\n--- ");
	serialWrite(strName_a);
	serialWrite(" ---\n");
}

/* The hardware interrupts moved to vectors 32 to 47, every one masked but the timer, and the
 * timer set to TIMER_HZ ticks a second. Only vCPC mode calls this; the hypervisor itself
 * always runs with interrupts off. */   /* <--- NEW */
static void timerInit(void)
{
	u32 intDivisor = 1193182u / TIMER_HZ;

	outb(0x20, 0x11);                                 /* both interrupt controllers: start again */
	outb(0xA0, 0x11);
	outb(0x21, (u8)VEC_IRQ);                          /* their vectors */
	outb(0xA1, (u8)(VEC_IRQ + 8u));
	outb(0x21, 0x04);                                 /* how they are joined */
	outb(0xA1, 0x02);
	outb(0x21, 0x01);
	outb(0xA1, 0x01);
	outb(0x21, 0xFE);                                 /* only the timer is let through */
	outb(0xA1, 0xFF);

	outb(0x43, 0x34);                                 /* channel 0, low then high byte, rate generator */
	outb(0x40, (u8)(intDivisor & 0xFFu));
	outb(0x40, (u8)(intDivisor >> 8));
}

/* Turn an environment's address into one the hypervisor can use, or 0 if the environment
 * has no right to that memory. The hypervisor never uses an environment's address directly. */
static u8 *userPtr(int intContext_a, u32 intPtr_a, u32 intLen_a, int blnWrite_a)
{
	Context *objContext = &g_arrContext[intContext_a];
	u8      *byResult = 0;
	u32      intEnd = intPtr_a + intLen_a;

	if ((intLen_a > 0) && (intEnd > intPtr_a))
	{
		if ((intPtr_a >= objContext->intPrivateBase) && (intEnd <= (objContext->intPrivateBase + objContext->intPrivateBytes)))   /* <--- CHANGED (was ENV_PRIV: N sees its RAM at N_PRIV) */
		{
			byResult = (u8 *)(objContext->intPrivatePhys + (intPtr_a - objContext->intPrivateBase));   /* <--- CHANGED */
		}
		else if ((blnWrite_a == 0) && (intPtr_a >= objContext->intCodeBase) && (intEnd <= (objContext->intCodeBase + objContext->intCodeBytes)))   /* <--- CHANGED (its own code image) */
		{
			byResult = (u8 *)(objContext->intCodePhys + (intPtr_a - objContext->intCodeBase));   /* <--- CHANGED */
		}
	}

	return byResult;
}

/* The id of a new duplicate (C) or like version (L) of an environment: its parent's id, a
 * dot, which child of that parent it is, and the letter - 1 gives 1.1L, 1.2C; 1.2C gives
 * 1.2C.1C. A parent's numbers only go up: one that has been used is never given out again
 * while the machine is up. Returns 0 if the id would not fit or the parent has made 65535. */   /* <--- NEW */
static int vcpcChildId(int intParent_a, char chKind_a, char *strOut_a)
{
	Context *objParent = &g_arrContext[intParent_a];
	char     strNumber[12];
	u32      intLen = strLen(objParent->strId);
	u32      intDigits;
	int      blnResult = 0;

	if (objParent->intKids < 65535u)
	{
		numberText(objParent->intKids + 1u, strNumber);
		intDigits = strLen(strNumber);
		if ((intLen + 1u + intDigits + 1u) < ENV_ID_BYTES)
		{
			memCopy((u8 *)strOut_a, (const u8 *)objParent->strId, intLen);
			strOut_a[intLen] = '.';
			memCopy((u8 *)(strOut_a + intLen + 1u), (const u8 *)strNumber, intDigits);
			strOut_a[intLen + 1u + intDigits] = chKind_a;
			strOut_a[intLen + 2u + intDigits] = 0;
			objParent->intKids += 1;
			blnResult = 1;
		}
	}

	return blnResult;
}

/* A duplicate of a vCPC: RAM of its own with the same contents, the same place in the
 * program, every key the original holds, and the next id in the original's line (1 gives
 * 1.1C). Asked for by the vCPC itself, the copy carries on from that call with 1 where the
 * original gets 0. Asked for from the control vCPC, the original is copied as it stands
 * between its turns and neither is told: each vCPC looks at its own id when it runs.
 * Returns the new environment, or -1. */   /* <--- NEW */
static int vcpcClone(int intContext_a, char *strNew_a, int blnSelf_a)
{
	Context   *objContext = &g_arrContext[intContext_a];
	Context   *objNew;
	BootBlock *objBoot;
	int        intResult = -1;

	if (vcpcChildId(intContext_a, 'C', strNew_a))
	{
		intResult = contextBoot(intContext_a, strNew_a, PROG_VCPC, 0, objContext->intPrivateBytes);
	}
	if (intResult >= 0)
	{
		objNew = &g_arrContext[intResult];
		if (mHyper(H_ENV_CLONE, (u32)intResult, (u32)intContext_a) != 0)
		{
			vcpcEnd(intResult);
			intResult = -1;
		}
		else
		{
			memCopy((u8 *)objNew->intPrivatePhys, (const u8 *)objContext->intPrivatePhys, objContext->intPrivateBytes);
			objBoot = (BootBlock *)objNew->intPrivatePhys;
			strCopy(objBoot->strId, strNew_a, sizeof(objBoot->strId));
			memCopy((u8 *)&objNew->objFrame, (const u8 *)&objContext->objFrame, sizeof(TrapFrame));
			if (blnSelf_a)
			{
				objNew->objFrame.intEax = 1;
			}
			objNew->intWake = objContext->intWake;
			objNew->blnNet = objContext->blnNet;   /* (a full copy has the network if the original has) */
		}
	}

	return intResult;
}

/* vCPC mode: an environment has ended (it exited, it was stopped for a fault, or the control
 * vCPC ended it). Its connections close, M lets go of its keys, its RAM and its place in the
 * table are free to be used again, and if it had the console the control vCPC gets it. */   /* <--- NEW */
static void vcpcEnd(int intContext_a)
{
	Context *objContext = &g_arrContext[intContext_a];

	if (objContext->intState == STATE_FAULTED)
	{
		g_intStopped += 1;
	}
	netCloseAll(intContext_a);
	ramGive(intContext_a);
	mHyper(H_ENV_END, (u32)intContext_a, 0);
	objContext->intState = STATE_FREE;
	objContext->blnNet = 0;
	objContext->blnControl = 0;
	objContext->blnSpare = 1;
	objContext->strId[0] = 0;
	if (g_intConsole == intContext_a)
	{
		consoleControl();
	}
}

/* A like version of a vCPC: a new one of its kind - the next id in its line with an L
 * (1 gives 1.1L), a fresh start with the command line given, no keys, no network.
 * Returns the new environment, or -1. */   /* <--- NEW */
static int vcpcLike(int intContext_a, char *strNew_a, const u8 *byArgs_a)
{
	BootBlock *objBoot;
	int        intResult = -1;

	if (vcpcChildId(intContext_a, 'L', strNew_a))
	{
		intResult = contextBoot(intContext_a, strNew_a, PROG_VCPC, 0, g_arrContext[intContext_a].intPrivateBytes);
	}
	if (intResult >= 0)
	{
		objBoot = (BootBlock *)g_arrContext[intResult].intPrivatePhys;
		memCopy((u8 *)objBoot->strArgs, byArgs_a, ARGS_MAX);
		objBoot->strArgs[ARGS_MAX - 1u] = 0;
	}

	return intResult;
}

/* vCPC mode: start the control vCPC (0, holding the console) and N, and run every environment
 * in turn until the control vCPC ends. There are no clients until the control vCPC makes one.
 * If the control vCPC is stopped for a fault it is started again, fresh; the rest carry on. */   /* <--- NEW */
static void vcpcMain(void)
{
	u64 intNow;
	u32 intCode = 0;
	int intI;
	int intRan;
	int blnUp = 1;

	clockCalibrate();
	g_intBootSeconds = clockSeconds();

	intI = 0;
	while (intI < (int)VGA_ROWS)
	{
		consoleText((u32)intI, "", 0);
		intI += 1;
	}
	consoleText(0, "Cyborg Node - starting the control vCPC (0)", 0);

	serialWrite(" vCPC mode: \"");
	serialWrite(g_strVcpcArgs);
	serialWrite("\"; CyborgOS's files ");
	serialDec(g_intSysBytes);
	serialWrite(" bytes; vCPC image ");
	serialDec(g_intVcpcImageBytes);
	serialWrite(" bytes; each vCPC ");
	serialDec(VCPC_ENV_RAM);
	serialWrite(" bytes; clock ");
	serialDec(g_intTscPerMs);
	serialWrite(" counts a millisecond\n");

	g_intTopNext = 1;
	g_intControl = contextBoot(-1, "0", PROG_VCPC, 0, VCPC_ENV_RAM);
	if (g_intControl < 0)
	{
		panic("cannot start the control vCPC", 0);
	}
	g_arrContext[g_intControl].blnControl = 1;
	g_intConsole = g_intControl;
	g_intNet = netBoot();
	if (g_intNet < 0)
	{
		panic("cannot start N", 0);
	}
	timerInit();

	while (blnUp)
	{
		intRan = 0;
		consolePoll();
		intNow = clockMicros();
		intI = 0;
		while (blnUp && (intI < g_intContextCount))
		{
			/* one that is asleep is passed over until its time comes, or a key is typed for it */
			if ((g_arrContext[intI].intState == STATE_RUNNABLE)
				&& ((g_arrContext[intI].intWake <= intNow) || ((g_intConsole == intI) && (g_intKeyHead != g_intKeyTail))))
			{
				g_arrContext[intI].intWake = 0;
				hvStep(intI);
				intRan += 1;
				if ((g_arrContext[intI].intState != STATE_RUNNABLE) && (g_arrContext[intI].intState != STATE_FREE)
					&& (g_arrContext[intI].intProgram != PROG_NET))
				{
					if (intI != g_intControl)
					{
						vcpcEnd(intI);
					}
					else if (g_arrContext[intI].intState == STATE_EXITED)
					{
						intCode = g_arrContext[intI].intExitCode;
						blnUp = 0;
					}
					else
					{
						vcpcEnd(intI);
						g_intControl = contextBoot(-1, "0", PROG_VCPC, 0, VCPC_ENV_RAM);
						if (g_intControl < 0)
						{
							panic("cannot start the control vCPC again", 0);
						}
						g_arrContext[g_intControl].blnControl = 1;
						strCopy(((BootBlock *)g_arrContext[g_intControl].intPrivatePhys)->strArgs, "--sys /sys --sys /sys/C --data /data --tty", ARGS_MAX);   /* (the usual command line, not the one it was booted with) */
						g_intConsole = g_intControl;
						g_intConsoleChanges += 1;
						serialWrite("\n[H] the control vCPC was stopped and has been started again\n");
					}
				}
			}
			intI += 1;
		}
		if (blnUp && (intRan == 0))
		{
			/* every one of them is asleep: the processor stops until the next interrupt */
			__asm__ __volatile__("sti; hlt; cli");
			g_intHalts += 1;
		}
	}

	if (g_arrContext[g_intNet].intState == STATE_FAULTED)
	{
		g_intStopped += 1;
	}
	consoleText(VGA_ROWS - 1u, "Cyborg Node - the control vCPC has ended", 0);
	serialWrite("\n[H] timer ticks ");
	serialDec(g_intTicks);
	serialWrite(", turns ended by the timer ");
	serialDec(g_intPreempted);
	serialWrite(", halts while every vCPC slept ");
	serialDec(g_intHalts);
	serialWrite("\n[H] the control vCPC has ended");
	if ((g_intStopped != 0) || (intCode != 0))
	{
		serialWrite(" (stopped for a fault: ");
		serialDec(g_intStopped);
		serialWrite("; its own exit code: ");
		serialDec(intCode);
		serialWrite(")");
	}
	serialWrite("\nCNODE_HALT\n");
	qmExit((g_intStopped == 0) && (intCode == 0));
}

void kmain(u32 intMagic_a, u32 *arrInfo_a)
{
	u32 intRam = 0;

	serialInit();
	g_intRngState = rdtsc() | 1ULL;

	serialWrite("\n============================================================\n");
	serialWrite(" cnode - ring 0 hypervisor, ring 1 M., ring 2 environments\n");
	serialWrite("============================================================\n");

	gdtInit();
	idtInit();
	pagingInit();

	if (intMagic_a != 0x2BADB002u)
	{
		panic("not started by a Multiboot loader, magic", intMagic_a);
	}
	if ((arrInfo_a[0] & 1u) == 0)
	{
		panic("the loader gave no memory size, flags", arrInfo_a[0]);
	}
	intRam = 0x00100000u + (arrInfo_a[2] * 1024u);
	g_intPhysLimit = intRam;
	if (g_intPhysLimit > IDENTITY_BYTES)
	{
		g_intPhysLimit = IDENTITY_BYTES;
	}
	if ((u32)g_byKernelEnd > PHYS_START)
	{
		panic("hypervisor image overlaps the page pool, end", (u32)g_byKernelEnd);
	}

	multibootRead(arrInfo_a);   /* <--- NEW (the command line and CyborgOS's files, before the pool is used) */

	g_intUserImageBytes = (u32)(g_byUserImageEnd - g_byUserImage);
	g_intUserImagePhys = physAlloc(g_intUserImageBytes);
	if (g_intUserImagePhys == 0)
	{
		panic("not enough RAM for the environment image, RAM bytes", intRam);
	}
	memCopy((u8 *)g_intUserImagePhys, g_byUserImage, g_intUserImageBytes);
	g_intVcpcImageBytes = (u32)(g_byVcpcImageEnd - g_byVcpcImage);   /* <--- NEW (the vCPC program: one read-only copy for every vCPC) */
	g_intVcpcImagePhys = physAlloc(g_intVcpcImageBytes);   /* <--- NEW */
	if (g_intVcpcImagePhys == 0)   /* <--- NEW */
	{
		panic("not enough RAM for the vCPC image, RAM bytes", intRam);
	}
	memCopy((u8 *)g_intVcpcImagePhys, g_byVcpcImage, g_intVcpcImageBytes);   /* <--- NEW */
	mInit();

	serialWrite(" RAM ");
	serialDec(intRam / 1048576u);
	serialWrite(" MiB; each vCPC ");
	serialDec(VCPC_RAM);
	serialWrite(" bytes; M image ");
	serialDec((u32)(g_byMImageEnd - g_byMImage));
	serialWrite(" bytes; environment image ");
	serialDec(g_intUserImageBytes);
	serialWrite(" bytes; everything else is M's.\n");

	if (g_blnVcpcMode)   /* <--- NEW (this block: vCPC mode runs CyborgOS and does not come back) */
	{
		vcpcMain();
		while (1)
		{
			__asm__ __volatile__("cli; hlt");
		}
	}

	runTests();

	serialWrite("\n============================================================\n");
	serialWrite(" RESULTS: ");
	serialDec((u32)g_intPassed);
	serialWrite(" passed, ");
	serialDec((u32)g_intFailed);
	serialWrite(" failed\n");
	if (g_intFailed == 0)
	{
		serialWrite(" ALL TESTS PASSED\n");
	}
	else
	{
		serialWrite(" TESTS FAILED\n");
	}
	serialWrite("============================================================\n");
	serialWrite("CNODE_HALT\n");

	qmExit(g_intFailed == 0);
}

void *memcpy(void *byDst_a, const void *bySrc_a, unsigned int intLen_a)
{
	memCopy((u8 *)byDst_a, (const u8 *)bySrc_a, intLen_a);

	return byDst_a;
}

void *memset(void *byDst_a, int intValue_a, unsigned int intLen_a)
{
	memFill((u8 *)byDst_a, (u8)intValue_a, intLen_a);

	return byDst_a;
}

/* Every trap arrives here from the stubs in boot.asm.
 *   - A page fault on M's heap, taken by M or by the hypervisor: the heap gets a page from
 *     the pool and whoever touched it carries on. This is how all spare RAM becomes M's.
 *   - A trap from an environment (ring 2), or from M while it serves one (ring 1): recorded
 *     against that environment, and control returns to the hypervisor.
 *   - M returning from a request of the hypervisor's.
 *   - A trap from the hypervisor itself: a bug; the machine stops with a message. */
void trapHandler(TrapFrame *objFrame_a)
{
	u32 intRing = objFrame_a->intCs & 3u;
	u32 intPage;
	int blnDone = 0;

	if (objFrame_a->intVector == VEC_PF)
	{
		g_intLastCr2 = readCr2();
		if ((intRing < 2u) && (g_intLastCr2 >= (M_LINEAR + M_HEAP)) && (g_intLastCr2 < (M_LINEAR + M_SPAN)))   /* <--- CHANGED (was != 2u: not for ring 3 either) */
		{
			intPage = physAlloc(PAGE_BYTES);
			if (intPage != 0)
			{
				if (pageMap((u32)g_arrKernelDir, g_intLastCr2 & 0xFFFFF000u, intPage, PAGE_BYTES, PTE_RW))
				{
					g_intHeapPages += 1;
					blnDone = 1;
				}
			}
		}
	}
	else
	{
		g_intLastCr2 = 0;
	}

	if ((objFrame_a->intVector >= VEC_IRQ) && (objFrame_a->intVector < (VEC_IRQ + 16u)))   /* <--- NEW (this block: a hardware interrupt) */
	{
		/* Acknowledge it. The timer ends the turn of a vCPC that is running in ring 2, or of N in
		 * ring 3. If a vCPC is inside M at that moment (ring 1), M finishes first: the next tick
		 * ends the turn. */
		if (objFrame_a->intVector >= (VEC_IRQ + 8u))
		{
			outb(0xA0, 0x20);
		}
		outb(0x20, 0x20);
		if (objFrame_a->intVector == VEC_TIMER)
		{
			g_intTicks += 1;
		}
		if ((objFrame_a->intVector != VEC_TIMER) || (intRing < 2u) || (g_intCurrent < 0) || g_blnHyper)
		{
			blnDone = 1;
		}
	}

	if (blnDone == 0)
	{
		if (g_blnHyper && (intRing == 1u))
		{
			memCopy((u8 *)&g_objHyperFrame, (const u8 *)objFrame_a, sizeof(TrapFrame));
			ctxLeave();
		}

		if ((intRing == 0) || (g_intCurrent < 0))
		{
			serialWrite("\n*** fault ");
			serialDec(objFrame_a->intVector);
			serialWrite(" inside the hypervisor at ");
			serialHex(objFrame_a->intEip);
			panic("address", g_intLastCr2);
		}

		memCopy((u8 *)&g_arrContext[g_intCurrent].objFrame, (const u8 *)objFrame_a, sizeof(TrapFrame));
		ctxLeave();
	}
}
