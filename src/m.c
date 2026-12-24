/* cnode - M. Ring 1.
 *
 * M is two things: the keys, and the secured mailboxes. All the RAM the machine has left
 * over is M's heap, and those two things are what fills it.
 *
 * An environment (ring 2) asks M the way a program asks a device for a DMA transfer. It
 * fills in a request block in its own memory - which of its memory, which mailbox, which
 * keys - and calls the gate. M moves the bytes itself, straight out of or into the
 * environment's memory, however many there are. What an environment can ask:
 *
 *   add a key                 128 KiB of the caller's memory becomes a key; a handle comes back
 *   remove a key              by handle
 *   store data                under two key handles (they may be the same key); a handle comes back
 *   retrieve data             by its handle; no keys are named, M knows what it holds
 *   send a message            to a mailbox that exists as soon as it is named, with two key
 *                             handles or with none
 *   read a message            the next one in a mailbox that the caller can read
 *   nudge an environment      "you have a message in this mailbox"
 *   pass a key                to whoever reads a mailbox; they receive a handle
 *
 * There is one scheme and only M knows it: the tamperproof check (Rolling Hash 2, 64-bit),
 * then microBRICS2 under the inner key, then BRICS2 under the outer key. A transfer is cut
 * into chunks and each chunk goes through the scheme on its own. A decode never refuses;
 * whether something is the caller's is decided afterwards by whether the tamperproof check
 * verifies under two keys the caller holds.
 *
 * M is mapped into every environment's address space, but everything of M's lies below the
 * base of the ring 2 segments, so an environment cannot address a byte of it: not the keys,
 * not the mailboxes, not the heap. The only way in is the call gate, which the CPU turns
 * into a switch to ring 1 on M's own stack. The hypervisor is not on that path.
 *
 * This image is read-only: no writable globals. All of M's state is in its own RAM.
 * BRICS2 / microBRICS2: UNINTELLIGENCE SOFTWARE LICENSE v2.0. ZOSCII core: MIT.
 */

#include "shared.h"

#define HEAPBASE    ((u8 *)M_HEAP)
#define AT(type, offset) ((type *)(HEAPBASE + (offset)))
#define STATE       ((MState *)M_PRIV)

#define HEAP_START  16u             /* offset 0 is never a record, so 0 can mean "none" */
#define BLOCK_HEAD  8u              /* each piece of heap: [size][next free piece, or the used mark] */
#define BLOCK_USED  0xA110CA7Eu

#define PAD_MIN     10u             /* prefix / suffix length, 10 or more */
#define POS_MIN     10u             /* encoder's choice of position range; a decoder takes any */
#define POS_MAX     90u
#define BLOCK_MOST  512u            /* the largest block either layer writes */

typedef struct
{
	u32 intBits;                    /* element width: 4 = nibble, 8 = byte */
	u32 intAddrBytes;               /* address width when stored: 1 or 2 bytes */
	u32 intSpace;                   /* how many elements an address can reach */
	u32 intBlockMin;
	u32 intBlockMax;
	u32 intPadMax;
	u32 intPhCount;                 /* addresses in the position header */
}
Layer;

typedef struct
{
	u8 *byOut;
	u32 intMax;
	u32 intPos;
	int blnOk;
}
Writer;

static const u32   g_arrSteps[TAMPER_BYTES] = { 1, 3, 5, 7, 13, 17, 19, 23 };
static const Layer g_objBrics = { 8, 2, 65536, 128, 512, 64, 1 };
static const Layer g_objMicro = { 4, 1, 256, 32, 128, 15, 2 };

static int blockPlan(const Layer *objLayer_a, const u8 *byKey_a, u32 intRomAt_a, const u8 *byMessage_a, u32 intStart_a, u32 intSize_a, u32 *intOffset_a, u16 *arrAddr_a);
static void boxAppend(u32 intBox_a, u32 intMsg_a);
static u32 boxGet(const u8 *byName_a, u32 intNameLen_a, int blnCreate_a);
static u32 callerKey(u32 intHandle_a);
static int chainDeliver(u32 intFirst_a, u32 intInner_a, u32 intOuter_a, u8 *byDest_a, u32 intTotal_a);
static void chainFree(u32 intFirst_a);
static int chainIdentify(u32 intFirst_a, u32 *intInner_a, u32 *intOuter_a);
static u32 chainStore(u32 intInner_a, u32 intOuter_a, const u8 *bySource_a, u32 intTotal_a);
static u32 chunkLoad(u32 intInner_a, u32 intOuter_a, u32 intChunk_a, u8 *byOut_a);
static u32 chunkStore(u32 intInner_a, u32 intOuter_a, const u8 *byData_a, u32 intLen_a);
static u32 elementAt(const Layer *objLayer_a, const u8 *byMessage_a, u32 intIndex_a);
static int findAddress(const Layer *objLayer_a, const u8 *byKey_a, u32 intRomAt_a, u32 intOffset_a, u32 intValue_a);
static u32 handleNew(void);
static u32 heapAlloc(u32 intBytes_a);
static void heapFree(u32 intOffset_a);
static u32 itemFind(u32 intHandle_a);
static u32 keyAdopt(u32 intKey_a);
static u32 keyIntern(const u8 *byBytes_a);
static void keyRelease(u32 intKey_a);
static u32 layerDecode(const Layer *objLayer_a, const u8 *byKey_a, const u8 *byWire_a, u32 intLen_a, u8 *byOut_a, u32 intOutMax_a);
static int layerEncode(const Layer *objLayer_a, const u8 *byKey_a, const u8 *byMessage_a, u32 intLen_a, u8 *byOut_a, u32 intOutMax_a);
static int listAdd(u32 *intFirst_a, u32 *intCount_a, u32 intKey_a);
static int listRemove(u32 *intFirst_a, u32 *intCount_a, u32 intKey_a);
static u8 *mCallerPtr(u32 intPtr_a, u32 intLen_a);
static void memCopy(u8 *byDst_a, const u8 *bySrc_a, u32 intLen_a);
static void memFill(u8 *byDst_a, u8 byValue_a, u32 intLen_a);
static int memSame(const u8 *byA_a, const u8 *byB_a, u32 intLen_a);
static u32 mRngNext(void);
static void mStart(void);
static void mTouch(u8 *byPtr_a, u32 intLen_a, int blnWrite_a);
static u32 nameTake(u32 intName_a, u32 intNameLen_a, u8 *byName_a);
static u32 opKeyAdd(const MRequest *objReq_a);
static u32 opKeyCreate(const MRequest *objReq_a);   /* <--- NEW */
static u32 opKeyNext(const MRequest *objReq_a);
static u32 opKeyPass(const MRequest *objReq_a);
static u32 opKeyRemove(const MRequest *objReq_a);
static u32 opNudge(const MRequest *objReq_a);
static u32 opNudgeTake(const MRequest *objReq_a, MRequest *objBack_a);
static u32 opRead(const MRequest *objReq_a, MRequest *objBack_a);
static u32 opRetrieve(const MRequest *objReq_a);
static u32 opSend(const MRequest *objReq_a);
static u32 opStore(const MRequest *objReq_a);
static u32 randomInt(u32 intRange_a);
static u32 readAddress(const Layer *objLayer_a, const u8 *byWire_a, u32 intPos_a);
static u32 romAt(const Layer *objLayer_a, const u8 *byKey_a, u32 intRomAt_a, u32 intIndex_a);
static void tamperHash(const u8 *byData_a, u32 intLen_a, u8 *byOut_a);
static void writeAddress(const Layer *objLayer_a, Writer *objWriter_a, u32 intAddress_a);
static void writeByte(Writer *objWriter_a, u32 intValue_a);
static void writeValue(const Layer *objLayer_a, const u8 *byKey_a, u32 intRomAt_a, Writer *objWriter_a, u32 intValue_a);

void mHyperService(void);
u32 mService(u32 intOp_a, u32 intRequest_a);

/* Two ways into M, at fixed places at the start of the image.
 *   mGate   the call gate from ring 2 lands here, in ring 1, on M's stack, with the
 *           caller's registers intact and the caller's data segments still loaded: switch
 *           to M's data segment, serve, switch back, return to ring 2.
 *   mHyper  the hypervisor enters here to hand M the keys an environment starts with, and
 *           is returned to through int 0x81, which ring 2 may not use. */
__asm__(
	".section .entry, \"ax\"\n"
	".globl mGate\n"
	"mGate:\n"
	"	jmp mGateBody\n"
	"	.balign 16\n"
	"mHyper:\n"
	"	jmp mHyperBody\n"
	"mGateBody:\n"
	"	push %ds\n"
	"	push %es\n"
	"	push %ebx\n"
	"	push %eax\n"
	"	mov $0x21, %ax\n"
	"	mov %ax, %ds\n"
	"	mov %ax, %es\n"
	"	call mService\n"
	"	add $8, %esp\n"
	"	pop %es\n"
	"	pop %ds\n"
	"	lret\n"
	"mHyperBody:\n"
	"	call mHyperService\n"
	"	int $0x81\n"
	"mHyperStop:\n"
	"	jmp mHyperStop\n"
	".text\n"
);

/* Choose an offset for one block and find an address for each of its elements under that
 * offset. A random offset is tried until every element of the block has an address. */
