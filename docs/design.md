# Cyborg Node - design

What the code in `src/` does today, part by part. Nothing here is planned work; the plan is
`plan.md`, what is left is in `choices.md` under "Not done", and what the checks check is
`checks.md`.

## Two ways to boot

By its command line:

- **nothing on the command line**: the test harness. It runs its 83 checks and stops.
- **`vcpc`**: vCPC mode. It starts the control vCPC - CyborgOS in a vCPC, the node's own
  front end - and N in ring 3, with no clients, and runs until the control vCPC is ended.
  Clients are made from the control vCPC. See "vCPC mode" below.

In the harness three rings are used; in vCPC mode all four.

## The layers

| ring | what | source |
| --- | --- | --- |
| 0 | **1.** the hypervisor | `src/kernel.c`, `src/boot.asm` |
| 1 | **M.** the keys and the secured mailboxes | `src/m.c` |
| 2 | **environments** (2., 2-2., ...): the harness's test programs | `src/user.c` |
| 2 | **environments**: a vCPC running CyborgOS (vCPC mode) | `src/vcpc/` |
| 3 | **N.** the network (vCPC mode) | `src/n.c` |

In `docs/plan.md`'s names: H is ring 0, M ring 1, E ring 2, N ring 3.

## M.

M is two things: the keys, and the secured mailboxes. All the RAM the machine has left over
is M's heap, and those are what fills it. The heap has no fixed size: the hypervisor hands
it a page the moment M first touches one, until the RAM runs out.

An environment asks M the way a program asks a device for a DMA transfer. It fills in a
request block in its own memory - which of its memory, which mailbox, which keys - and calls
the gate with the operation and the address of the block. M moves the bytes itself, straight
out of or into the environment's memory, however many there are, and writes any answers
back into the block. The transfer is finished when the call returns.

There is **one scheme, and only M knows it**: the tamperproof check, then microBRICS2, then
BRICS2. An environment never sees it and never holds a key; it names keys by handle.

### What an environment can ask of M

| ask | the environment gives | it gets back |
| --- | --- | --- |
| **add a key** | 128 KiB of its own memory | a key handle |
| **create a key** | the size wanted | a key handle: M makes the key itself, the asker holds it and never has its bytes |
| **remove a key** | a key handle | done, or refused |
| **store data** | memory and length, and handles to 2 keys (the same or different) | a data handle |
| **retrieve data** | a data handle and where to put it; no keys named | the data, at that address |
| **send a message** | a mailbox name, memory and length, and handles to 2 keys or none | done, or refused |
| **read a message** | a mailbox name and where to put it | the next message it can read, and who sent it |
| **nudge** | another environment's id and a mailbox name | done, or refused |
| **take a nudge** | room for a mailbox name | "you have a message in this mailbox", and from whom |
| **pass a key** | a mailbox name, the handle of the key to pass, and handles to 2 keys or none | done, or refused |
| next key | a key handle, or 0 | the next of its own key handles |

How each behaves:

