/* cnode - the environment image: every program that runs as an environment. Ring 2.
 *
 * This file is linked at ENV_CODE and mapped read-only into every environment. An
 * environment starts at userEntry on its own stack in its own RAM and reads its boot block
 * to find out which program it is. It has two ways out:
 *   - the call gate to M. (ring 1), asked like a DMA device: fill in a request block, name
 *     the operation, and M moves the bytes. Keys are named by handle; an environment holds
 *     none itself.
 *   - int 0x80 to the hypervisor (ring 0): log, report a check, yield, exit, "duplicate me",
 *     "create a new one of my type".
 *
 * Programs here (an environment's type is its program):
 *   guest       started as 2 with two keys. It asks for a duplicate (2-2: same keys it was
 *               started with) and for a new one of its type (4: new id, new keys); the boot
 *               argument tells each which part it plays.
 *   outsider    started as 3 with one key of its own; tries everything it has no right to.
 *   probes      5 to 16: each breaks one rule and is expected to be stopped.
 *   late        17: started last with the keys 2 was started with; checks M still serves and,
 *               as the one environment the harness lets ask the hypervisor to damage stored
 *               bytes, surveys what damaged data reads as.
 *
 * No writable globals are allowed in this file (the image is shared and read-only).
 */

#include "shared.h"

#define BOOT         ((BootBlock *)ENV_PRIV)
#define SCRATCH_KEY  ((u8 *)(ENV_PRIV + 0x00020000u))     /* 128 KiB: a key being made */
#define SCRATCH_OUT  ((u8 *)(ENV_PRIV + 0x00040000u))     /* 8 KiB: data going to M */
#define SCRATCH_IN   ((u8 *)(ENV_PRIV + 0x00042000u))     /* 8 KiB: data coming from M */
#define BIG_BYTES    5000u

static u32  keyNext(u32 intHandle_a);
static void memFill(u8 *byDst_a, u8 byValue_a, u32 intLen_a);
static int  memSame(const u8 *byA_a, const u8 *byB_a, u32 intLen_a);
static int  nudgeIs(const char *strMailbox_a, const char *strFrom_a);
static void patternFill(u8 *byDst_a, u32 intLen_a, u32 intSeed_a);
static u32  programGuest(void);
static u32  programLate(void);
static u32  programOutsider(void);
static u32  programProbeCode(void);
static u32  programProbeIo(void);
static u32  programProbeJump(void);
static u32  programProbeMPtr(void);
static u32  programProbePastEnd(void);
static u32  programProbePriv(void);
static u32  programProbeRead(void);
static u32  programProbeSeg(void);
static u32  programProbeWrite(void);
static u32  readInto(const char *strMailbox_a, u8 *byRoom_a, u32 intRoom_a, MRequest *objReq_a);
static int  readIs(const char *strMailbox_a, const char *strText_a, const char *strFrom_a);
static int  retrieveIs(u32 intData_a, const u8 *byExpect_a, u32 intLen_a);
static u32  roleDuplicate(void);
static u32  roleFirst(void);
static u32  roleNew(void);
static u32  send(const char *strMailbox_a, const void *byData_a, u32 intLen_a, u32 intKeyA_a, u32 intKeyB_a);
static u32  store(const void *byData_a, u32 intLen_a, u32 intKeyA_a, u32 intKeyB_a);
static u32  strLen(const char *strText_a);
static void uCheck(const char *strName_a, int blnOk_a);
static void uLogNum(const char *strText_a, u32 intValue_a);

/* ask M: the operation and the address of a request block; the CPU switches to ring 1 */
static inline u32 mCall(u32 intOp_a, MRequest *objReq_a)
{
	u32 intResult;
	u32 intDummyB;
	u32 intDummyC;

	__asm__ __volatile__("lcall $0x42, $0"
		: "=a"(intResult), "=c"(intDummyB), "=d"(intDummyC)
		: "a"(intOp_a), "b"((u32)objReq_a)
		: "memory", "cc");

	return intResult;
}

/* ask the hypervisor */
static inline u32 sys(u32 intNumber_a, u32 intA_a, u32 intB_a, u32 intC_a)
{
	u32 intResult;

	__asm__ __volatile__("int $0x80"
		: "=a"(intResult)
		: "a"(intNumber_a), "b"(intA_a), "c"(intB_a), "d"(intC_a)
		: "memory");

	return intResult;
}