static int blockPlan(const Layer *objLayer_a, const u8 *byKey_a, u32 intRomAt_a, const u8 *byMessage_a, u32 intStart_a, u32 intSize_a, u32 *intOffset_a, u16 *arrAddr_a)
{
	int blnResult = 0;
	u32 intTries = 0;
	u32 intOffset;
	u32 intI;
	int intAddress;
	int blnAll;

	while ((blnResult == 0) && (intTries < 2000))
	{
		intOffset = randomInt(objLayer_a->intSpace);
		blnAll = 1;
		intI = 0;
		while ((intI < intSize_a) && blnAll)
		{
			intAddress = findAddress(objLayer_a, byKey_a, intRomAt_a, intOffset, elementAt(objLayer_a, byMessage_a, intStart_a + intI));
			if (intAddress < 0)
			{
				blnAll = 0;
			}
			else
			{
				arrAddr_a[intI] = (u16)intAddress;
			}
			intI += 1;
		}
		if (blnAll)
		{
			*intOffset_a = intOffset;
			blnResult = 1;
		}
		intTries += 1;
	}

	return blnResult;
}

/* add a message to the end of a mailbox */
static void boxAppend(u32 intBox_a, u32 intMsg_a)
{
	MBox *objBox = AT(MBox, intBox_a);

	if (objBox->intLastMsg == 0)
	{
		objBox->intFirstMsg = intMsg_a;
	}
	else
	{
		AT(MMsg, objBox->intLastMsg)->intNext = intMsg_a;
	}
	objBox->intLastMsg = intMsg_a;
	objBox->intCount += 1;
	STATE->intMessages += 1;
}

/* The mailbox with this name, or 0. A mailbox is implied: with blnCreate_a it comes into
 * being the first time it is named. */
static u32 boxGet(const u8 *byName_a, u32 intNameLen_a, int blnCreate_a)
{
	MState *objState = STATE;
	MBox   *objBox;
	u32     intResult = 0;
	u32     intBox = objState->intBoxFirst;

	while ((intBox != 0) && (intResult == 0))
	{
		objBox = AT(MBox, intBox);
		if (objBox->intNameLen == intNameLen_a)
		{
			if (memSame(AT(u8, intBox + sizeof(MBox)), byName_a, intNameLen_a))
			{
				intResult = intBox;
			}
		}
		intBox = objBox->intNext;
	}

	if ((intResult == 0) && blnCreate_a)
	{
		intResult = heapAlloc(sizeof(MBox) + intNameLen_a);
		if (intResult != 0)
		{
			objBox = AT(MBox, intResult);
			objBox->intNext = objState->intBoxFirst;
			objBox->intFirstMsg = 0;
			objBox->intLastMsg = 0;
			objBox->intCount = 0;
			objBox->intFirstCursor = 0;
			objBox->intNameLen = intNameLen_a;
			memCopy(AT(u8, intResult + sizeof(MBox)), byName_a, intNameLen_a);
			objState->intBoxFirst = intResult;
			objState->intBoxes += 1;
		}
	}

	return intResult;
}

/* The key with this handle, if the calling environment holds it; otherwise 0. A handle is
 * no use to an environment that does not hold the key. */
static u32 callerKey(u32 intHandle_a)
{
	MState *objState = STATE;
	u32     intResult = 0;
	u32     intLink = objState->arrKeyFirst[objState->intCurrent];

	while ((intLink != 0) && (intResult == 0))
	{
		if ((intHandle_a != 0) && (AT(MKey, AT(MKeyLink, intLink)->intKey)->intHandle == intHandle_a))
		{
			intResult = AT(MKeyLink, intLink)->intKey;
		}
		intLink = AT(MKeyLink, intLink)->intNext;
	}

	return intResult;
}

/* Decode a whole chain of chunks. With byDest_a 0 nothing is written: it only checks that
 * every chunk opens and the lengths add up, so a transfer is never left half done. */
static int chainDeliver(u32 intFirst_a, u32 intInner_a, u32 intOuter_a, u8 *byDest_a, u32 intTotal_a)
{
	u8  byData[CHUNK_DATA];
	int blnResult = 1;
	u32 intChunk = intFirst_a;
	u32 intDone = 0;
	u32 intLen;

	while ((intChunk != 0) && blnResult)
	{
		intLen = chunkLoad(intInner_a, intOuter_a, intChunk, byData);
		if ((intLen == M_ERROR) || ((intDone + intLen) > intTotal_a))
		{
			blnResult = 0;
		}
		else
		{
			if (byDest_a != 0)
			{
				memCopy(byDest_a + intDone, byData, intLen);
			}
			intDone += intLen;
		}
		intChunk = AT(MChunk, intChunk)->intNext;
	}
	if (intDone != intTotal_a)
	{
		blnResult = 0;
	}

	return blnResult;
}

static void chainFree(u32 intFirst_a)
{
	u32 intChunk = intFirst_a;
	u32 intNext;

	while (intChunk != 0)
	{
		intNext = AT(MChunk, intChunk)->intNext;
		heapFree(intChunk);
		intChunk = intNext;
	}
}

/* Which two of the caller's keys open this chain? M is told nothing: it tries what it holds
 * for the caller, every outer key with every inner key, on the first chunk, until the
 * tamperproof check verifies. */
static int chainIdentify(u32 intFirst_a, u32 *intInner_a, u32 *intOuter_a)
{
	u8        byPlain[CHUNK_PLAIN];
	u8        byTmp[INNER_MAX];
	u8        byHash[TAMPER_BYTES];
	MState   *objState = STATE;
	MChunk   *objChunk = AT(MChunk, intFirst_a);
	u8       *byBlob = AT(u8, intFirst_a + sizeof(MChunk));
	int       blnResult = 0;
	u32       intOuterLink = objState->arrKeyFirst[objState->intCurrent];
	u32       intInnerLink;
	u32       intInnerLen;
	u32       intPlainLen;

	while ((intOuterLink != 0) && (blnResult == 0))
	{
		intInnerLen = layerDecode(&g_objBrics, AT(MKey, AT(MKeyLink, intOuterLink)->intKey)->byKey, byBlob, objChunk->intLen, byTmp, sizeof(byTmp));
		intInnerLink = objState->arrKeyFirst[objState->intCurrent];
		while ((intInnerLink != 0) && (blnResult == 0))
		{
			intPlainLen = layerDecode(&g_objMicro, AT(MKey, AT(MKeyLink, intInnerLink)->intKey)->byKey, byTmp, intInnerLen, byPlain, sizeof(byPlain));
			if (intPlainLen >= TAMPER_BYTES)
			{
				tamperHash(&byPlain[TAMPER_BYTES], intPlainLen - TAMPER_BYTES, byHash);
				if (memSame(byHash, byPlain, TAMPER_BYTES))
				{
					*intInner_a = AT(MKeyLink, intInnerLink)->intKey;
					*intOuter_a = AT(MKeyLink, intOuterLink)->intKey;
					blnResult = 1;
				}
			}
			intInnerLink = AT(MKeyLink, intInnerLink)->intNext;
		}
		intOuterLink = AT(MKeyLink, intOuterLink)->intNext;
	}

	return blnResult;
}

/* Take intTotal_a bytes and put them on the heap as a chain of chunks. Returns the first
 * chunk, or 0 with nothing left behind. */
static u32 chainStore(u32 intInner_a, u32 intOuter_a, const u8 *bySource_a, u32 intTotal_a)
{
	u32 intResult = 0;
	u32 intLast = 0;
	u32 intDone = 0;
	u32 intLen;
	u32 intChunk;
	int blnOk = 1;
	int blnMore = 1;

	while (blnOk && blnMore)
	{
		intLen = intTotal_a - intDone;
		if (intLen > CHUNK_DATA)
		{
			intLen = CHUNK_DATA;
		}
		intChunk = chunkStore(intInner_a, intOuter_a, bySource_a + intDone, intLen);
		if (intChunk == 0)
		{
			blnOk = 0;
		}
		else
		{
			if (intLast == 0)
			{
				intResult = intChunk;
			}
			else
			{
				AT(MChunk, intLast)->intNext = intChunk;
			}
			intLast = intChunk;
			intDone += intLen;
		}
		if (intDone >= intTotal_a)
		{
			blnMore = 0;
		}
	}

	if (blnOk == 0)
	{
		chainFree(intResult);
		intResult = 0;
	}

	return intResult;
}

/* One stored chunk back into plain bytes: up to CHUNK_DATA of them, or M_ERROR if these two
 * keys do not open it (the tamperproof check inside does not verify). intInner_a 0 means
 * the chunk was stored without keys. */
static u32 chunkLoad(u32 intInner_a, u32 intOuter_a, u32 intChunk_a, u8 *byOut_a)
{
	u8      byPlain[CHUNK_PLAIN];
	u8      byTmp[INNER_MAX];
	u8      byHash[TAMPER_BYTES];
	MChunk *objChunk = AT(MChunk, intChunk_a);
	u8     *byBlob = AT(u8, intChunk_a + sizeof(MChunk));
	u32     intResult = M_ERROR;
	u32     intInnerLen;
	u32     intPlainLen;

	if (intInner_a == 0)
	{
		if (objChunk->intLen <= CHUNK_DATA)
		{
			memCopy(byOut_a, byBlob, objChunk->intLen);
			intResult = objChunk->intLen;
		}
	}
	else
	{
		intInnerLen = layerDecode(&g_objBrics, AT(MKey, intOuter_a)->byKey, byBlob, objChunk->intLen, byTmp, sizeof(byTmp));
		intPlainLen = layerDecode(&g_objMicro, AT(MKey, intInner_a)->byKey, byTmp, intInnerLen, byPlain, sizeof(byPlain));
		if (intPlainLen >= TAMPER_BYTES)
		{
			tamperHash(&byPlain[TAMPER_BYTES], intPlainLen - TAMPER_BYTES, byHash);
			if (memSame(byHash, byPlain, TAMPER_BYTES))
			{
				memCopy(byOut_a, &byPlain[TAMPER_BYTES], intPlainLen - TAMPER_BYTES);
				intResult = intPlainLen - TAMPER_BYTES;
			}
		}
	}

	return intResult;
}