- **Created keys.** For now M fills a created key from an ordinary generator started from
  the uptime count (the processor's cycle counter) at the moment of the ask, and nothing
  else: plain random, not balanced. The only size served is 128 KiB, the one size M's scheme
  uses; any other is refused. `docs/TODO.md` has what is to change.
- **Keys.** A key is one 128 KiB block. A handle is a random number, not where the key is
  kept. The same key always has the same handle. A handle is no use to an environment that
  does not hold the key. A key is wiped and freed when nobody holds it any more.
- **Store.** The data is cut into chunks; each chunk gets the tamperproof check (Rolling
  Hash 2, 64-bit), is encoded with microBRICS2 under the first key, then BRICS2 under the
  second.
- **Retrieve.** M is told only which data. It tries the keys it holds for the caller, every
  one as the outer key with every one as the inner key, until the tamperproof check
  verifies. If none do, the caller gets nothing. A decode never refuses; whether something
  is the caller's is decided by the check, afterwards. Nothing is written unless all of it
  opens.
- **Mailboxes are implied.** A mailbox exists as soon as it is named. Its name is any 1 to
  256 bytes: a GUID without dashes, or anything.
- **Send.** With two key handles the message goes through the scheme. With none it is stored
  as it is, and any environment that knows the mailbox name can read it.
- **Read.** Each environment keeps its own place in each mailbox. A read gives the next
  message after that place which the caller can read: one sent without keys, or one sent
  with two keys the caller holds. Messages it cannot open are passed over. Messages stay in
  the mailbox for other readers.
- **Nudge.** The only nudge is "you have a message in this mailbox". It waits in M until the
  environment named takes it.
- **Pass a key.** The reader receives a handle and the key is added to its keys; the key's
  bytes never enter any environment. Passed with two key handles, the key itself goes
  through the scheme and only a reader holding those two keys receives it. Passed with none,
  any reader of that mailbox does.

"Next key" is one ask beyond your list. An environment needs it to learn the handles of the
keys it was started with.

## 1. the hypervisor

- Builds its own GDT, task segment and interrupt table, and turns paging on.
- Keeps one pool of free pages. An environment's RAM comes out of it when the environment is
  made. Everything else goes to M's heap as M uses it.
- Starts an environment: a page directory of its own, RAM of its own, a start in ring 2. The
  keys it is started with are handed to M, never to the environment, and the hypervisor
  keeps no copy.
- Switches between environments, telling M which one is running.
- Stops any environment that faults, records the fault, and carries on. A fault that M takes
  while serving an environment is charged to that environment.
- It is not involved when an environment talks to M.

### What an environment can ask of the hypervisor

| ask | what happens |
| --- | --- |
| **duplicate me** | another of the same type, with a slightly different id (2 gives 2-2, then 2-3), started with the same keys the original was started with - not keys it added afterwards |
| **create a new one of my type** | another of the same type, with a new id (the next number) and new keys, as many as the original was started with |
| log, report a check, yield, exit | for the harness and for taking turns |

## Environments

- **2.** is started by 1 with two keys, sized like a vCPC: 64 KiB + 4 MiB + 4 KiB =
  4,263,936 bytes, mapped exactly; the next byte faults.
- A duplicate or a new one is the same size and starts fresh, at the beginning of the same
  program, in RAM of its own.
- An environment holds no keys and cannot see M, the heap, the hypervisor or any other
  environment.

## vCPC mode: the control vCPC and its clients

Started with `vcpc` on the command line, cnode runs the vCPC program in ring 2 as an
environment, and the vCPC runs CyborgOS: the same KERNEL.CYB, .CYB and .COM files a CPC, a
Next or a vCPC on a PC runs. Nothing in CyborgOS's files is changed for it.

It boots to one vCPC, the **control vCPC**, id `0`. It is an ordinary CyborgOS with its
slots and every command, and it is the hypervisor's front end: the node's own asks are
served to it and to no other. There are no clients until it makes one. Everything is in
RAM.

- **The vCPC program** is `src/vcpc/` - the vCPC's own source (the Z80, the 4 MiB of banks,
  the discs, the consoles, the services) with a Cyborg Node part beside its Windows, Unix and
  AmigaOS parts, and a small C library of its own under it (`src/vcpc/cnode/`). It is built
  into `build/vcpc.bin` and carried inside `build/kernel.elf`.
- **One copy of the code.** The vCPC program's code is mapped read-only into every vCPC.
  Each vCPC's variables, heap and stack are in its own 16 MiB of RAM.
- **One set of files for all.** CyborgOS's files come from `build/sys.img`, which the loader
  hands over as a module (`tools/mksys.js` packs it from a CYBORGOS folder, with cnode's own
  NODE command added). The hypervisor maps it read-only into every vCPC, the control vCPC
  and the clients alike; a vCPC uses the files where they are and never copies them. They
  are its device SYS (drive Z:), read only.
- **A vCPC's own files** (device DATA, drive A:) are kept in its own RAM. They last as long
  as the vCPC does: they are not kept through a power-off yet.
- **The control vCPC's command line** is what follows `vcpc`. With nothing after it, it is
  `--sys /sys --sys /sys/C --data /data --tty`: 10 slots, the console as its screen and
  keyboard. A client made with NODE NEW has the same. With `--script "cmd;cmd"` a vCPC
  types the commands, prints the screens and ends, which is how the checks drive it.
- **The node ends when the control vCPC ends** (Control + T then Q in it). If the control
  vCPC is stopped for a fault, the hypervisor starts it again, fresh; the clients carry on.

### NODE: the hypervisor's commands

`NODE` is a CyborgOS command (`src/cyb/NODE.bas`, NTC BASIC), on Z: in every vCPC.

| command | what it does |
| --- | --- |
| `NODE` or `NODE LIST` | the environments: id, kind (control, client, network), network, which has the console |
| `NODE NEW` | a new client from nothing: the next whole number |
| `NODE DUP id` | a duplicate of that one |
| `NODE LIKE id` | a like version of that one |
| `NODE GO id` | the console to that one; Esc twice comes back to the control vCPC |
| `NODE KILL id` | that one is ended |
| `NODE NET id ON` or `OFF` | that one is given the network, or it is taken back |

- **In the control vCPC** they do what they say.
- **In a client** every one of them is refused: NODE prints
  `NODE: refused - this is vCPC 1, and only the control vCPC (0) may ask` and ends as any
  command does. The client is not stopped and nothing else is affected.
- **The control vCPC itself** cannot be duplicated, ended, given the network or have a like
  version made of it: those are answered `NODE: not for the control vCPC`.
