/* cnode - definitions shared by the hypervisor (ring 0), M (ring 1) and environments (ring 2). */

#ifndef CNODE_SHARED_H
#define CNODE_SHARED_H

typedef unsigned char      u8;
typedef unsigned short     u16;
typedef unsigned int       u32;
typedef unsigned long long u64;

/* Linear address space, the same in every page directory:
 *   0x00000000  hypervisor (identity map of low RAM)   - reachable from ring 0 segments only
 *   0x40000000  M: its code, its RAM and its heap      - inside M's segments, below the
 *                                                         environments' segments
 *   0x50000000  the environment: its code and its RAM  - inside both M's and the
 *                                                         environment's segments
 * Ring 1 and ring 2 segments have a base, so the addresses M and an environment use are
 * offsets from their segment base. */
#define M_LINEAR         0x40000000u
#define ENV_LINEAR       0x50000000u
#define ENV_TO_M         (ENV_LINEAR - M_LINEAR)     /* add to an environment address to get M's address for it */
#define N_LINEAR         0x30000000u                 /* N: its code and its RAM - below M, away from everything else */   /* <--- NEW */
#define N_SPAN           0x01000000u                 /* N's whole range of address space: 16 MiB */   /* <--- NEW */
#define N_SEG_LIMIT      (N_SPAN - 1u)               /* N's segments end where its range ends */   /* <--- NEW */
#define M_SEG_LIMIT      0xBFFFFFFFu                 /* M's segments end at linear 0xFFFFFFFF */
#define ENV_SEG_LIMIT    0xAFFFFFFFu                 /* an environment's segments end at linear 0xFFFFFFFF */

/* addresses as an environment sees them */
#define ENV_CODE         0x00400000u                 /* shared environment code image, read-only */
#define ENV_PRIV         0x40000000u                 /* this environment's own RAM */

/* addresses as N sees them */   /* <--- NEW (this block) */
#define N_CODE           0x00100000u                 /* N's code image, read-only */
#define N_PRIV           0x00400000u                 /* N's own RAM */
#define N_RAM            (1024u * 1024u)
#define N_PORT           0x80u                       /* the one hardware port on N's port list for now (the PC's diagnostic
                                                        port: writing to it does nothing) - it shows the list works */

/* addresses as M sees them */
#define M_CODE           0x00100000u                 /* M's code image, read-only */
#define M_HYPER_ENTRY    (M_CODE + 16u)              /* where the hypervisor enters M */
#define M_PRIV           0x00200000u                 /* M's fixed RAM: state, hand-over buffer, stack */
#define M_PRIV_BYTES     0x00080000u
#define M_XFER           (M_PRIV + 0x00020000u)      /* where the hypervisor puts a key it is handing to M */
#define M_HEAP           0x00400000u                 /* M's heap: every key and every mailbox lives here */
#define M_SPAN           0x10000000u                 /* M's whole range of address space */
#define M_HEAP_SPAN      (M_SPAN - M_HEAP)           /* the heap may grow this far; RAM runs out first */

#define VCPC_RAM         (65536u + (4u * 1024u * 1024u) + 4096u)   /* 64 KiB + 4 MiB + logic */

/* a vCPC as an environment (PROG_VCPC): the vCPC program's code is one read-only image shared
 * by every vCPC, CyborgOS's files are one read-only image shared by every vCPC, and the
 * vCPC's own data, heap and stack are in its own RAM. Addresses as the environment sees them. */
#define VCPC_CODE        0x00800000u                 /* the vCPC program, read-only */   /* <--- NEW */
#define ENV_SYS          0x10000000u                 /* CyborgOS's files (build/sys.img), read-only */   /* <--- NEW */
#define VCPC_DATA        (ENV_PRIV + 0x00001000u)    /* the vCPC program's own variables start here */   /* <--- NEW */
#define VCPC_ENV_RAM     (16u * 1024u * 1024u)       /* variables + the Z80's 4 MiB + its files + heap + stack */   /* <--- NEW */
#define VCPC_STACK       (512u * 1024u)              /* the top of its RAM */   /* <--- NEW */
#define ARGS_MAX         1024u                       /* <--- NEW */
#define LOGIC_RAM        (256u * 1024u)