/* Put up to CHUNK_DATA bytes on the heap as one chunk. With keys it goes through the
 * scheme: tamperproof, then microBRICS2 under the inner key, then BRICS2 under the outer
 * key. Without keys (both 0) it is stored as it is. Returns the chunk, or 0. */
static u32 chunkStore(u32 intInner_a, u32 intOuter_a, const u8 *byData_a, u32 intLen_a)
{
	u8      byPlain[CHUNK_PLAIN];
	u8      byTmp[INNER_MAX];
	u8      byBlob[OUTER_MAX];
	MChunk *objChunk;
	u32     intResult = 0;
	int     intInnerLen;
	int     intBlobLen = -1;

	if (intInner_a == 0)
	{
		intResult = heapAlloc(sizeof(MChunk) + intLen_a);
		if (intResult != 0)
		{
			memCopy(AT(u8, intResult + sizeof(MChunk)), byData_a, intLen_a);
			intBlobLen = (int)intLen_a;
		}
	}
	else
	{
		tamperHash(byData_a, intLen_a, byPlain);
		memCopy(&byPlain[TAMPER_BYTES], byData_a, intLen_a);
		intInnerLen = layerEncode(&g_objMicro, AT(MKey, intInner_a)->byKey, byPlain, TAMPER_BYTES + intLen_a, byTmp, sizeof(byTmp));
		if (intInnerLen > 0)
		{
			intBlobLen = layerEncode(&g_objBrics, AT(MKey, intOuter_a)->byKey, byTmp, (u32)intInnerLen, byBlob, sizeof(byBlob));
		}
		if (intBlobLen > 0)
		{
			intResult = heapAlloc(sizeof(MChunk) + (u32)intBlobLen);
			if (intResult != 0)
			{
				memCopy(AT(u8, intResult + sizeof(MChunk)), byBlob, (u32)intBlobLen);
			}
		}
	}

	if (intResult != 0)
	{
		objChunk = AT(MChunk, intResult);
		objChunk->intNext = 0;
		objChunk->intLen = (u32)intBlobLen;
	}

	return intResult;
}

/* element n of a message: a byte, or for the nibble layer the high then the low nibble */
static u32 elementAt(const Layer *objLayer_a, const u8 *byMessage_a, u32 intIndex_a)
{
	u32 intResult;

	if (objLayer_a->intBits == 8)
	{
		intResult = byMessage_a[intIndex_a];
	}
	else if ((intIndex_a & 1u) == 0)
	{
		intResult = (u32)(byMessage_a[intIndex_a >> 1] >> 4);
	}
	else
	{
		intResult = (u32)(byMessage_a[intIndex_a >> 1] & 15);
	}

	return intResult;
}

/* an address whose element, under this offset, is the wanted value: start at a random
 * place, walk forward round the end, first match */
static int findAddress(const Layer *objLayer_a, const u8 *byKey_a, u32 intRomAt_a, u32 intOffset_a, u32 intValue_a)
{
	int intResult = -1;
	u32 intStart = randomInt(objLayer_a->intSpace);
	u32 intStep = 0;
	u32 intAddress;

	while ((intStep < objLayer_a->intSpace) && (intResult < 0))
	{
		intAddress = (intStart + intStep) % objLayer_a->intSpace;
		if (romAt(objLayer_a, byKey_a, intRomAt_a, intOffset_a + intAddress) == intValue_a)
		{
			intResult = (int)intAddress;
		}
		intStep += 1;
	}

	return intResult;
}

/* A new random number to name a key or a piece of stored data: never 0, never one in use. */
static u32 handleNew(void)
{
	MState *objState = STATE;
	u32     intResult = 0;
	u32     intWalk;
	int     blnTaken;

	while (intResult == 0)
	{
		intResult = mRngNext() ^ (mRngNext() << 11);
		blnTaken = 0;
		intWalk = objState->intKeyFirst;
		while (intWalk != 0)
		{
			if (AT(MKey, intWalk)->intHandle == intResult)
			{
				blnTaken = 1;
			}
			intWalk = AT(MKey, intWalk)->intNext;
		}
		intWalk = objState->intItemFirst;
		while (intWalk != 0)
		{
			if (AT(MItem, intWalk)->intHandle == intResult)
			{
				blnTaken = 1;
			}
			intWalk = AT(MItem, intWalk)->intNext;
		}
		if (blnTaken)
		{
			intResult = 0;
		}
	}

	return intResult;
}

/* A piece of the heap. First a freed piece that is big enough, otherwise fresh heap, which
 * may grow as far as the hypervisor says there is RAM for. Returns its offset, or 0. */
static u32 heapAlloc(u32 intBytes_a)
{
	MState *objState = STATE;
	u32     intNeed = (intBytes_a + BLOCK_HEAD + 3u) & ~3u;
	u32     intResult = 0;
	u32     intPrev = 0;
	u32     intCur = objState->intFreeFirst;
	u32     intSize;
	u32     intRest;

	while ((intCur != 0) && (intResult == 0))
	{
		intSize = *AT(u32, intCur - 8u);
		if (intSize >= intNeed)
		{
			if (intPrev == 0)
			{
				objState->intFreeFirst = *AT(u32, intCur - 4u);
			}
			else
			{
				*AT(u32, intPrev - 4u) = *AT(u32, intCur - 4u);
			}
			/* hand back what is left over as its own free piece */
			if ((intSize - intNeed) >= 64u)
			{
				intRest = intCur + intNeed;
				*AT(u32, intRest - 8u) = intSize - intNeed;
				*AT(u32, intRest - 4u) = objState->intFreeFirst;
				objState->intFreeFirst = intRest;
				*AT(u32, intCur - 8u) = intNeed;
			}
			intResult = intCur;
		}
		else
		{
			intPrev = intCur;
			intCur = *AT(u32, intCur - 4u);
		}
	}

	if (intResult == 0)
	{
		if ((intNeed >= intBytes_a) && (objState->intHeapUsed <= objState->intHeapLimit) && (intNeed <= (objState->intHeapLimit - objState->intHeapUsed)))
		{
			intResult = objState->intHeapUsed + BLOCK_HEAD;
			*AT(u32, intResult - 8u) = intNeed;
			objState->intHeapUsed += intNeed;
		}
	}

	if (intResult != 0)
	{
		*AT(u32, intResult - 4u) = BLOCK_USED;
	}

	return intResult;
}

/* Give a piece back. It is wiped first, so nothing that was stored outlives its removal. */
static void heapFree(u32 intOffset_a)
{
	MState *objState = STATE;

	if (intOffset_a != 0)
	{
		memFill(AT(u8, intOffset_a), 0, *AT(u32, intOffset_a - 8u) - BLOCK_HEAD);
		*AT(u32, intOffset_a - 4u) = objState->intFreeFirst;
		objState->intFreeFirst = intOffset_a;
	}
}

static u32 itemFind(u32 intHandle_a)
{
	u32 intResult = 0;
	u32 intItem = STATE->intItemFirst;

	while ((intItem != 0) && (intResult == 0))
	{
		if ((intHandle_a != 0) && (AT(MItem, intItem)->intHandle == intHandle_a))
		{
			intResult = intItem;
		}
		intItem = AT(MItem, intItem)->intNext;
	}

	return intResult;
}

/* A key record has just been filled in: if M already has the very same key, drop the new
 * record and use the one it has, so one key is one handle. Returns the key to use. */
static u32 keyAdopt(u32 intKey_a)
{
	MState *objState = STATE;
	MKey   *objKey = AT(MKey, intKey_a);
	u32     intResult = 0;
	u32     intWalk = objState->intKeyFirst;

	while ((intWalk != 0) && (intResult == 0))
	{
		if (memSame(AT(MKey, intWalk)->byKey, objKey->byKey, KEY_BYTES))
		{
			intResult = intWalk;
		}
		intWalk = AT(MKey, intWalk)->intNext;
	}

	if (intResult != 0)
	{
		heapFree(intKey_a);
	}
	else
	{
		objKey->intHandle = handleNew();
		objKey->intRefs = 0;
		objKey->intNext = objState->intKeyFirst;
		objState->intKeyFirst = intKey_a;
		objState->intKeys += 1;
		intResult = intKey_a;
	}

	return intResult;
}

/* Take in 128 KiB as a key. Returns the key, or 0 if there is no room. */
static u32 keyIntern(const u8 *byBytes_a)
{
	u32 intResult = heapAlloc(sizeof(MKey));

	if (intResult != 0)
	{
		memCopy(AT(MKey, intResult)->byKey, byBytes_a, KEY_BYTES);
		intResult = keyAdopt(intResult);
	}

	return intResult;
}