- **How it reaches the hypervisor.** NODE sends its line to the vCPC a character at a time
  through Z80 port #CE and reads the answer back from the same port. The vCPC program turns
  the line into the hypervisor's asks and the results into text. The hypervisor decides by
  who is asking, so the same file behaves differently in the control vCPC and in a client.
- None of the asks can read another environment's memory or its keys.

### Ids

- The first client is `1`. A client made from nothing gets the next whole number.
- A duplicate or a like version carries its parent's id, a dot, which child of that parent
  it is, and a letter: **C** for a duplicate, **L** for a like version. The first two
  children of 1 are `1.1L` and `1.2C` if a like version came first; a duplicate of `1.2C` is
  `1.2C.1C`. The letter is kept at every level, so an id says, all the way down, whose keys
  an environment may hold: a duplicate has its parent's, a like version has none.
- One count for each parent, shared by both kinds. A number that has been used is never
  given out again while the machine is up: if `1.3C` is ended, the next child of 1 is
  `1.4C`; if `2` is ended, the next new client is `3`.
- An id is 63 characters at most, which is nine levels at full size (65535 children each).
  A duplicate or like version that would go past either is refused.
- `0` is the control vCPC and `N` is the network. The harness's environments keep their own
  ids (2, 2-2, ...).

### Duplicate and like version

- **Duplicate** is a real full copy: RAM of its own with the same contents (its Z80 memory,
  its slots and the programs running in them, its own files), the same place in the
  program, every key the original holds at that moment, and the network if the original has
  it. It is the same in every way but its id.
- **Like version** is a new one of the same kind: a fresh start with the same command
  line, none of the first one's files, no keys and no network.
- **Asked for two ways.** From the control vCPC, with `NODE DUP id` or `NODE LIKE id`: the
  hypervisor copies the client as it stands between its turns; the client need not know.
  Or by a client for itself, with Control + T then D or N. Either way the id follows the
  same rule.
- **How a copy knows.** A duplicate is the same as its original down to the last byte but
  the id the hypervisor gives it, so every vCPC looks at its own id when it runs. One that
  finds it changed is the copy: it puts a line on its console saying so and draws its
  screen again.

### The console

The hypervisor owns the hardware; a vCPC asks it.

- **Screen**: the vCPC hands over its text page and the hypervisor draws it on the PC's
  80 x 25 text screen and places the cursor. The same page also goes out of the serial port
  (COM1) with terminal codes, so a serial terminal works as the console too.
- **Keys**: the PC keyboard (a US layout: letters, digits, punctuation, Shift, Control, Caps
  Lock, Enter, Backspace, Tab, Esc, the arrows, Delete) and anything typed on the serial
  line. The hypervisor looks for keys itself; no keyboard interrupt is used.
- **One vCPC has the console** at a time. Only it is drawn and only it is given keys. It
  starts at the control vCPC; `NODE GO id` passes it to a client; when the vCPC that has it
  ends, the control vCPC gets it.
- **Esc twice** brings the console back to the control vCPC from anywhere. The hypervisor
  catches it, so a client cannot keep the console. A single Esc is held back a quarter of a
  second to see whether a second follows, then goes to the vCPC as usual; a terminal's
  arrow keys, which begin with Esc, are untouched.
- **F12** (Control + ] on the serial line) passes the console to the next vCPC in turn.
  **F11** (Control + \ on the serial line) gives the network to the client that has the
  console, or takes it back; it does nothing at the control vCPC.
- **Inside a vCPC**, as on any vCPC: Control + T then 1-9 or 0 brings a slot to the front,
  T shows TOP, Q ends this vCPC. Added for Cyborg Node, in a client: Control + T then **D**
  duplicates it, **N** starts a like version of it, **V** passes the console on.

### Time

- **The timer** ticks 100 times a second. A vCPC runs with interrupts on and cannot turn
  them off, so the tick ends its turn and the next vCPC runs: one that never gives up its
  turn does not hold the machine. If the tick comes while M is serving the vCPC, M finishes
  first and the next tick ends the turn.
- **Sleeping**: a vCPC with nothing to do says for how long. It is passed over until then,
  or until a key is typed for it. When every vCPC is asleep the processor is halted until
  the next tick.
- **The clock** a vCPC sees is microseconds since boot, from the processor's cycle counter
  measured against the PC's timer chip at boot, and the PC's own clock as it stood at boot.

### N: the network, ring 3

N is the part that faces the outside, so it is outermost: the least privileged ring, and the
one ring the page tables shut out as well as the segments do.

**This N is a first cut. It has no card and no network stack.** It answers every connection
itself - what it is sent comes back in reverse order. That is enough to have the ring, the
walls, the path and the opt-in in place and checked; the card driver and the stack go in
behind the same calls.