#define KEY_BYTES        131072u                     /* a key is one 128 KiB block */
#define TAMPER_BYTES     8u                          /* the tamperproof check: Rolling Hash 2, 64-bit */
#define CHUNK_DATA       1024u                       /* M encodes a transfer this many bytes at a time */
#define CHUNK_PLAIN      (TAMPER_BYTES + CHUNK_DATA)
#define INNER_MAX        2400u                       /* largest microBRICS2 encoding of CHUNK_PLAIN bytes */
#define OUTER_MAX        5120u                       /* largest BRICS2 encoding of INNER_MAX bytes */
#define NAME_MAX         256u                        /* a mailbox name is any 1..256 bytes */
#define ENV_ID_BYTES     64u                         /* <--- CHANGED (was 24: an id carries its whole line - 1.2C.1L ... - nine levels at full size) */

/* segment selectors (index * 8 + ring) */
#define SEL_KCODE        0x08u
#define SEL_KDATA        0x10u
#define SEL_MCODE        0x19u
#define SEL_MDATA        0x21u
#define SEL_ECODE        0x2Au
#define SEL_EDATA        0x32u
#define SEL_TSS          0x38u
#define SEL_MGATE        0x42u                       /* call gate: ring 2 -> M in ring 1 */
#define SEL_NCODE        0x4Bu                       /* ring 3: N */   /* <--- NEW */
#define SEL_NDATA        0x53u                       /* <--- NEW */

/* What an environment can ask of M. It is asked the way a device is asked for a DMA
 * transfer: the environment fills in a request block in its own memory - which memory,
 * which mailbox, which keys - and calls the gate with the operation in eax and the address
 * of the block in ebx. M moves the bytes itself and writes any answers back into the block.
 * The result comes back in eax. M has one scheme and only M knows it: tamperproof, then
 * microBRICS2, then BRICS2. */
#define M_KEY_ADD        1u   /* intAddress = a 128 KiB key                      -> key handle, 0 on failure */
#define M_KEY_REMOVE     2u   /* intHandle = key handle                          -> 0, or M_ERROR */
#define M_KEY_NEXT       3u   /* intHandle = key handle, 0 for the first         -> the caller's next key handle, 0 at the end */
#define M_STORE          4u   /* intAddress, intLength, intKeyA, intKeyB         -> data handle, 0 on failure */
#define M_RETRIEVE       5u   /* intHandle = data handle, intAddress, intLength = room
                                                                                 -> length delivered, or M_ERROR */
#define M_SEND           6u   /* intName, intNameLen, intAddress, intLength, and intKeyA + intKeyB or both 0
                                                                                 -> 0, or M_ERROR */
#define M_READ           7u   /* intName, intNameLen, intAddress, intLength = room
                                 -> 1 and intKind, intLength (data) or intHandle (key), strFrom; 0 if nothing; M_ERROR */
#define M_NUDGE          8u   /* intName, intNameLen = environment id; intMailbox, intMailboxLen = the mailbox it has mail in
                                                                                 -> 0, or M_ERROR */
#define M_NUDGE_TAKE     9u   /* intMailbox, intMailboxLen = room                -> 1 and intMailboxLen, strFrom; 0 if none; M_ERROR */
#define M_KEY_PASS       10u  /* intName, intNameLen, intHandle = the key to pass, and intKeyA + intKeyB or both 0
                                                                                 -> 0, or M_ERROR */
#define M_KEY_CREATE     11u  /* intLength = the size of key wanted, in bytes: M makes the key itself
                                 -> key handle (the caller holds it), 0 on failure. The only size M's
                                 scheme can use for now is KEY_BYTES; any other is answered 0 */   /* <--- NEW */
#define M_ERROR          0xFFFFFFFFu

#define KIND_DATA        1u
#define KIND_KEY         2u