/* One holder has let go of a key. When nobody holds it any more it is wiped and freed. */
static void keyRelease(u32 intKey_a)
{
	MState *objState = STATE;
	MKey   *objKey = AT(MKey, intKey_a);
	u32     intWalk;

	if (objKey->intRefs > 0)
	{
		objKey->intRefs -= 1;
	}
	if (objKey->intRefs == 0)
	{
		if (objState->intKeyFirst == intKey_a)
		{
			objState->intKeyFirst = objKey->intNext;
		}
		else
		{
			intWalk = objState->intKeyFirst;
			while (intWalk != 0)
			{
				if (AT(MKey, intWalk)->intNext == intKey_a)
				{
					AT(MKey, intWalk)->intNext = objKey->intNext;
				}
				intWalk = AT(MKey, intWalk)->intNext;
			}
		}
		objState->intKeys -= 1;
		heapFree(intKey_a);
	}
}

/* Decode one BRICS2-family layer. It never refuses: a wrong key or damaged bytes still
 * give something. Layout: [position header][file header][prefix][blocks][suffix]; each
 * block is [next offset][next size][its addresses]. */
static u32 layerDecode(const Layer *objLayer_a, const u8 *byKey_a, const u8 *byWire_a, u32 intLen_a, u8 *byOut_a, u32 intOutMax_a)
{
	u32 intA = objLayer_a->intAddrBytes;
	u32 intBits = objLayer_a->intBits;
	u32 intHeader = (objLayer_a->intPhCount + 6u) * intA;
	u32 intFh = objLayer_a->intPhCount * intA;
	u32 intResult = 0;
	u32 intElements = 0;
	u32 intElementMax = intOutMax_a * (8u / intBits);
	u32 intPosition;
	u32 intRom;
	u32 intOffset;
	u32 intSize;
	u32 intNextOffset;
	u32 intNextSize;
	u32 intPos;
	u32 intEnd;
	u32 intSuffix;
	u32 intCount;
	u32 intI;
	u32 intValue;

	if (intLen_a >= intHeader)
	{
		/* the position header is read in the base ROM (the key from its start) */
		if (objLayer_a->intPhCount == 2)
		{
			intPosition = (romAt(objLayer_a, byKey_a, 0, readAddress(objLayer_a, byWire_a, intA)) << intBits)
			            | romAt(objLayer_a, byKey_a, 0, readAddress(objLayer_a, byWire_a, 0));
		}
		else
		{
			intPosition = romAt(objLayer_a, byKey_a, 0, readAddress(objLayer_a, byWire_a, 0));
		}
		intRom = (KEY_BYTES / 100u) * intPosition;   /* divide first, then multiply */

		intOffset = (romAt(objLayer_a, byKey_a, intRom, readAddress(objLayer_a, byWire_a, intFh + intA)) << intBits)
		          | romAt(objLayer_a, byKey_a, intRom, readAddress(objLayer_a, byWire_a, intFh));
		intSize = (romAt(objLayer_a, byKey_a, intRom, readAddress(objLayer_a, byWire_a, intFh + (3u * intA))) << intBits)
		        | romAt(objLayer_a, byKey_a, intRom, readAddress(objLayer_a, byWire_a, intFh + (2u * intA)));
		intPos = intHeader + romAt(objLayer_a, byKey_a, intRom, readAddress(objLayer_a, byWire_a, intFh + (4u * intA)));
		intSuffix = romAt(objLayer_a, byKey_a, intRom, readAddress(objLayer_a, byWire_a, intFh + (5u * intA)));
		intEnd = 0;
		if (intSuffix < intLen_a)
		{
			intEnd = intLen_a - intSuffix;
		}

		while ((intPos + (4u * intA)) <= intEnd)
		{
			intNextOffset = (romAt(objLayer_a, byKey_a, intRom, readAddress(objLayer_a, byWire_a, intPos + intA)) << intBits)
			              | romAt(objLayer_a, byKey_a, intRom, readAddress(objLayer_a, byWire_a, intPos));
			intNextSize = (romAt(objLayer_a, byKey_a, intRom, readAddress(objLayer_a, byWire_a, intPos + (3u * intA))) << intBits)
			            | romAt(objLayer_a, byKey_a, intRom, readAddress(objLayer_a, byWire_a, intPos + (2u * intA)));
			intPos += 4u * intA;

			intCount = intSize;
			if (intCount > ((intEnd - intPos) / intA))
			{
				intCount = (intEnd - intPos) / intA;
			}

			intI = 0;
			while (intI < intCount)
			{
				if (intElements < intElementMax)
				{
					intValue = romAt(objLayer_a, byKey_a, intRom, intOffset + readAddress(objLayer_a, byWire_a, intPos + (intI * intA)));
					if (intBits == 8)
					{
						byOut_a[intElements] = (u8)intValue;
					}
					else if ((intElements & 1u) == 0)
					{
						byOut_a[intElements >> 1] = (u8)(intValue << 4);
					}
					else
					{
						byOut_a[intElements >> 1] = (u8)(byOut_a[intElements >> 1] | intValue);
					}
					intElements += 1;
				}
				intI += 1;
			}
			intPos += intCount * intA;

			intOffset = intNextOffset;
			intSize = intNextSize;
		}
	}

	intResult = intElements / (8u / intBits);

	return intResult;
}

/* Encode one BRICS2-family layer. Returns the encoded length, or -1 if the key cannot carry
 * this message or the output does not fit. */
static int layerEncode(const Layer *objLayer_a, const u8 *byKey_a, const u8 *byMessage_a, u32 intLen_a, u8 *byOut_a, u32 intOutMax_a)
{
	u16    arrCur[BLOCK_MOST];
	u16    arrNext[BLOCK_MOST];
	Writer objWriter;
	u32    intBits = objLayer_a->intBits;
	u32    intTotal = intLen_a * (8u / intBits);
	u32    intPrefix = PAD_MIN + randomInt(objLayer_a->intPadMax - PAD_MIN + 1u);
	u32    intSuffix = PAD_MIN + randomInt(objLayer_a->intPadMax - PAD_MIN + 1u);
	u32    intPosition = 0;
	u32    intRom = 0;
	u32    intTries = 0;
	u32    intDone = 0;
	u32    intCurSize;
	u32    intCurOffset = 0;
	u32    intNextSize;
	u32    intNextOffset = 0;
	u32    intI;
	int    intPhLow = -1;
	int    intPhHigh = -1;
	int    intPadLow;
	int    intPadHigh;
	int    intResult = -1;
	int    blnMore = 1;

	objWriter.byOut = byOut_a;
	objWriter.intMax = intOutMax_a;
	objWriter.intPos = 0;
	objWriter.blnOk = 1;

	/* position header: a position whose value the base ROM can carry */
	while (((intPhLow < 0) || (intPhHigh < 0)) && (intTries < 1000))
	{
		intPosition = POS_MIN + randomInt(POS_MAX - POS_MIN + 1u);
		if (objLayer_a->intPhCount == 2)
		{
			intPhLow = findAddress(objLayer_a, byKey_a, 0, 0, intPosition & 15u);
			intPhHigh = findAddress(objLayer_a, byKey_a, 0, 0, intPosition >> intBits);
		}
		else
		{
			intPhLow = findAddress(objLayer_a, byKey_a, 0, 0, intPosition);
			intPhHigh = 0;
		}
		intTries += 1;
	}
	if ((intPhLow < 0) || (intPhHigh < 0))
	{
		objWriter.blnOk = 0;
	}
	intRom = (KEY_BYTES / 100u) * intPosition;

	/* first block */
	intCurSize = objLayer_a->intBlockMin + randomInt(objLayer_a->intBlockMax - objLayer_a->intBlockMin + 1u);
	if (intCurSize > intTotal)
	{
		intCurSize = intTotal;
	}
	if (objWriter.blnOk)
	{
		objWriter.blnOk = blockPlan(objLayer_a, byKey_a, intRom, byMessage_a, 0, intCurSize, &intCurOffset, arrCur);
	}

	if (objWriter.blnOk)
	{
		writeAddress(objLayer_a, &objWriter, (u32)intPhLow);
		if (objLayer_a->intPhCount == 2)
		{
			writeAddress(objLayer_a, &objWriter, (u32)intPhHigh);
		}
		writeValue(objLayer_a, byKey_a, intRom, &objWriter, intCurOffset);
		writeValue(objLayer_a, byKey_a, intRom, &objWriter, intCurSize);
		intPadLow = findAddress(objLayer_a, byKey_a, intRom, 0, intPrefix);
		intPadHigh = findAddress(objLayer_a, byKey_a, intRom, 0, intSuffix);
		if ((intPadLow < 0) || (intPadHigh < 0))
		{
			objWriter.blnOk = 0;
		}
		else
		{
			writeAddress(objLayer_a, &objWriter, (u32)intPadLow);
			writeAddress(objLayer_a, &objWriter, (u32)intPadHigh);
		}

		intI = 0;
		while (intI < intPrefix)
		{
			writeByte(&objWriter, randomInt(256));
			intI += 1;
		}
	}

	while (objWriter.blnOk && blnMore)
	{
		intDone += intCurSize;

		if (intDone < intTotal)
		{
			/* this block's header names the next block's offset and size */
			intNextSize = objLayer_a->intBlockMin + randomInt(objLayer_a->intBlockMax - objLayer_a->intBlockMin + 1u);
			if (intNextSize > (intTotal - intDone))
			{
				intNextSize = intTotal - intDone;
			}
			objWriter.blnOk = blockPlan(objLayer_a, byKey_a, intRom, byMessage_a, intDone, intNextSize, &intNextOffset, arrNext);
			if (objWriter.blnOk)
			{
				writeValue(objLayer_a, byKey_a, intRom, &objWriter, intNextOffset);
				writeValue(objLayer_a, byKey_a, intRom, &objWriter, intNextSize);
			}
		}
		else
		{
			/* final block: its "next" values are unused noise */
			blnMore = 0;
			intNextSize = 0;
			intI = 0;
			while (intI < (4u * objLayer_a->intAddrBytes))
			{
				writeByte(&objWriter, randomInt(256));
				intI += 1;
			}
		}

		intI = 0;
		while (intI < intCurSize)
		{
			writeAddress(objLayer_a, &objWriter, arrCur[intI]);
			intI += 1;
		}

		if (blnMore)
		{
			intI = 0;
			while (intI < intNextSize)
			{
				arrCur[intI] = arrNext[intI];
				intI += 1;
			}
			intCurSize = intNextSize;
			intCurOffset = intNextOffset;
		}
	}

	intI = 0;
	while (intI < intSuffix)
	{
		writeByte(&objWriter, randomInt(256));
		intI += 1;
	}

	if (objWriter.blnOk)
	{
		intResult = (int)objWriter.intPos;
	}

	return intResult;
}