/* the handle after this one in this environment's own keys; 0 asks for the first */
static u32 keyNext(u32 intHandle_a)
{
	MRequest objReq;

	memFill((u8 *)&objReq, 0, sizeof(objReq));
	objReq.intHandle = intHandle_a;

	return mCall(M_KEY_NEXT, &objReq);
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

/* take the oldest nudge waiting for this environment: is it for this mailbox, from that sender? */
static int nudgeIs(const char *strMailbox_a, const char *strFrom_a)
{
	MRequest objReq;
	u8       byName[NAME_MAX];
	int      blnResult = 0;

	memFill((u8 *)&objReq, 0, sizeof(objReq));
	objReq.intMailbox = (u32)byName;
	objReq.intMailboxLen = sizeof(byName);
	if (mCall(M_NUDGE_TAKE, &objReq) == 1)
	{
		if (objReq.intMailboxLen == strLen(strMailbox_a))
		{
			blnResult = memSame(byName, (const u8 *)strMailbox_a, objReq.intMailboxLen)
			         && memSame((const u8 *)objReq.strFrom, (const u8 *)strFrom_a, strLen(strFrom_a) + 1u);
		}
	}

	return blnResult;
}

/* bytes that are not all alike, for keys and test data */
static void patternFill(u8 *byDst_a, u32 intLen_a, u32 intSeed_a)
{
	u32 intX = intSeed_a | 1u;
	u32 intI = 0;

	while (intI < intLen_a)
	{
		intX ^= intX << 13;
		intX ^= intX >> 17;
		intX ^= intX << 5;
		byDst_a[intI] = (u8)(intX >> 9);
		intI += 1;
	}
}

static u32 programGuest(void)
{
	u32 intResult;

	if (BOOT->intArg == ROLE_DUPLICATE)
	{
		intResult = roleDuplicate();
	}
	else if (BOOT->intArg == ROLE_NEW)
	{
		intResult = roleNew();
	}
	else
	{
		intResult = roleFirst();
	}

	return intResult;
}

/* 17: started last, with the keys 2 was started with */
static u32 programLate(void)
{
	const char *strPing = "ping: the first thing 2 stored";
	MRequest    objReq;
	u8          byBuf[64];
	u32         arrWord[2];
	u32         intData;
	u32         intStored;
	u32         intI = 0;
	u32         intDamaged = 0;
	u32         intUnchanged = 0;
	u32         intAltered = 0;
	u32         intLen;

	arrWord[0] = 0;
	arrWord[1] = 0;
	intLen = readInto("for the late one", (u8 *)arrWord, sizeof(arrWord), &objReq);
	intData = arrWord[0];
	uCheck("M still serves: read 2's note and retrieved 2's first data with the keys 2 was started with",
		(intLen == 1) && (objReq.intLength == sizeof(arrWord)) && retrieveIs(intData, (const u8 *)strPing, strLen(strPing)));

	/* damage survey: every stored byte of the data flipped in turn, then put back */
	intStored = sys(SYS_TEST_FLIP, intData, 0xFFFFFFFFu, 0);
	while ((intStored != SYS_ERROR) && (intI < intStored))
	{
		sys(SYS_TEST_FLIP, intData, intI, 0);
		memFill((u8 *)&objReq, 0, sizeof(objReq));
		memFill(byBuf, 0, sizeof(byBuf));
		objReq.intHandle = intData;
		objReq.intAddress = (u32)byBuf;
		objReq.intLength = sizeof(byBuf);
		intLen = mCall(M_RETRIEVE, &objReq);
		if (intLen == M_ERROR)
		{
			intDamaged += 1;
		}
		else if ((intLen == strLen(strPing)) && memSame(byBuf, (const u8 *)strPing, intLen))
		{
			intUnchanged += 1;
		}
		else
		{
			intAltered += 1;
		}
		sys(SYS_TEST_FLIP, intData, intI, 0);
		intI += 1;
	}
	uLogNum("damage survey, stored bytes flipped one at a time", intI);
	uLogNum("  no longer opens under its keys (nothing returned)", intDamaged);
	uLogNum("  padding or same value (original data returned)", intUnchanged);
	uLogNum("  changed data accepted as genuine", intAltered);
	uCheck("no damaged byte ever yields changed data accepted as genuine", (intStored != SYS_ERROR) && (intAltered == 0) && (intDamaged > 0));
	uCheck("with every byte put back the data retrieves correctly again", retrieveIs(intData, (const u8 *)strPing, strLen(strPing)));

	return 0;
}

/* 3: started with one key of its own. It was nudged about 2's mailbox and knows the names
 * of two others. */
static u32 programOutsider(void)
{
	const char *strBox = "9F1C2E7A4B6D4D0E8A3355C1D2E4F607";
	MRequest    objReq;
	u8          byBuf[64];
	u32         arrWord[2];
	u32         intOwn = keyNext(0);
	u32         intTheirData;
	u32         intTheirKey;

	uCheck("was started with one key of its own", (intOwn != 0) && (keyNext(intOwn) == 0));
	uCheck("was nudged by 2: you have a message in this mailbox", nudgeIs(strBox, "2"));
	uCheck("in that mailbox it can read the one message sent without keys, and neither of the two sent with keys",
		readIs(strBox, "a note anyone who knows this mailbox may read", "2")
		&& (readInto(strBox, byBuf, sizeof(byBuf), &objReq) == 0));
	uCheck("a key passed under two keys does not come to an environment that lacks them",
		(readInto("sealed key", byBuf, sizeof(byBuf), &objReq) == 0) && (keyNext(intOwn) == 0));

	arrWord[0] = 0;
	arrWord[1] = 0;
	readInto("for the late one", (u8 *)arrWord, sizeof(arrWord), &objReq);
	intTheirData = arrWord[0];
	intTheirKey = arrWord[1];

	memFill((u8 *)&objReq, 0, sizeof(objReq));
	objReq.intHandle = intTheirData;
	objReq.intAddress = (u32)byBuf;
	objReq.intLength = sizeof(byBuf);
	uCheck("knows the handle of 2's data but holds neither key: M gives it nothing",
		(intTheirData != 0) && (mCall(M_RETRIEVE, &objReq) == M_ERROR));

	memFill((u8 *)&objReq, 0, sizeof(objReq));
	objReq.intHandle = intTheirKey;
	objReq.intName = (u32)strBox;
	objReq.intNameLen = strLen(strBox);
	uCheck("knows the handle of one of 2's keys but does not hold the key: it cannot store, send, pass or remove with it",
		(intTheirKey != 0)
		&& (store(strBox, 8, intTheirKey, intTheirKey) == 0)
		&& (send(strBox, strBox, 8, intTheirKey, intTheirKey) == M_ERROR)
		&& (mCall(M_KEY_PASS, &objReq) == M_ERROR)
		&& (mCall(M_KEY_REMOVE, &objReq) == M_ERROR));

	uCheck("M refuses a request block, and a transfer, at an address that would wrap round into M's own memory",
		(mCall(M_KEY_NEXT, (MRequest *)((M_LINEAR + M_PRIV) - ENV_LINEAR)) == M_ERROR)
		&& (store((const void *)((M_LINEAR + M_PRIV) - ENV_LINEAR), 64, intOwn, intOwn) == 0));
	uCheck("the hypervisor refuses a call given an address outside this environment",
		sys(SYS_LOG, (u32)0x00100000u - ENV_LINEAR, 16, 0) == SYS_ERROR);
	uCheck("the harness's damage call is refused to an ordinary environment",
		sys(SYS_TEST_FLIP, intTheirData, 0, 0) == SYS_ERROR);
	uCheck("what only a vCPC may ask - the console, the clock, sleep, a full copy, a like version - is refused to it",   /* <--- NEW (this check) */
		(sys(SYS_CON_WRITE, (u32)SCRATCH_OUT, 4, 0) == SYS_ERROR) && (sys(SYS_CON_READ, (u32)SCRATCH_IN, 4, 0) == SYS_ERROR)
		&& (sys(SYS_SCREEN, (u32)SCRATCH_OUT, 80u + (24u << 8), 0) == SYS_ERROR) && (sys(SYS_TIME, (u32)SCRATCH_IN, 0, 0) == SYS_ERROR)
		&& (sys(SYS_CON_STATE, 0, 0, 0) == SYS_ERROR) && (sys(SYS_CON_NEXT, 0, 0, 0) == SYS_ERROR) && (sys(SYS_SLEEP, 1, 0, 0) == SYS_ERROR)
		&& (sys(SYS_CLONE, (u32)SCRATCH_IN, 0, 0) == SYS_ERROR) && (sys(SYS_LIKE, (u32)SCRATCH_IN, 0, 0) == SYS_ERROR));

	return 0;
}

static u32 programProbeCode(void)
{
	*((volatile u8 *)ENV_CODE) = 0;
	uCheck("wrote to the shared code image and was NOT stopped", 0);

	return 1;
}

static u32 programProbeIo(void)
{
	u8 byValue;

	__asm__ __volatile__("inb %1, %0" : "=a"(byValue) : "Nd"((u16)0x3FD));
	uCheck("read a hardware port directly and was NOT stopped", (int)(byValue & 0));

	return 1;
}

/* jump straight into M's code segment without going through the gate */
static u32 programProbeJump(void)
{
	__asm__ __volatile__("lcall $0x19, $0x00100000" : : : "eax", "ecx", "edx", "memory", "cc");
	uCheck("entered M's code without the gate and was NOT stopped", 0);

	return 1;
}

/* hand M a transfer from an address with nothing behind it: M faults while touching it,
 * before changing anything of its own, and this environment pays */
static u32 programProbeMPtr(void)
{
	u32 intOwn = keyNext(0);
	u32 intResult;

	intResult = store((const void *)(ENV_PRIV - 0x00100000u), 64, intOwn, intOwn);
	uCheck("gave M an address with nothing behind it and was NOT stopped", (int)(intResult & 0));

	return 1;
}

static u32 programProbePastEnd(void)
{
	volatile u8 byValue;

	byValue = *((volatile u8 *)(ENV_PRIV + BOOT->intPrivateBytes));
	uCheck("read past the end of own RAM and was NOT stopped", (int)(byValue & 0));

	return 1;
}

static u32 programProbePriv(void)
{
	u32 intValue;

	__asm__ __volatile__("mov %%cr0, %0" : "=r"(intValue));
	uCheck("ran a privileged instruction and was NOT stopped", (int)(intValue & 0));

	return 1;
}

/* Another environment's RAM, the hypervisor and all of M lie below this environment's
 * segment base: the only way to name them is an address that would wrap round, which the
 * segment limit refuses. */
static u32 programProbeRead(void)
{
	volatile u8 byValue;

	byValue = *((volatile u8 *)(BOOT->intArg - ENV_LINEAR));
	uCheck("read memory outside its segment and was NOT stopped", (int)(byValue & 0));

	return 1;
}

/* try to take M's data segment for itself */
static u32 programProbeSeg(void)
{
	__asm__ __volatile__("mov $0x21, %%ax; mov %%ax, %%es" : : : "eax");
	uCheck("loaded M's data segment and was NOT stopped", 0);

	return 1;
}

static u32 programProbeWrite(void)
{
	*((volatile u8 *)(BOOT->intArg - ENV_LINEAR)) = 0;
	uCheck("wrote to memory outside its segment and was NOT stopped", 0);

	return 1;
}

/* read the next message of a mailbox into this memory; returns M's result, details in the request */
static u32 readInto(const char *strMailbox_a, u8 *byRoom_a, u32 intRoom_a, MRequest *objReq_a)
{
	memFill((u8 *)objReq_a, 0, sizeof(MRequest));
	objReq_a->intName = (u32)strMailbox_a;
	objReq_a->intNameLen = strLen(strMailbox_a);
	objReq_a->intAddress = (u32)byRoom_a;
	objReq_a->intLength = intRoom_a;

	return mCall(M_READ, objReq_a);
}

/* is the next readable message of a mailbox this text, from that sender? */
static int readIs(const char *strMailbox_a, const char *strText_a, const char *strFrom_a)
{
	MRequest objReq;
	u8       byBuf[256];
	int      blnResult = 0;

	if (readInto(strMailbox_a, byBuf, sizeof(byBuf), &objReq) == 1)
	{
		if ((objReq.intKind == KIND_DATA) && (objReq.intLength == strLen(strText_a)))
		{
			blnResult = memSame(byBuf, (const u8 *)strText_a, objReq.intLength)
			         && memSame((const u8 *)objReq.strFrom, (const u8 *)strFrom_a, strLen(strFrom_a) + 1u);
		}
	}

	return blnResult;
}

/* retrieve stored data, naming only the data: is it exactly these bytes? */
static int retrieveIs(u32 intData_a, const u8 *byExpect_a, u32 intLen_a)
{
	MRequest objReq;
	u8       byBuf[256];
	u8      *byRoom = byBuf;
	u32      intRoom = sizeof(byBuf);
	int      blnResult = 0;

	if (intLen_a > sizeof(byBuf))
	{
		byRoom = SCRATCH_IN;
		intRoom = 8192u;
	}
	memFill((u8 *)&objReq, 0, sizeof(objReq));
	objReq.intHandle = intData_a;
	objReq.intAddress = (u32)byRoom;
	objReq.intLength = intRoom;
	if (mCall(M_RETRIEVE, &objReq) == intLen_a)
	{
		blnResult = memSame(byRoom, byExpect_a, intLen_a);
	}

	return blnResult;
}

/* 2-2: the duplicate. It was started with the keys 2 was started with. */
static u32 roleDuplicate(void)
{
	const char   *strPing = "ping: the first thing 2 stored";
	const char   *strSame = "stored under one key used for both layers";
	const char   *strBox = "9F1C2E7A4B6D4D0E8A3355C1D2E4F607";
	const char   *strKeyBox = "keys for my duplicate";
	volatile u32 *intMarker = (volatile u32 *)(ENV_PRIV + MARKER_OFFSET);
	MRequest      objReq;
	u32           arrData[5];
	u32           intKeyA = keyNext(0);
	u32           intKeyB = keyNext(intKeyA);
	u32           intGotA = 0;
	u32           intGotB = 0;
	u32           intI = 0;

	while (intI < 5)
	{
		arrData[intI] = 0;
		intI += 1;
	}

	uCheck("was named 2-2 by the hypervisor", memSame((const u8 *)BOOT->strId, (const u8 *)"2-2", 4));
	uCheck("own RAM is exactly the vCPC size (64 KiB + 4 MiB + logic)", BOOT->intPrivateBytes == VCPC_RAM);
	uCheck("does not see 2's marker at the same address (separate RAM)", *intMarker == 0);
	*intMarker = MARKER_SECOND;
	uCheck("was given the two keys 2 was started with, and not the keys 2 added afterwards",
		(intKeyA != 0) && (intKeyB != 0) && (keyNext(intKeyB) == 0));

	uCheck("was nudged by 2 twice: a message in one mailbox, then in another",
		nudgeIs(strBox, "2") && nudgeIs(strKeyBox, "2"));
	uCheck("read the three messages in 2's mailbox in order, the sealed ones with the keys it shares with 2, then nothing more",
		readIs(strBox, "a message under the two keys 2 was started with", "2")
		&& readIs(strBox, "a note anyone who knows this mailbox may read", "2")
		&& (readInto(strBox, (u8 *)arrData, 12, &objReq) == 1) && (objReq.intLength == 12)
		&& (readInto(strBox, (u8 *)&arrData[3], 8, &objReq) == 0));

	patternFill(SCRATCH_OUT, BIG_BYTES, 5);
	uCheck("retrieved what 2 stored under the keys they share, 5000 bytes included",
		retrieveIs(arrData[0], (const u8 *)strPing, strLen(strPing)) && retrieveIs(arrData[1], SCRATCH_OUT, BIG_BYTES));
	uCheck("cannot retrieve what 2 stored under a key 2 added afterwards",
		retrieveIs(arrData[2], (const u8 *)strSame, strLen(strSame)) == 0);

	/* two keys are waiting in the other mailbox, then the handles of data stored under them */
	if (readInto(strKeyBox, 0, 0, &objReq) == 1)
	{
		if (objReq.intKind == KIND_KEY)
		{
			intGotA = objReq.intHandle;
		}
	}
	if (readInto(strKeyBox, 0, 0, &objReq) == 1)
	{
		if (objReq.intKind == KIND_KEY)
		{
			intGotB = objReq.intHandle;
		}
	}
	uCheck("received two keys through a mailbox, as handles: one passed in the clear, one passed under two keys",
		(intGotA != 0) && (intGotB != 0) && (intGotA != intGotB)
		&& (keyNext(intKeyB) == intGotA) && (keyNext(intGotA) == intGotB) && (keyNext(intGotB) == 0));
	uCheck("data stored under the passed keys now comes back, including what it could not retrieve before",
		(readInto(strKeyBox, (u8 *)&arrData[3], 8, &objReq) == 1)
		&& retrieveIs(arrData[3], (const u8 *)"stored under a key that was then passed", 39)
		&& retrieveIs(arrData[4], (const u8 *)"stored under a passed key and a starting key", 44)
		&& retrieveIs(arrData[2], (const u8 *)strSame, strLen(strSame)));

	memFill((u8 *)&objReq, 0, sizeof(objReq));
	objReq.intName = (u32)"2";
	objReq.intNameLen = 1;
	objReq.intMailbox = (u32)"reply to 2";
	objReq.intMailboxLen = 10;
	uCheck("replied to 2 through another mailbox and nudged it",
		(send("reply to 2", "pong", 4, intKeyA, intKeyB) == 0) && (mCall(M_NUDGE, &objReq) == 0));

	return 0;
}

/* 2: the first guest, started by the hypervisor with two keys */
static u32 roleFirst(void)
{
	const char   *strPing = "ping: the first thing 2 stored";
	const char   *strSame = "stored under one key used for both layers";
	const char   *strBox = "9F1C2E7A4B6D4D0E8A3355C1D2E4F607";
	const char   *strKeyBox = "keys for my duplicate";
	volatile u32 *intMarker = (volatile u32 *)(ENV_PRIV + MARKER_OFFSET);
	volatile u8  *byFirst = (volatile u8 *)(ENV_PRIV + 0x4000u);
	volatile u8  *byLast = (volatile u8 *)(ENV_PRIV + VCPC_RAM - 1u);
	MRequest      objReq;
	char          strId[ENV_ID_BYTES];
	u32           arrData[5];
	u32           arrWord[2];
	u32           intKeyA = keyNext(0);
	u32           intKeyB = keyNext(intKeyA);
	u32           intKeyC;
	u32           intKeyD;
	u32           intTries = 0;
	int           blnFound = 0;
	int           blnOk;

	uCheck("own RAM is exactly the vCPC size (64 KiB + 4 MiB + logic)", BOOT->intPrivateBytes == VCPC_RAM);
	*byFirst = 0x5A;
	*byLast = 0xA5;
	uCheck("first and last byte of own RAM are usable", (*byFirst == 0x5A) && (*byLast == 0xA5));
	*intMarker = MARKER_FIRST;
	uCheck("was started with two keys, which M names by handle", (intKeyA != 0) && (intKeyB != 0) && (intKeyA != intKeyB) && (keyNext(intKeyB) == 0));

	/* add a key: 128 KiB of this environment's memory goes to M, a handle comes back */
	patternFill(SCRATCH_KEY, KEY_BYTES, 77);
	memFill((u8 *)&objReq, 0, sizeof(objReq));
	objReq.intAddress = (u32)SCRATCH_KEY;
	intKeyC = mCall(M_KEY_ADD, &objReq);
	uCheck("added a key of its own and got a handle; adding the same key again gives the same handle",
		(intKeyC != 0) && (intKeyC != intKeyA) && (intKeyC != intKeyB) && (keyNext(intKeyB) == intKeyC) && (mCall(M_KEY_ADD, &objReq) == intKeyC));

	/* store and retrieve */
	patternFill(SCRATCH_OUT, BIG_BYTES, 5);
	arrData[0] = store(strPing, strLen(strPing), intKeyA, intKeyB);
	arrData[1] = store(SCRATCH_OUT, BIG_BYTES, intKeyB, intKeyA);
	arrData[2] = store(strSame, strLen(strSame), intKeyC, intKeyC);
	uCheck("stored three pieces of data, each under two key handles: 30 bytes, 5000 bytes, and one under the same key twice",
		(arrData[0] != 0) && (arrData[1] != 0) && (arrData[2] != 0) && (arrData[0] != arrData[1]) && (arrData[1] != arrData[2]));
	uCheck("retrieved all three naming only the data: M worked out which keys open each",
		retrieveIs(arrData[0], (const u8 *)strPing, strLen(strPing))
		&& retrieveIs(arrData[1], SCRATCH_OUT, BIG_BYTES)
		&& retrieveIs(arrData[2], (const u8 *)strSame, strLen(strSame)));

	memFill(SCRATCH_IN, 0xEE, 128);
	memFill((u8 *)&objReq, 0, sizeof(objReq));
	objReq.intHandle = arrData[1];
	objReq.intAddress = (u32)SCRATCH_IN;
	objReq.intLength = 100;
	uCheck("a retrieve into too little room is refused and nothing is written",
		(mCall(M_RETRIEVE, &objReq) == M_ERROR) && (SCRATCH_IN[0] == 0xEE) && (SCRATCH_IN[99] == 0xEE));
	uCheck("storing needs two handles of keys it holds: one handle, or a made-up handle, is refused",
		(store(strPing, 4, intKeyA, 0) == 0) && (store(strPing, 4, intKeyA ^ intKeyB ^ 0x5A5A5A5Au, intKeyA) == 0));

	/* remove a key */
	memFill((u8 *)&objReq, 0, sizeof(objReq));
	objReq.intHandle = intKeyC;
	blnOk = (mCall(M_KEY_REMOVE, &objReq) == 0);
	uCheck("removed its own key: what was stored under it no longer comes back, and the handle is dead",
		blnOk && (retrieveIs(arrData[2], (const u8 *)strSame, strLen(strSame)) == 0) && (keyNext(intKeyB) == 0)
		&& (store(strPing, 4, intKeyC, intKeyC) == 0) && (mCall(M_KEY_REMOVE, &objReq) == M_ERROR));
	memFill((u8 *)&objReq, 0, sizeof(objReq));
	objReq.intAddress = (u32)SCRATCH_KEY;
	intKeyC = mCall(M_KEY_ADD, &objReq);
	uCheck("added the same key back: what was stored under it comes back",
		(intKeyC != 0) && retrieveIs(arrData[2], (const u8 *)strSame, strLen(strSame)));

	/* have M make keys: only a handle comes back, never the key   <--- NEW (this block) */
	{
		u32 intMadeA;
		u32 intMadeB;
		u32 intMadeData;

		memFill((u8 *)&objReq, 0, sizeof(objReq));
		objReq.intLength = KEY_BYTES;
		intMadeA = mCall(M_KEY_CREATE, &objReq);
		intMadeB = mCall(M_KEY_CREATE, &objReq);
		blnOk = (intMadeA != 0) && (intMadeA != M_ERROR) && (intMadeB != 0) && (intMadeB != M_ERROR) && (intMadeA != intMadeB)
			&& (intMadeA != intKeyA) && (intMadeA != intKeyB) && (intMadeA != intKeyC)
			&& (keyNext(intKeyC) == intMadeA) && (keyNext(intMadeA) == intMadeB) && (keyNext(intMadeB) == 0);
		intMadeData = store(strPing, strLen(strPing), intMadeA, intMadeB);
		blnOk = blnOk && (intMadeData != 0) && retrieveIs(intMadeData, (const u8 *)strPing, strLen(strPing));
		objReq.intLength = KEY_BYTES / 2;
		blnOk = blnOk && (mCall(M_KEY_CREATE, &objReq) == 0);
		objReq.intLength = 0;
		blnOk = blnOk && (mCall(M_KEY_CREATE, &objReq) == 0) && (keyNext(intMadeB) == 0);
		memFill((u8 *)&objReq, 0, sizeof(objReq));
		objReq.intHandle = intMadeA;
		blnOk = (mCall(M_KEY_REMOVE, &objReq) == 0) && blnOk;
		objReq.intHandle = intMadeB;
		blnOk = (mCall(M_KEY_REMOVE, &objReq) == 0) && blnOk;
		uCheck("had M make two keys of the size asked: two handles, two different keys, both its own, data stored under them comes back; a size M cannot use is refused",
			blnOk && (keyNext(intKeyC) == 0));
	}

	/* ask the hypervisor for more of itself */
	memFill((u8 *)strId, 0, sizeof(strId));
	blnOk = (sys(SYS_DUPLICATE, (u32)strId, ROLE_DUPLICATE, 0) == 0);
	uCheck("asked the hypervisor \"duplicate me\" and was told the duplicate is 2-2", blnOk && memSame((const u8 *)strId, (const u8 *)"2-2", 4));
	memFill((u8 *)strId, 0, sizeof(strId));
	blnOk = (sys(SYS_CREATE, (u32)strId, ROLE_NEW, 0) == 0);
	uCheck("asked the hypervisor for a new one of its type and was told its id is 4", blnOk && memSame((const u8 *)strId, (const u8 *)"4", 2));

	/* messages: a mailbox exists as soon as it is named */
	uCheck("sent three messages to a mailbox named by a GUID: two under its two starting keys, one without keys",
		(send(strBox, "a message under the two keys 2 was started with", 47, intKeyA, intKeyB) == 0)
		&& (send(strBox, "a note anyone who knows this mailbox may read", 45, 0, 0) == 0)
		&& (send(strBox, arrData, 12, intKeyA, intKeyB) == 0));
	uCheck("a message needs two key handles or none: one handle is refused", send(strBox, "x", 1, intKeyA, 0) == M_ERROR);
	arrWord[0] = arrData[0];
	arrWord[1] = intKeyA;
	uCheck("a mailbox name can be anything: sent to two named in plain words",
		(send("for the late one", arrWord, 8, 0, 0) == 0) && (send("for the new one", arrWord, 4, 0, 0) == 0));

	/* pass keys */
	patternFill(SCRATCH_KEY, KEY_BYTES, 99);
	memFill((u8 *)&objReq, 0, sizeof(objReq));
	objReq.intAddress = (u32)SCRATCH_KEY;
	intKeyD = mCall(M_KEY_ADD, &objReq);
	arrData[3] = store("stored under a key that was then passed", 39, intKeyC, intKeyC);
	arrData[4] = store("stored under a passed key and a starting key", 44, intKeyD, intKeyA);
	memFill((u8 *)&objReq, 0, sizeof(objReq));
	objReq.intName = (u32)strKeyBox;
	objReq.intNameLen = strLen(strKeyBox);
	objReq.intHandle = intKeyC;
	blnOk = (mCall(M_KEY_PASS, &objReq) == 0);
	objReq.intHandle = intKeyD;
	objReq.intKeyA = intKeyA;
	objReq.intKeyB = intKeyB;
	blnOk = blnOk && (mCall(M_KEY_PASS, &objReq) == 0);
	objReq.intName = (u32)"sealed key";
	objReq.intNameLen = 10;
	blnOk = blnOk && (mCall(M_KEY_PASS, &objReq) == 0);
	uCheck("passed two keys through a mailbox, one in the clear and one under its two starting keys",
		blnOk && (intKeyD != 0) && (arrData[3] != 0) && (arrData[4] != 0) && (send(strKeyBox, &arrData[3], 8, 0, 0) == 0));

	/* nudges */
	memFill((u8 *)&objReq, 0, sizeof(objReq));
	objReq.intMailbox = (u32)strBox;
	objReq.intMailboxLen = strLen(strBox);
	objReq.intName = (u32)"2-2";
	objReq.intNameLen = 3;
	blnOk = (mCall(M_NUDGE, &objReq) == 0);
	objReq.intName = (u32)"3";
	objReq.intNameLen = 1;
	blnOk = blnOk && (mCall(M_NUDGE, &objReq) == 0);
	objReq.intName = (u32)"2-2";
	objReq.intNameLen = 3;
	objReq.intMailbox = (u32)strKeyBox;
	objReq.intMailboxLen = strLen(strKeyBox);
	blnOk = blnOk && (mCall(M_NUDGE, &objReq) == 0);
	objReq.intName = (u32)"4";
	objReq.intNameLen = 1;
	objReq.intMailbox = (u32)"for the new one";
	objReq.intMailboxLen = 15;
	blnOk = blnOk && (mCall(M_NUDGE, &objReq) == 0);
	uCheck("nudged 2-2, 3 and 4: you have a message in this mailbox", blnOk);
	objReq.intName = (u32)"nobody";
	objReq.intNameLen = 6;
	uCheck("nudging an environment that does not exist is refused", mCall(M_NUDGE, &objReq) == M_ERROR);

	/* wait to be nudged about the reply */
	while ((blnFound == 0) && (intTries < 50))
	{
		sys(SYS_YIELD, 0, 0, 0);
		if (nudgeIs("reply to 2", "2-2"))
		{
			blnFound = 1;
		}
		intTries += 1;
	}
	uCheck("was nudged by 2-2 and read its reply", blnFound && readIs("reply to 2", "pong", "2-2"));
	uCheck("own marker is intact after 2-2 wrote to the same address in its own RAM", *intMarker == MARKER_FIRST);

	return 0;
}

/* 4: a new one of the same type as 2: its own id, its own new keys */
static u32 roleNew(void)
{
	volatile u32 *intMarker = (volatile u32 *)(ENV_PRIV + MARKER_OFFSET);
	MRequest      objReq;
	u8            byBuf[64];
	u32           intTheirData = 0;
	u32           intKeyA = keyNext(0);
	u32           intKeyB = keyNext(intKeyA);
	u32           intOwn;

	uCheck("is a new one of 2's type: its own id 4, the same size, fresh RAM",
		memSame((const u8 *)BOOT->strId, (const u8 *)"4", 2) && (BOOT->intPrivateBytes == VCPC_RAM) && (*intMarker == 0));
	uCheck("was started with two keys of its own, as many as 2 was", (intKeyA != 0) && (intKeyB != 0) && (keyNext(intKeyB) == 0));

	uCheck("was nudged by 2 and read the note 2 left without keys",
		nudgeIs("for the new one", "2") && (readInto("for the new one", (u8 *)&intTheirData, 4, &objReq) == 1) && (intTheirData != 0));
	memFill((u8 *)&objReq, 0, sizeof(objReq));
	objReq.intHandle = intTheirData;
	objReq.intAddress = (u32)byBuf;
	objReq.intLength = sizeof(byBuf);
	uCheck("its keys are new, not 2's: it cannot retrieve 2's data", mCall(M_RETRIEVE, &objReq) == M_ERROR);

	intOwn = store("data of the new one", 19, intKeyA, intKeyB);
	uCheck("its own keys work: stored and retrieved its own data", (intOwn != 0) && retrieveIs(intOwn, (const u8 *)"data of the new one", 19));

	return 0;
}

/* send a message to a mailbox, under two key handles or (both 0) none */
static u32 send(const char *strMailbox_a, const void *byData_a, u32 intLen_a, u32 intKeyA_a, u32 intKeyB_a)
{
	MRequest objReq;

	memFill((u8 *)&objReq, 0, sizeof(objReq));
	objReq.intName = (u32)strMailbox_a;
	objReq.intNameLen = strLen(strMailbox_a);
	objReq.intAddress = (u32)byData_a;
	objReq.intLength = intLen_a;
	objReq.intKeyA = intKeyA_a;
	objReq.intKeyB = intKeyB_a;

	return mCall(M_SEND, &objReq);
}

/* store data under two key handles; a data handle comes back, 0 if refused */
static u32 store(const void *byData_a, u32 intLen_a, u32 intKeyA_a, u32 intKeyB_a)
{
	MRequest objReq;

	memFill((u8 *)&objReq, 0, sizeof(objReq));
	objReq.intAddress = (u32)byData_a;
	objReq.intLength = intLen_a;
	objReq.intKeyA = intKeyA_a;
	objReq.intKeyB = intKeyB_a;

	return mCall(M_STORE, &objReq);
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

static void uCheck(const char *strName_a, int blnOk_a)
{
	sys(SYS_CHECK, (u32)strName_a, strLen(strName_a), (u32)blnOk_a);
}

static void uLogNum(const char *strText_a, u32 intValue_a)
{
	sys(SYS_LOGNUM, (u32)strText_a, strLen(strText_a), intValue_a);
}

void *memcpy(void *byDst_a, const void *bySrc_a, unsigned int intLen_a)
{
	u8       *byDst = (u8 *)byDst_a;
	const u8 *bySrc = (const u8 *)bySrc_a;
	u32       intI = 0;

	while (intI < intLen_a)
	{
		byDst[intI] = bySrc[intI];
		intI += 1;
	}

	return byDst_a;
}

void *memset(void *byDst_a, int intValue_a, unsigned int intLen_a)
{
	memFill((u8 *)byDst_a, (u8)intValue_a, intLen_a);

	return byDst_a;
}

/* every environment starts here, in ring 2, on its own stack in its own RAM */
void __attribute__((section(".entry"))) userEntry(void)
{
	u32 intProgram = BOOT->intProgram;
	u32 intResult = 99;

	if (intProgram == PROG_GUEST)
	{
		intResult = programGuest();
	}
	else if (intProgram == PROG_OUTSIDER)
	{
		intResult = programOutsider();
	}
	else if (intProgram == PROG_LATE)
	{
		intResult = programLate();
	}
	else if (intProgram == PROG_PROBE_READ)
	{
		intResult = programProbeRead();
	}
	else if (intProgram == PROG_PROBE_WRITE)
	{
		intResult = programProbeWrite();
	}
	else if (intProgram == PROG_PROBE_PRIV)
	{
		intResult = programProbePriv();
	}
	else if (intProgram == PROG_PROBE_PAST_END)
	{
		intResult = programProbePastEnd();
	}
	else if (intProgram == PROG_PROBE_CODE)
	{
		intResult = programProbeCode();
	}
	else if (intProgram == PROG_PROBE_IO)
	{
		intResult = programProbeIo();
	}
	else if (intProgram == PROG_PROBE_SEG)
	{
		intResult = programProbeSeg();
	}
	else if (intProgram == PROG_PROBE_JUMP)
	{
		intResult = programProbeJump();
	}
	else if (intProgram == PROG_PROBE_MPTR)
	{
		intResult = programProbeMPtr();
	}

	sys(SYS_EXIT, intResult, 0, 0);

	while (1)
	{
	}
}