typedef struct
{
	u32  intName;         /* a mailbox name, or the id of the environment to nudge */
	u32  intNameLen;
	u32  intAddress;      /* the caller's memory to transfer from or to */
	u32  intLength;       /* how much, or how much room; on a read M writes the true length here */
	u32  intKeyA;         /* key handle for the inner layer (microBRICS2) */
	u32  intKeyB;         /* key handle for the outer layer (BRICS2); may be the same key */
	u32  intHandle;       /* a key handle or a data handle, in or out */
	u32  intKind;         /* out: what a read delivered, KIND_DATA or KIND_KEY */
	u32  intMailbox;      /* nudge: the mailbox name being announced, or where to receive one */
	u32  intMailboxLen;
	char strFrom[ENV_ID_BYTES];   /* out: who sent it */
}
MRequest;

/* What an environment can ask of the hypervisor: int 0x80, number in eax, arguments in
 * ebx ecx edx, result in eax. */
#define SYS_EXIT         1u
#define SYS_LOG          2u
#define SYS_LOGNUM       3u
#define SYS_CHECK        4u
#define SYS_YIELD        5u
#define SYS_DUPLICATE    6u   /* where to put the new id (24 bytes), argument -> 0: another of me, a
                                 slightly different id, the keys I was started with */
#define SYS_CREATE       7u   /* where to put the new id (24 bytes), argument -> 0: a new one of my type,
                                 a new id, new keys */
#define SYS_TEST_FLIP    8u   /* harness only: data handle, byte index -> stored length; flips that stored byte */
/* the console, the clock and the full copy: what a vCPC needs (PROG_VCPC only; refused to the rest) */   /* <--- NEW */
#define SYS_CON_WRITE    9u   /* text, length (4096 at most) -> 0: bytes for the serial console; dropped unless it has the console */   /* <--- NEW */
#define SYS_CON_READ     10u  /* room, length -> how many typed bytes were put there; 0 unless it has the console */   /* <--- NEW */
#define SYS_SCREEN       11u  /* cells, columns + rows * 256, cursor x + y * 256 -> 1 drawn (it has the console), 0 not */   /* <--- NEW */
#define SYS_TIME         12u  /* where to put 8 bytes -> 0: microseconds since boot; ecx != 0: where to put the 4 bytes of the
                                 clock's seconds since 1970 when the machine booted (0 if it has no clock) */   /* <--- NEW */
#define SYS_CON_STATE    13u  /* -> bit 0: it has the console; the rest: counts every change of who has it */   /* <--- NEW */
#define SYS_CLONE        14u  /* where to put the new id (24 bytes) -> 0 in the original, 1 in the copy: a full copy of me -
                                 memory, where I am, all my keys - with a slightly different id */   /* <--- NEW */
#define SYS_LIKE         15u  /* where to put the new id (24 bytes), its command line (ARGS_MAX bytes; 0: the same as mine)
                                 -> 0: a new one of my kind - a new id, a fresh start, no keys yet */   /* <--- NEW */
#define SYS_CON_NEXT     16u  /* -> 0: the console goes to the next vCPC */   /* <--- NEW */
#define SYS_SLEEP        17u  /* milliseconds -> 0: nothing to do for that long; it runs again when they have gone,
                                 or sooner if it has the console and a key is typed */   /* <--- NEW */
/* the network, for a vCPC that has been given it (refused to one that has not). Every call goes
 * to the hypervisor, which carries the bytes to N and back; N sees a connection number, never who. */   /* <--- NEW (this block) */