/* Add a key to the end of a key list, unless it is already there. Returns 1 if the key is
 * in the list afterwards. */
static int listAdd(u32 *intFirst_a, u32 *intCount_a, u32 intKey_a)
{
	int blnResult = 0;
	u32 intLink = *intFirst_a;
	u32 intLast = 0;
	u32 intNew;

	while (intLink != 0)
	{
		if (AT(MKeyLink, intLink)->intKey == intKey_a)
		{
			blnResult = 1;
		}
		intLast = intLink;
		intLink = AT(MKeyLink, intLink)->intNext;
	}

	if ((blnResult == 0) && (intKey_a != 0))
	{
		intNew = heapAlloc(sizeof(MKeyLink));
		if (intNew != 0)
		{
			AT(MKeyLink, intNew)->intNext = 0;
			AT(MKeyLink, intNew)->intKey = intKey_a;
			if (intLast == 0)
			{
				*intFirst_a = intNew;
			}
			else
			{
				AT(MKeyLink, intLast)->intNext = intNew;
			}
			*intCount_a += 1;
			AT(MKey, intKey_a)->intRefs += 1;
			blnResult = 1;
		}
	}

	return blnResult;
}

/* Take a key out of a key list. Returns 1 if it was there. */
static int listRemove(u32 *intFirst_a, u32 *intCount_a, u32 intKey_a)
{
	int blnResult = 0;
	u32 intLink = *intFirst_a;
	u32 intPrev = 0;
	u32 intNext;

	while ((intLink != 0) && (blnResult == 0))
	{
		intNext = AT(MKeyLink, intLink)->intNext;
		if (AT(MKeyLink, intLink)->intKey == intKey_a)
		{
			if (intPrev == 0)
			{
				*intFirst_a = intNext;
			}
			else
			{
				AT(MKeyLink, intPrev)->intNext = intNext;
			}
			heapFree(intLink);
			*intCount_a -= 1;
			blnResult = 1;
		}
		else
		{
			intPrev = intLink;
		}
		intLink = intNext;
	}

	return blnResult;
}

/* Turn an address the environment gave into M's address for the same byte, or 0 if the
 * range is not wholly inside the environment's own segment. Without this check an address
 * that wraps round would land in M's own memory. */