- **Its own task.** N is started in vCPC mode, in ring 3, with a page directory, 1 MiB of RAM
  and a read-only code image of its own (`build/n.bin`). It is not an environment: it has no
  keys, M is never told about it, and M's gate is closed to ring 3.
- **Two walls.** N's segments start at N's own memory and end 16 MiB on, so no address N
  forms reaches anything else. And N's code and RAM are the only pages in the machine marked
  for ring 3, so the page tables refuse it everything else as well. Either wall alone stops
  it: Bochs shows the segment wall (fault 13), and QEMU, which does not check segment
  limits, shows the page table wall (fault 14 at the address it tried).
- **The path.** A vCPC never calls N. It asks the hypervisor: open a connection, send bytes,
  receive bytes, close. The hypervisor keeps the bytes waiting each way (4096 at most) and N
  collects and answers them as its turn comes. N is told a connection number and what
  happened - opened, bytes, closed - and never which vCPC it is for.
- **Opt-in.** A client has no network until it is given it, and without it every network
  call is refused. It is given from the control vCPC (`NODE NET id ON`) or by the person at
  the console (F11). A duplicate has it if the original has; a like version has not. The
  control vCPC never has it.
- **A connection is its opener's alone.** Its number is no use to another vCPC, a duplicate
  of the opener included.
- **N's port list.** The task segment carries a permission bit for every hardware port, all
  refused. While N runs - and only then - the ports on N's list are allowed. The list is one
  port for now, the PC's diagnostic port (0x80: writing to it does nothing), to show the
  list works both ways: N can write that port and is stopped at any other.
- **What N may ask of the hypervisor**: the next event, bytes to give back on a connection,
  which port is on its list, sleep, yield, exit. Every other call is refused to it.
- **If N is stopped** for breaking a rule, the vCPCs carry on and their network calls are
  refused from then on.
- **Not wired to CyborgOS yet.** The vCPC's socket calls, which CyborgOS's own network
  commands use, still fail cleanly; only the vCPC's script command `!e` talks to N.

### What a vCPC can ask of the hypervisor

Only a vCPC is served these; the harness's test environments are refused.

| ask | what happens |
| --- | --- |
| **write to the console** | bytes for the serial console; dropped unless it has the console |
| **read keys** | the typed bytes that are waiting; none unless it has the console |
| **draw the screen** | its text page and cursor position; drawn only if it has the console |
| **the time** | microseconds since boot |
| **who has the console** | whether it has it, and a count that changes when it moves |
| **pass the console on** | the next vCPC gets it |
| **sleep** | nothing to do for so many milliseconds |
| **duplicate me** | a client only; answers 0 in the original and 1 in the copy |
| **a like version of me** | a client only; with a command line of its own if one is given |
| **open, send, receive, close** | a connection to N - only if it has been given the network |
| **the node's asks** | the control vCPC only: list, new, duplicate, like version, end, network, console |
| yield, exit | as for any environment |

What it asks of M is unchanged. The vCPC program has the two asks the checks use (how many
keys M holds for it; give M a new key; have M make one); CyborgOS itself does not talk to M yet. A vCPC
starts with no keys.

### Ending, and what is used again

- When an environment ends - it exits, it is stopped for a fault, or the control vCPC ends
  it - its connections are closed, M lets go of every key it held (a key nobody else holds
  is wiped), and its 16 MiB, its page tables and its place in the table are used by the
  next one made. Its id is not.
- 64 environments can exist at once, the control vCPC and N among them. How many fit also
  depends on the RAM: about six clients in 128 MiB.
- (The harness does none of this: it looks at what ended environments left behind.)

## How the walls are made

- **Segments.** Ring 1 and ring 2 segments have a base above the hypervisor's memory, so no
  address formed in ring 1 or 2 can reach the hypervisor. The ring 2 base is above all of M
  as well. Paging cannot do this job: to the page tables, rings 0, 1 and 2 are the same.
- **Paging.** Each environment's page directory holds only its own RAM, the shared code
  (read-only), and M. No other environment's RAM is in it.

| what | linear address | seen by M at | seen by an environment at |
| --- | --- | --- | --- |
| hypervisor | 0x00000000 | not reachable | not reachable |
| N code / N RAM (seen by N at 0x00100000 / 0x00400000) | 0x30100000 / 0x30400000 | not reachable | not reachable |
| M code / M fixed RAM | 0x40100000 / 0x40200000 | 0x00100000 / 0x00200000 | not reachable |
| M's heap | 0x40400000 upward | 0x00400000 upward | not reachable |
| environment code (the harness's programs) | 0x50400000 | 0x10400000 | 0x00400000 |
| the vCPC program (a vCPC only) | 0x50800000 | 0x10800000 | 0x00800000 |
| CyborgOS's files (a vCPC only) | 0x60000000 | 0x20000000 | 0x10000000 |
| environment RAM | 0x90000000 | 0x50000000 | 0x40000000 |