#define SYS_NET_OPEN     18u  /* -> a connection number, or SYS_ERROR: no grant, no N, none free */
#define SYS_NET_SEND     19u  /* connection, bytes, length -> how many were taken (0: no room yet), or SYS_ERROR */
#define SYS_NET_RECV     20u  /* connection, room, length -> how many were put there (0: none yet), or SYS_ERROR */
#define SYS_NET_CLOSE    21u  /* connection -> 0, or SYS_ERROR */
/* what N asks (only N, in ring 3, is served these) */
#define SYS_N_TAKE       22u  /* where to put an NEvent, room for its bytes, length of the room -> 1 an event, 0 none */
#define SYS_N_GIVE       23u  /* connection, bytes, length -> how many were taken for the vCPC at the other end, or SYS_ERROR */
#define SYS_N_PORT       24u  /* -> the hardware port on N's list (the hypervisor decides it; N cannot change it) */
/* the node itself, for the control vCPC (0) only: every other environment is refused (SYS_ERROR) */   /* <--- NEW (this block) */
#define SYS_NODE         25u  /* what to do (NODE_...), a NodeAsk -> NODE_OK or why not */
#define NODE_LIST        1u   /* intIndex: a place in the table -> strNew, intKind, intNet, intConsole, intRam; NODE_NONE: empty; NODE_END: past the end */
#define NODE_NEW         2u   /* strArgs: its command line (empty: the usual one) -> strNew: a new client from nothing, the next whole number */
#define NODE_DUP         3u   /* strId -> strNew: a duplicate of that one - a full copy, every key (id.nC) */
#define NODE_LIKE        4u   /* strId -> strNew: a like version of that one - a fresh start, no keys (id.nL) */
#define NODE_KILL        5u   /* strId: that one is ended */
#define NODE_NET         6u   /* strId, intOn: that one is given the network, or it is taken back */
#define NODE_GO          7u   /* strId: the console goes to that one */
#define NODE_OK          0u
#define NODE_NONE        1u   /* no environment has that id */
#define NODE_FULL        2u   /* no room for another */
#define NODE_NO          3u   /* not for the control vCPC */
#define NODE_END         5u   /* NODE_LIST: past the end of the table */
#define NODE_DEEP        4u   /* the id would be too long, or that one has made 65535 already */
#define KIND_CONTROL     0u
#define KIND_CLIENT      1u
#define KIND_NETWORK     2u

typedef struct
{
	u32  intIndex;
	u32  intOn;
	u32  intKind;
	u32  intNet;
	u32  intConsole;
	u32  intRam;
	char strId[ENV_ID_BYTES];
	char strNew[ENV_ID_BYTES];
	char strArgs[ARGS_MAX];
}
NodeAsk;

#define SYS_ERROR        0xFFFFFFFFu

#define N_OPENED         1u   /* an NEvent's kinds: a connection opened, bytes for it, it closed */   /* <--- NEW */
#define N_BYTES          2u   /* <--- NEW */
#define N_CLOSED         3u   /* <--- NEW */
#define NET_BUFFER       4096u                       /* bytes waiting each way on a connection, at most */   /* <--- NEW */

typedef struct   /* <--- NEW (what N is told: which connection, what happened, how many bytes came with it) */
{
	u32 intConnection;
	u32 intKind;
	u32 intLength;
}
NEvent;

/* what the hypervisor asks of M (it enters M at M_HYPER_ENTRY; the request is in MState) */
#define H_ENV_INIT       1u   /* a = environment                       -> 0 */
#define H_KEY_NEW        2u   /* a = environment, key bytes at M_XFER  -> key handle; a key it starts with */
#define H_KEY_SHARE      3u   /* a = environment, b = key handle       -> 0; an existing key it starts with */
#define H_ENV_DUPLICATE  4u   /* a = new environment, b = original     -> 0; given the keys the original started with */
#define H_BOOT_COUNT     5u   /* a = environment                       -> how many keys it started with */
#define H_ENV_END        7u   /* a = environment                       -> 0; it has ended: every key it held is let go */   /* <--- NEW */
#define H_ENV_CLONE      6u   /* a = new environment, b = original     -> 0; given every key the original holds now,
                                 and the original's record of what it started with */   /* <--- NEW */

/* programs in the environment image; an environment's type is its program */
#define PROG_GUEST           1u
#define PROG_OUTSIDER        2u
#define PROG_LATE            3u
#define PROG_PROBE_READ      4u
#define PROG_PROBE_WRITE     5u
#define PROG_PROBE_PRIV      6u
#define PROG_PROBE_PAST_END  7u
#define PROG_PROBE_CODE      8u
#define PROG_PROBE_IO        9u
#define PROG_PROBE_SEG       10u
#define PROG_PROBE_JUMP      11u
#define PROG_PROBE_MPTR      12u
#define PROG_VCPC            13u   /* a vCPC: its code is the vCPC image, not the environment image */   /* <--- NEW */
#define PROG_NET             14u   /* N: not an environment - ring 3, its own image, no keys, no M */   /* <--- NEW */

/* a guest's boot argument says which part it plays */
#define ROLE_FIRST       0u
#define ROLE_DUPLICATE   1u
#define ROLE_NEW         2u