static u8 *mCallerPtr(u32 intPtr_a, u32 intLen_a)
{
	u8 *byResult = 0;
	u32 intLast = intPtr_a + intLen_a - 1u;

	if ((intLen_a > 0) && (intLast >= intPtr_a) && (intLast <= ENV_SEG_LIMIT))
	{
		byResult = (u8 *)(intPtr_a + ENV_TO_M);
	}

	return byResult;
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

/* address picking only - which of the equal ROM entries gets used */
static u32 mRngNext(void)
{
	MState *objState = STATE;
	u64     intX = objState->intRng;

	intX ^= intX << 13;
	intX ^= intX >> 7;
	intX ^= intX << 17;
	objState->intRng = intX;

	return (u32)(intX >> 11);
}

/* first use: an empty heap */
static void mStart(void)
{
	MState *objState = STATE;

	if (objState->intMagic != M_MAGIC)
	{
		objState->intMagic = M_MAGIC;
		objState->intHeapUsed = HEAP_START;
		objState->intFreeFirst = 0;
		objState->intKeyFirst = 0;
		objState->intItemFirst = 0;
		objState->intBoxFirst = 0;
		objState->intKeys = 0;
		objState->intItems = 0;
		objState->intBoxes = 0;
		objState->intMessages = 0;
		objState->intRng = (((u64)objState->intSeed) << 32) | 0x9E3779B9u;
	}
}

/* Touch every page of the caller's memory that a transfer will use, before M changes
 * anything of its own. If the caller gave memory it does not have, the fault happens here,
 * the hypervisor stops the caller, and M is left exactly as it was. */
static void mTouch(u8 *byPtr_a, u32 intLen_a, int blnWrite_a)
{
	volatile u8 *byWalk = (volatile u8 *)byPtr_a;
	u32          intOffset = 0;
	u8           byValue;

	while (intOffset < intLen_a)
	{
		byValue = byWalk[intOffset];
		if (blnWrite_a)
		{
			byWalk[intOffset] = byValue;
		}
		intOffset += 4096u;
	}
	if (intLen_a > 0)
	{
		byValue = byWalk[intLen_a - 1u];
		if (blnWrite_a)
		{
			byWalk[intLen_a - 1u] = byValue;
		}
	}
}

/* copy a mailbox name out of the caller into M; returns its length, or 0 if it is not usable */
static u32 nameTake(u32 intName_a, u32 intNameLen_a, u8 *byName_a)
{
	u32 intResult = 0;
	u8 *byCaller;

	if ((intNameLen_a >= 1u) && (intNameLen_a <= NAME_MAX))
	{
		byCaller = mCallerPtr(intName_a, intNameLen_a);
		if (byCaller != 0)
		{
			memCopy(byName_a, byCaller, intNameLen_a);
			intResult = intNameLen_a;
		}
	}

	return intResult;
}

/* add a key: the environment hands over 128 KiB of its own memory, M keeps it and gives
 * back a handle. From then on the environment needs only the handle. */
static u32 opKeyAdd(const MRequest *objReq_a)
{
	MState *objState = STATE;
	u32     intEnv = objState->intCurrent;
	u32     intResult = 0;
	u32     intKey;
	u8     *bySource = mCallerPtr(objReq_a->intAddress, KEY_BYTES);

	if (bySource != 0)
	{
		mTouch(bySource, KEY_BYTES, 0);
		intKey = keyIntern(bySource);
		if (intKey != 0)
		{
			if (listAdd(&objState->arrKeyFirst[intEnv], &objState->arrKeyCount[intEnv], intKey))
			{
				intResult = AT(MKey, intKey)->intHandle;
			}
			else if (AT(MKey, intKey)->intRefs == 0)
			{
				AT(MKey, intKey)->intRefs = 1;
				keyRelease(intKey);
			}
		}
	}

	return intResult;
}

/* M makes a key of the size asked and the caller holds it; the handle comes back. The
 * caller never has the key's bytes.
 * For now: the bytes are an ordinary generator's (xorshift), started from the machine's
 * uptime count (the processor's cycle counter) at the moment of the ask and from nothing
 * else. Plain random, not balanced: nothing makes each byte value come up equally often.
 * TODO (docs/TODO.md): make the key the way the C# NuGet package does.
 * The only size the scheme can use is KEY_BYTES, so any other size is answered 0. */   /* <--- NEW (this function) */
static u32 opKeyCreate(const MRequest *objReq_a)
{
	MState *objState = STATE;
	u32     intEnv = objState->intCurrent;
	u32     intResult = 0;
	u32     intKey;
	u32     intLow;
	u32     intHigh;
	u32     intI = 0;
	u64     intX;
	u8     *byKey;

	if (objReq_a->intLength == KEY_BYTES)
	{
		intKey = heapAlloc(sizeof(MKey));
		if (intKey != 0)
		{
			__asm__ __volatile__("rdtsc" : "=a"(intLow), "=d"(intHigh));
			intX = (((u64)intHigh) << 32) | intLow;
			if (intX == 0)
			{
				intX = 1;
			}
			byKey = AT(MKey, intKey)->byKey;
			while (intI < objReq_a->intLength)
			{
				intX ^= intX << 13;
				intX ^= intX >> 7;
				intX ^= intX << 17;
				byKey[intI] = (u8)(intX >> 24);
				intI += 1;
			}
			intKey = keyAdopt(intKey);
			if (listAdd(&objState->arrKeyFirst[intEnv], &objState->arrKeyCount[intEnv], intKey))
			{
				intResult = AT(MKey, intKey)->intHandle;
			}
			else if (AT(MKey, intKey)->intRefs == 0)
			{
				AT(MKey, intKey)->intRefs = 1;
				keyRelease(intKey);
			}
		}
	}

	return intResult;
}

/* the handle after this one in the caller's own keys; 0 asks for the first, 0 comes back at the end */
static u32 opKeyNext(const MRequest *objReq_a)
{
	MState *objState = STATE;
	u32     intResult = 0;
	u32     intLink = objState->arrKeyFirst[objState->intCurrent];
	int     blnTake = (objReq_a->intHandle == 0);
	int     blnDone = 0;

	while ((intLink != 0) && (blnDone == 0))
	{
		if (blnTake)
		{
			intResult = AT(MKey, AT(MKeyLink, intLink)->intKey)->intHandle;
			blnDone = 1;
		}
		else if (AT(MKey, AT(MKeyLink, intLink)->intKey)->intHandle == objReq_a->intHandle)
		{
			blnTake = 1;
		}
		intLink = AT(MKeyLink, intLink)->intNext;
	}

	return intResult;
}

/* pass a key to whoever reads the mailbox. With two key handles the key itself goes through
 * the scheme and only a reader holding those two keys receives it; with none, any reader does.
 * The reader receives a handle. The key's bytes never enter an environment. */
static u32 opKeyPass(const MRequest *objReq_a)
{
	u8      byName[NAME_MAX];
	MState *objState = STATE;
	MMsg   *objMsg;
	u32     intResult = M_ERROR;
	u32     intNameLen = nameTake(objReq_a->intName, objReq_a->intNameLen, byName);
	u32     intKey = callerKey(objReq_a->intHandle);
	u32     intInner = callerKey(objReq_a->intKeyA);
	u32     intOuter = callerKey(objReq_a->intKeyB);
	u32     intPlain = ((objReq_a->intKeyA == 0) && (objReq_a->intKeyB == 0));
	u32     intBox;
	u32     intMsg;
	u32     intChain = 0;
	int     blnOk = 0;

	if ((intNameLen != 0) && (intKey != 0) && (intPlain || ((intInner != 0) && (intOuter != 0))))
	{
		blnOk = 1;
		if (intPlain == 0)
		{
			intChain = chainStore(intInner, intOuter, AT(MKey, intKey)->byKey, KEY_BYTES);
			if (intChain == 0)
			{
				blnOk = 0;
			}
		}
	}

	if (blnOk)
	{
		intBox = boxGet(byName, intNameLen, 1);
		intMsg = heapAlloc(sizeof(MMsg));
		if ((intBox != 0) && (intMsg != 0))
		{
			objMsg = AT(MMsg, intMsg);
			objMsg->intNext = 0;
			objMsg->intKind = KIND_KEY;
			objMsg->intFrom = objState->intCurrent;
			objMsg->intTotal = KEY_BYTES;
			objMsg->intFirstChunk = intChain;
			objMsg->intEncoded = (intPlain == 0);
			objMsg->intKey = 0;
			if (intPlain)
			{
				/* the message holds the key until it is read */
				objMsg->intKey = intKey;
				AT(MKey, intKey)->intRefs += 1;
			}
			boxAppend(intBox, intMsg);
			intResult = 0;
		}
		else
		{
			chainFree(intChain);
			heapFree(intMsg);
		}
	}

	return intResult;
}

/* remove a key from the caller's own keys */
static u32 opKeyRemove(const MRequest *objReq_a)
{
	MState *objState = STATE;
	u32     intEnv = objState->intCurrent;
	u32     intResult = M_ERROR;
	u32     intKey = callerKey(objReq_a->intHandle);

	if (intKey != 0)
	{
		if (listRemove(&objState->arrKeyFirst[intEnv], &objState->arrKeyCount[intEnv], intKey))
		{
			keyRelease(intKey);
			intResult = 0;
		}
	}

	return intResult;
}

/* nudge another environment: "you have a message in this mailbox" */
static u32 opNudge(const MRequest *objReq_a)
{
	u8      byName[NAME_MAX];
	MState *objState = STATE;
	u32     intResult = M_ERROR;
	u32     intTarget = M_MAX_ENVS;
	u32     intNameLen = nameTake(objReq_a->intMailbox, objReq_a->intMailboxLen, byName);
	u32     intNudge;
	u32     intI = 0;
	u8     *byId = 0;

	if ((objReq_a->intNameLen >= 1u) && (objReq_a->intNameLen < ENV_ID_BYTES))
	{
		byId = mCallerPtr(objReq_a->intName, objReq_a->intNameLen);
	}
	if (byId != 0)
	{
		while (intI < M_MAX_ENVS)
		{
			if ((objState->arrId[intI][0] != 0) && (objState->arrId[intI][objReq_a->intNameLen] == 0))
			{
				if (memSame((const u8 *)objState->arrId[intI], byId, objReq_a->intNameLen))
				{
					intTarget = intI;
				}
			}
			intI += 1;
		}
	}

	if ((intTarget < M_MAX_ENVS) && (intNameLen != 0))
	{
		intNudge = heapAlloc(sizeof(MNudge) + intNameLen);
		if (intNudge != 0)
		{
			AT(MNudge, intNudge)->intNext = 0;
			AT(MNudge, intNudge)->intFrom = objState->intCurrent;
			AT(MNudge, intNudge)->intNameLen = intNameLen;
			memCopy(AT(u8, intNudge + sizeof(MNudge)), byName, intNameLen);
			if (objState->arrNudgeLast[intTarget] == 0)
			{
				objState->arrNudgeFirst[intTarget] = intNudge;
			}
			else
			{
				AT(MNudge, objState->arrNudgeLast[intTarget])->intNext = intNudge;
			}
			objState->arrNudgeLast[intTarget] = intNudge;
			intResult = 0;
		}
	}

	return intResult;
}

/* take the oldest nudge waiting for the caller: the mailbox name goes to the caller's
 * memory, and who sent it into the request */
static u32 opNudgeTake(const MRequest *objReq_a, MRequest *objBack_a)
{
	MState *objState = STATE;
	MNudge *objNudge;
	u32     intEnv = objState->intCurrent;
	u32     intResult = 0;
	u32     intNudge = objState->arrNudgeFirst[intEnv];
	u8     *byDest;

	if (intNudge != 0)
	{
		objNudge = AT(MNudge, intNudge);
		intResult = M_ERROR;
		byDest = mCallerPtr(objReq_a->intMailbox, objNudge->intNameLen);
		if ((byDest != 0) && (objNudge->intNameLen <= objReq_a->intMailboxLen))
		{
			mTouch(byDest, objNudge->intNameLen, 1);
			memCopy(byDest, AT(u8, intNudge + sizeof(MNudge)), objNudge->intNameLen);
			objBack_a->intMailboxLen = objNudge->intNameLen;
			memCopy((u8 *)objBack_a->strFrom, (const u8 *)objState->arrId[objNudge->intFrom], ENV_ID_BYTES);

			objState->arrNudgeFirst[intEnv] = objNudge->intNext;
			if (objNudge->intNext == 0)
			{
				objState->arrNudgeLast[intEnv] = 0;
			}
			heapFree(intNudge);
			intResult = 1;
		}
		else
		{
			objBack_a->intMailboxLen = objNudge->intNameLen;
		}
	}

	return intResult;
}

/* read the next message in a mailbox that the caller can read. A message sent with keys
 * can be read only by an environment holding both; M works out which of the caller's keys
 * open it. Each environment keeps its own place in each mailbox. Data goes to the address
 * the caller gave; a passed key is added to the caller's keys and its handle returned. */
static u32 opRead(const MRequest *objReq_a, MRequest *objBack_a)
{
	u8       byName[NAME_MAX];
	MState  *objState = STATE;
	MMsg    *objMsg = 0;
	u32      intEnv = objState->intCurrent;
	u32      intResult = 0;
	u32      intNameLen = nameTake(objReq_a->intName, objReq_a->intNameLen, byName);
	u32      intBox = 0;
	u32      intCursor = 0;
	u32      intMsg = 0;
	u32      intFound = 0;
	u32      intInner = 0;
	u32      intOuter = 0;
	u32      intKey = 0;
	u8      *byDest;

	if (intNameLen == 0)
	{
		intResult = M_ERROR;
	}
	else
	{
		intBox = boxGet(byName, intNameLen, 0);
	}

	if (intBox != 0)
	{
		/* where did this environment get to in this mailbox? */
		intCursor = AT(MBox, intBox)->intFirstCursor;
		while ((intCursor != 0) && (AT(MCursor, intCursor)->intEnv != intEnv))
		{
			intCursor = AT(MCursor, intCursor)->intNext;
		}
		intMsg = AT(MBox, intBox)->intFirstMsg;
		if (intCursor != 0)
		{
			if (AT(MCursor, intCursor)->intLast != 0)
			{
				intMsg = AT(MMsg, AT(MCursor, intCursor)->intLast)->intNext;
			}
		}

		while ((intMsg != 0) && (intFound == 0))
		{
			objMsg = AT(MMsg, intMsg);
			if (objMsg->intEncoded == 0)
			{
				intFound = intMsg;
			}
			else if (chainIdentify(objMsg->intFirstChunk, &intInner, &intOuter))
			{
				intFound = intMsg;
			}
			else
			{
				intMsg = objMsg->intNext;
			}
		}
	}

	if (intFound != 0)
	{
		objMsg = AT(MMsg, intFound);
		if (objMsg->intEncoded == 0)
		{
			intInner = 0;
			intOuter = 0;
		}
		intResult = M_ERROR;

		if (intCursor == 0)
		{
			intCursor = heapAlloc(sizeof(MCursor));
			if (intCursor != 0)
			{
				AT(MCursor, intCursor)->intNext = AT(MBox, intBox)->intFirstCursor;
				AT(MCursor, intCursor)->intEnv = intEnv;
				AT(MCursor, intCursor)->intLast = 0;
				AT(MBox, intBox)->intFirstCursor = intCursor;
			}
		}

		if ((intCursor != 0) && (objMsg->intKind == KIND_DATA))
		{
			objBack_a->intLength = objMsg->intTotal;
			if (objMsg->intTotal <= objReq_a->intLength)
			{
				byDest = 0;
				if (objMsg->intTotal > 0)
				{
					byDest = mCallerPtr(objReq_a->intAddress, objMsg->intTotal);
				}
				if ((byDest != 0) || (objMsg->intTotal == 0))
				{
					mTouch(byDest, objMsg->intTotal, 1);
					if (chainDeliver(objMsg->intFirstChunk, intInner, intOuter, 0, objMsg->intTotal))
					{
						chainDeliver(objMsg->intFirstChunk, intInner, intOuter, byDest, objMsg->intTotal);
						intResult = 1;
					}
				}
			}
		}
		else if ((intCursor != 0) && (objMsg->intKind == KIND_KEY))
		{
			if (objMsg->intEncoded == 0)
			{
				intKey = objMsg->intKey;
			}
			else
			{
				/* decode the passed key straight into a key record of M's own */
				intKey = heapAlloc(sizeof(MKey));
				if (intKey != 0)
				{
					if (chainDeliver(objMsg->intFirstChunk, intInner, intOuter, AT(MKey, intKey)->byKey, KEY_BYTES))
					{
						intKey = keyAdopt(intKey);
					}
					else
					{
						heapFree(intKey);
						intKey = 0;
					}
				}
			}
			if (intKey != 0)
			{
				if (listAdd(&objState->arrKeyFirst[intEnv], &objState->arrKeyCount[intEnv], intKey))
				{
					objBack_a->intHandle = AT(MKey, intKey)->intHandle;
					objBack_a->intLength = 0;
					intResult = 1;
				}
			}
		}

		if (intResult == 1)
		{
			objBack_a->intKind = objMsg->intKind;
			memCopy((u8 *)objBack_a->strFrom, (const u8 *)objState->arrId[objMsg->intFrom], ENV_ID_BYTES);
			AT(MCursor, intCursor)->intLast = intFound;
		}
	}

	return intResult;
}

/* retrieve stored data. The caller names the data, not the keys: M works out which two of
 * the caller's keys open it, and if none do, the caller gets nothing. */
static u32 opRetrieve(const MRequest *objReq_a)
{
	MItem *objItem;
	u32    intResult = M_ERROR;
	u32    intItem = itemFind(objReq_a->intHandle);
	u32    intInner = 0;
	u32    intOuter = 0;
	u8    *byDest = 0;

	if (intItem != 0)
	{
		objItem = AT(MItem, intItem);
		if (chainIdentify(objItem->intFirstChunk, &intInner, &intOuter) && (objItem->intTotal <= objReq_a->intLength))
		{
			if (objItem->intTotal > 0)
			{
				byDest = mCallerPtr(objReq_a->intAddress, objItem->intTotal);
			}
			if ((byDest != 0) || (objItem->intTotal == 0))
			{
				mTouch(byDest, objItem->intTotal, 1);
				if (chainDeliver(objItem->intFirstChunk, intInner, intOuter, 0, objItem->intTotal))
				{
					chainDeliver(objItem->intFirstChunk, intInner, intOuter, byDest, objItem->intTotal);
					intResult = objItem->intTotal;
				}
			}
		}
	}

	return intResult;
}

/* send a message to a mailbox. The mailbox is implied: naming it is enough. With two key
 * handles the message goes through the scheme; with none it is stored as it is and any
 * environment that knows the mailbox name can read it. */
static u32 opSend(const MRequest *objReq_a)
{
	u8      byName[NAME_MAX];
	MState *objState = STATE;
	MMsg   *objMsg;
	u32     intResult = M_ERROR;
	u32     intNameLen = nameTake(objReq_a->intName, objReq_a->intNameLen, byName);
	u32     intInner = callerKey(objReq_a->intKeyA);
	u32     intOuter = callerKey(objReq_a->intKeyB);
	u32     intPlain = ((objReq_a->intKeyA == 0) && (objReq_a->intKeyB == 0));
	u32     intBox;
	u32     intMsg;
	u32     intChain = 0;
	u8     *bySource = 0;

	if (objReq_a->intLength > 0)
	{
		bySource = mCallerPtr(objReq_a->intAddress, objReq_a->intLength);
	}

	if ((intNameLen != 0) && ((bySource != 0) || (objReq_a->intLength == 0)) && (intPlain || ((intInner != 0) && (intOuter != 0))))
	{
		mTouch(bySource, objReq_a->intLength, 0);
		if (intPlain)
		{
			intInner = 0;
			intOuter = 0;
		}
		intChain = chainStore(intInner, intOuter, bySource, objReq_a->intLength);
		intBox = 0;
		intMsg = 0;
		if (intChain != 0)
		{
			intBox = boxGet(byName, intNameLen, 1);
			intMsg = heapAlloc(sizeof(MMsg));
		}
		if ((intBox != 0) && (intMsg != 0))
		{
			objMsg = AT(MMsg, intMsg);
			objMsg->intNext = 0;
			objMsg->intKind = KIND_DATA;
			objMsg->intFrom = objState->intCurrent;
			objMsg->intTotal = objReq_a->intLength;
			objMsg->intFirstChunk = intChain;
			objMsg->intEncoded = (intPlain == 0);
			objMsg->intKey = 0;
			boxAppend(intBox, intMsg);
			intResult = 0;
		}
		else
		{
			chainFree(intChain);
			heapFree(intMsg);
		}
	}

	return intResult;
}

/* store data under two of the caller's keys (they may be the same key). The bytes are
 * taken straight from the caller's memory, however many there are. Returns a handle. */
static u32 opStore(const MRequest *objReq_a)
{
	MState *objState = STATE;
	MItem  *objItem;
	u32     intResult = 0;
	u32     intInner = callerKey(objReq_a->intKeyA);
	u32     intOuter = callerKey(objReq_a->intKeyB);
	u32     intChain;
	u32     intItem;
	u8     *bySource = 0;

	if (objReq_a->intLength > 0)
	{
		bySource = mCallerPtr(objReq_a->intAddress, objReq_a->intLength);
	}

	if ((intInner != 0) && (intOuter != 0) && ((bySource != 0) || (objReq_a->intLength == 0)))
	{
		mTouch(bySource, objReq_a->intLength, 0);
		intChain = chainStore(intInner, intOuter, bySource, objReq_a->intLength);
		intItem = 0;
		if (intChain != 0)
		{
			intItem = heapAlloc(sizeof(MItem));
		}
		if (intItem != 0)
		{
			objItem = AT(MItem, intItem);
			objItem->intHandle = handleNew();
			objItem->intTotal = objReq_a->intLength;
			objItem->intFirstChunk = intChain;
			objItem->intNext = objState->intItemFirst;
			objState->intItemFirst = intItem;
			objState->intItems += 1;
			intResult = objItem->intHandle;
		}
		else
		{
			chainFree(intChain);
		}
	}

	return intResult;
}

/* no strong generator is needed: this only picks among addresses, sizes and padding */
static u32 randomInt(u32 intRange_a)
{
	return mRngNext() % intRange_a;
}

/* an address as it lies on the heap: little-endian, one or two bytes */
static u32 readAddress(const Layer *objLayer_a, const u8 *byWire_a, u32 intPos_a)
{
	u32 intResult = byWire_a[intPos_a];

	if (objLayer_a->intAddrBytes == 2)
	{
		intResult = intResult | ((u32)byWire_a[intPos_a + 1] << 8);
	}

	return intResult;
}

/* Element n of the ROM that starts intRomAt_a bytes into the key, wrapping round the key.
 * The byte layer reads bytes; the nibble layer reads each byte as two elements. */
static u32 romAt(const Layer *objLayer_a, const u8 *byKey_a, u32 intRomAt_a, u32 intIndex_a)
{
	u32 intResult;
	u8  byValue;

	if (objLayer_a->intBits == 8)
	{
		intResult = byKey_a[(intRomAt_a + intIndex_a) % KEY_BYTES];
	}
	else
	{
		byValue = byKey_a[(intRomAt_a + (intIndex_a >> 1)) % KEY_BYTES];
		if ((intIndex_a & 1u) == 0)
		{
			intResult = (u32)(byValue >> 4);
		}
		else
		{
			intResult = (u32)(byValue & 15);
		}
	}

	return intResult;
}

/* The tamperproof check: Rolling Hash 2, 64-bit, strides 1 3 5 7 13 17 19 23, reverse walk. */
static void tamperHash(const u8 *byData_a, u32 intLen_a, u8 *byOut_a)
{
	u8  byState[TAMPER_BYTES];
	int arrCount[TAMPER_BYTES];
	u32 intW = 0;
	u32 intK;
	u8  byB;
	u8  byX;

	intK = 0;
	while (intK < TAMPER_BYTES)
	{
		byState[intK] = (u8)g_arrSteps[intK];
		arrCount[intK] = 1;
		intK += 1;
	}

	while (intW < intLen_a)
	{
		byB = byData_a[intLen_a - 1u - intW];
		intK = 0;
		while (intK < TAMPER_BYTES)
		{
			byX = (u8)(((byState[intK] << 1) | (byState[intK] >> 7)) & 0xFF);
			if (intK > 0)
			{
				if (arrCount[intK] == 0)
				{
					byX = (u8)(((byX << 1) | (byX >> 7)) & 0xFF);
					byX = (u8)(byX ^ byState[intK - 1u]);
					arrCount[intK] = (int)g_arrSteps[intK];
				}
				arrCount[intK] -= 1;
			}
			byX = (u8)((byX + byB) & 0xFF);
			byState[intK] = (u8)(byX ^ (byX >> 3));
			intK += 1;
		}
		intW += 1;
	}

	intK = 0;
	while (intK < TAMPER_BYTES)
	{
		byOut_a[intK] = byState[intK];
		intK += 1;
	}
}

static void writeAddress(const Layer *objLayer_a, Writer *objWriter_a, u32 intAddress_a)
{
	writeByte(objWriter_a, intAddress_a & 255u);
	if (objLayer_a->intAddrBytes == 2)
	{
		writeByte(objWriter_a, (intAddress_a >> 8) & 255u);
	}
}

static void writeByte(Writer *objWriter_a, u32 intValue_a)
{
	if (objWriter_a->intPos < objWriter_a->intMax)
	{
		objWriter_a->byOut[objWriter_a->intPos] = (u8)intValue_a;
		objWriter_a->intPos += 1;
	}
	else
	{
		objWriter_a->blnOk = 0;
	}
}

/* a composed value (an offset or a size): the address of its low element, then of its high */
static void writeValue(const Layer *objLayer_a, const u8 *byKey_a, u32 intRomAt_a, Writer *objWriter_a, u32 intValue_a)
{
	int intLow = findAddress(objLayer_a, byKey_a, intRomAt_a, 0, intValue_a & ((1u << objLayer_a->intBits) - 1u));
	int intHigh = findAddress(objLayer_a, byKey_a, intRomAt_a, 0, intValue_a >> objLayer_a->intBits);

	if ((intLow < 0) || (intHigh < 0))
	{
		objWriter_a->blnOk = 0;
	}
	else
	{
		writeAddress(objLayer_a, objWriter_a, (u32)intLow);
		writeAddress(objLayer_a, objWriter_a, (u32)intHigh);
	}
}

void *memcpy(void *byDst_a, const void *bySrc_a, unsigned int intLen_a)
{
	memCopy((u8 *)byDst_a, (const u8 *)bySrc_a, intLen_a);

	return byDst_a;
}

void *memset(void *byDst_a, int intValue_a, unsigned int intLen_a)
{
	u8 *byDst = (u8 *)byDst_a;
	u32 intI = 0;

	while (intI < intLen_a)
	{
		byDst[intI] = (u8)intValue_a;
		intI += 1;
	}

	return byDst_a;
}

/* What the hypervisor asks of M: the keys an environment starts with. The request and the
 * answer are in M's state; a new key's bytes are in the hand-over buffer, wiped once taken. */
void mHyperService(void)
{
	MState *objState = STATE;
	u32     intEnv = objState->intHA;
	u32     intResult = M_ERROR;
	u32     intKey = 0;
	u32     intLink;

	mStart();

	if (intEnv < M_MAX_ENVS)
	{
		if (objState->intHOp == H_ENV_INIT)
		{
			objState->arrKeyFirst[intEnv] = 0;
			objState->arrKeyCount[intEnv] = 0;
			objState->arrBootFirst[intEnv] = 0;
			objState->arrBootCount[intEnv] = 0;
			objState->arrNudgeFirst[intEnv] = 0;
			objState->arrNudgeLast[intEnv] = 0;
			intResult = 0;
		}
		else if ((objState->intHOp == H_KEY_NEW) || (objState->intHOp == H_KEY_SHARE))
		{
			if (objState->intHOp == H_KEY_NEW)
			{
				intKey = keyIntern((const u8 *)M_XFER);
				memFill((u8 *)M_XFER, 0, KEY_BYTES);
			}
			else
			{
				intLink = objState->intKeyFirst;
				while (intLink != 0)
				{
					if (AT(MKey, intLink)->intHandle == objState->intHB)
					{
						intKey = intLink;
					}
					intLink = AT(MKey, intLink)->intNext;
				}
			}
			if (intKey != 0)
			{
				if (listAdd(&objState->arrKeyFirst[intEnv], &objState->arrKeyCount[intEnv], intKey)
					&& listAdd(&objState->arrBootFirst[intEnv], &objState->arrBootCount[intEnv], intKey))
				{
					intResult = AT(MKey, intKey)->intHandle;
				}
			}
		}
		else if (objState->intHOp == H_ENV_DUPLICATE)
		{
			/* the new environment gets the keys the original was started with, not ones it added since */
			if (objState->intHB < M_MAX_ENVS)
			{
				intResult = 0;
				intLink = objState->arrBootFirst[objState->intHB];
				while (intLink != 0)
				{
					intKey = AT(MKeyLink, intLink)->intKey;
					if ((listAdd(&objState->arrKeyFirst[intEnv], &objState->arrKeyCount[intEnv], intKey) == 0)
						|| (listAdd(&objState->arrBootFirst[intEnv], &objState->arrBootCount[intEnv], intKey) == 0))
					{
						intResult = M_ERROR;
					}
					intLink = AT(MKeyLink, intLink)->intNext;
				}
			}
		}
		else if (objState->intHOp == H_ENV_END)   /* <--- NEW (this branch: an environment has ended - every key it held is let go, and wiped if nobody else holds it) */
		{
			while (objState->arrKeyFirst[intEnv] != 0)
			{
				intKey = AT(MKeyLink, objState->arrKeyFirst[intEnv])->intKey;
				listRemove(&objState->arrKeyFirst[intEnv], &objState->arrKeyCount[intEnv], intKey);
				keyRelease(intKey);
			}
			while (objState->arrBootFirst[intEnv] != 0)
			{
				intKey = AT(MKeyLink, objState->arrBootFirst[intEnv])->intKey;
				listRemove(&objState->arrBootFirst[intEnv], &objState->arrBootCount[intEnv], intKey);
				keyRelease(intKey);
			}
			intResult = 0;
		}
		else if (objState->intHOp == H_ENV_CLONE)   /* <--- NEW (this branch) */
		{
			/* a full copy of an environment: every key the original holds now, and the same
			 * record of what it was started with */
			if (objState->intHB < M_MAX_ENVS)
			{
				intResult = 0;
				intLink = objState->arrKeyFirst[objState->intHB];
				while (intLink != 0)
				{
					if (listAdd(&objState->arrKeyFirst[intEnv], &objState->arrKeyCount[intEnv], AT(MKeyLink, intLink)->intKey) == 0)
					{
						intResult = M_ERROR;
					}
					intLink = AT(MKeyLink, intLink)->intNext;
				}
				intLink = objState->arrBootFirst[objState->intHB];
				while (intLink != 0)
				{
					if (listAdd(&objState->arrBootFirst[intEnv], &objState->arrBootCount[intEnv], AT(MKeyLink, intLink)->intKey) == 0)
					{
						intResult = M_ERROR;
					}
					intLink = AT(MKeyLink, intLink)->intNext;
				}
			}
		}
		else if (objState->intHOp == H_BOOT_COUNT)
		{
			intResult = objState->arrBootCount[intEnv];
		}
	}

	objState->intHResult = intResult;
}

/* One request from the environment that is running: an operation and the address of its
 * request block. M takes its own copy of the block, so the caller cannot change it under M. */
u32 mService(u32 intOp_a, u32 intRequest_a)
{
	MRequest  objReq;
	MState   *objState = STATE;
	MRequest *objBack = (MRequest *)mCallerPtr(intRequest_a, sizeof(MRequest));
	u32       intResult = M_ERROR;
	u32       intCs;

	__asm__ __volatile__("mov %%cs, %0" : "=r"(intCs));
	objState->intLastCs = intCs & 0xFFFFu;
	objState->intCalls += 1;
	mStart();

	if ((objState->intCurrent < M_MAX_ENVS) && (objBack != 0))
	{
		mTouch((u8 *)objBack, sizeof(MRequest), 1);
		memCopy((u8 *)&objReq, (const u8 *)objBack, sizeof(MRequest));

		if (intOp_a == M_KEY_ADD)
		{
			intResult = opKeyAdd(&objReq);
		}
		else if (intOp_a == M_KEY_REMOVE)
		{
			intResult = opKeyRemove(&objReq);
		}
		else if (intOp_a == M_KEY_NEXT)
		{
			intResult = opKeyNext(&objReq);
		}
		else if (intOp_a == M_STORE)
		{
			intResult = opStore(&objReq);
		}
		else if (intOp_a == M_RETRIEVE)
		{
			intResult = opRetrieve(&objReq);
		}
		else if (intOp_a == M_SEND)
		{
			intResult = opSend(&objReq);
		}
		else if (intOp_a == M_READ)
		{
			intResult = opRead(&objReq, objBack);
		}
		else if (intOp_a == M_NUDGE)
		{
			intResult = opNudge(&objReq);
		}
		else if (intOp_a == M_NUDGE_TAKE)
		{
			intResult = opNudgeTake(&objReq, objBack);
		}
		else if (intOp_a == M_KEY_PASS)
		{
			intResult = opKeyPass(&objReq);
		}
		else if (intOp_a == M_KEY_CREATE)   /* <--- NEW */
		{
			intResult = opKeyCreate(&objReq);
		}
	}

	return intResult;
}