#define MARKER_OFFSET    0x10000u
#define MARKER_FIRST     0xC0DE0002u
#define MARKER_SECOND    0xC0DE0022u

#define M_MAGIC          0x4D2E4D2Eu
#define M_MAX_ENVS       64u

/* written by the hypervisor at the start of an environment's RAM before it first runs.
 * There are no keys here: an environment never holds its keys, M does. */
typedef struct
{
	u32  intProgram;
	u32  intArg;
	u32  intPrivateBytes;
	u32  intSpare;
	char strId[ENV_ID_BYTES];
	u32  intSysBytes;             /* a vCPC: how long the image at ENV_SYS is */   /* <--- NEW */
	u32  intBootSeconds;          /* a vCPC: the clock's seconds since 1970 at boot, 0 if none */   /* <--- NEW */
	char strArgs[ARGS_MAX];       /* a vCPC: its command line */   /* <--- NEW */
}
BootBlock;

/* M's fixed state, at the start of M's fixed RAM. Ring 2 cannot address it. Everything that
 * grows - keys, key lists, stored data, mailboxes, messages, nudges - is on the heap, and
 * the numbers here that refer to it are heap offsets (0 = none). */
typedef struct
{
	u32  intMagic;
	u32  intCurrent;      /* which environment is running; set by the hypervisor */
	u32  intSeed;
	u32  intLastCs;
	u32  intCalls;
	u32  intHeapLimit;    /* how far the heap may grow right now; set by the hypervisor from free RAM */
	u32  intHeapUsed;
	u32  intFreeFirst;
	u32  intKeyFirst;
	u32  intItemFirst;
	u32  intBoxFirst;
	u32  intKeys;
	u32  intItems;
	u32  intBoxes;
	u32  intMessages;
	u32  intSpare;
	u64  intRng;
	u32  intHOp;          /* the hypervisor's request to M */
	u32  intHA;
	u32  intHB;
	u32  intHResult;
	u32  arrKeyFirst[M_MAX_ENVS];
	u32  arrKeyCount[M_MAX_ENVS];
	u32  arrBootFirst[M_MAX_ENVS];
	u32  arrBootCount[M_MAX_ENVS];
	u32  arrNudgeFirst[M_MAX_ENVS];
	u32  arrNudgeLast[M_MAX_ENVS];
	char arrId[M_MAX_ENVS][ENV_ID_BYTES];
}
MState;

/* records on M's heap */
typedef struct
{
	u32 intNext;          /* next key of all keys */
	u32 intHandle;        /* how environments name this key; a random number, never 0 */
	u32 intRefs;          /* how many lists hold it; freed and wiped at 0 */
	u8  byKey[KEY_BYTES];
}
MKey;

typedef struct
{
	u32 intNext;
	u32 intKey;
}
MKeyLink;

typedef struct
{
	u32 intNext;
	u32 intLen;           /* stored bytes that follow */
}
MChunk;

typedef struct
{
	u32 intNext;
	u32 intHandle;
	u32 intTotal;         /* length of the data */
	u32 intFirstChunk;
}
MItem;

typedef struct
{
	u32 intNext;
	u32 intFirstMsg;
	u32 intLastMsg;
	u32 intCount;
	u32 intFirstCursor;
	u32 intNameLen;       /* the name follows */
}
MBox;

typedef struct
{
	u32 intNext;
	u32 intKind;          /* KIND_DATA or KIND_KEY */
	u32 intFrom;          /* which environment sent it */
	u32 intTotal;
	u32 intFirstChunk;    /* the content, as stored chunks; 0 for a key passed without keys */
	u32 intEncoded;       /* 1 = under the scheme, 0 = sent without keys */
	u32 intKey;           /* a key passed without keys: the key itself */
}
MMsg;

typedef struct
{
	u32 intNext;
	u32 intEnv;
	u32 intLast;          /* the last message this environment was given from this mailbox, 0 = none yet */
}
MCursor;

typedef struct
{
	u32 intNext;
	u32 intFrom;
	u32 intNameLen;       /* the mailbox name follows */
}
MNudge;

#endif
