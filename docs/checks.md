# Cyborg Node - what the checks check

The harness's checks run inside the image at boot (`./run.sh`). The vCPC checks are
`tools/vcpctest.sh`. The tools are described in `tools/README.md`.

## What the harness checks (83 checks per boot)

Each line names who made the check: `1.` is the hypervisor looking from outside, the rest are
environments reporting from inside.

- **1.** paging and write-protect on; M placed with no heap RAM yet; keys handed to M and the
  hand-over buffer wiped; the heap takes RAM from the pool as it fills.
- **2.** RAM is exactly the vCPC size. Started with two keys, named by handle. Adds a key of
  its own (the same key again gives the same handle). Stores 30 bytes, 5000 bytes, and one
  piece under the same key twice; retrieves all three naming only the data. Too little room
  is refused with nothing written. One handle, or a made-up handle, is refused. Removes its
  key: the data no longer comes back and the handle is dead; adds it back and the data comes
  back. Has M make two keys: two handles, two different keys, both its own, data stored
  under them comes back, a size M cannot use is refused; removes them. Asks for a duplicate (told: 2-2) and a new one (told: 4). Sends three messages to a
  GUID-named mailbox, two with keys and one without; one handle is refused. Sends to
  mailboxes named in plain words. Passes two keys, one in the clear and one under two keys.
  Nudges 2-2, 3 and 4; nudging nobody is refused. Is nudged by 2-2 and reads its reply.
- **2-2.** has the two keys 2 was started with and not the ones 2 added. Takes both nudges.
  Reads the three messages in order, then nothing. Retrieves what 2 stored under shared
  keys, 5000 bytes included; cannot retrieve what 2 stored under a later key. Receives two
  keys as handles; data under them now comes back. Replies and nudges 2.
- **4.** own id, same size, fresh RAM, two keys of its own. Reads 2's note; cannot retrieve
  2's data; its own keys work.
- **3.** (one key of its own) reads the message sent without keys and neither sent with
  keys. What only a vCPC may ask of the hypervisor is refused to it. A key passed under two keys does not come to it. Knowing the handle of 2's data, or
  of one of 2's keys, gets it nothing: it cannot retrieve, store, send, pass or remove with
  them. A request block or a transfer at an address that would wrap into M is refused.
- **1.** afterwards: all ran to completion in ring 2, M in ring 1; each has its own page
  directory and RAM; M's record of starting keys is right for 2, 2-2 and 4; no environment's
  RAM holds any part of a key the hypervisor handed over; on the heap, what went under keys
  is not readable and what was sent without keys is; M holds each key exactly once.
- **5. to 16.** each breaks one rule and must be stopped with the expected fault in the
  expected ring: reading another environment's RAM; writing hypervisor memory; reading M's
  RAM; reading M's heap; writing M's heap; a privileged instruction; touching the byte past
  its own RAM; writing the shared code; reading a hardware port; loading M's data segment;
  entering M's code without the gate; handing M an address with nothing behind it.
- **17.** started last with the keys 2 was started with: M still serves. Then the damage
  survey.
- The number of checks that ran is the number expected.

**The damage survey.** No environment can touch the heap, so damage can only come from
outside the system. To show what M does with damaged data, the harness lets one environment
ask the hypervisor to flip a stored byte; every other environment is refused. Every stored
byte of one piece of data is flipped in turn and put back. A typical boot: about 335 bytes;
about 175 flips mean it no longer opens (nothing returned), about 160 land on padding or on
an address holding the same value (the original comes back), and none is ever accepted as
changed data.

## What the vCPC checks check (50 checks, `tools/vcpctest.sh`)

Each check is one boot in vCPC mode with a script typed into the control vCPC; what the
serial console (or, for the last one, the PC's text screen) then holds is looked at. Clients
are made by the script. Bochs is the verdict here too; for N's walls both emulators have
something to say.

- **CyborgOS itself, in the control vCPC, as on any vCPC** (1 to 12): it boots and VER
  answers; DIR Z: finds the commands; PS; HELP reads its text; a program runs in a slot and
  MEM shows its bank; PAUSE and UNPAUSE; DUMP a slot to a file and REVIVE it in another
  slot; services talking through ports (RATS, RAT, MODEL); GUI serving a window to GUIDEMO;
  the slot lists (a 3000 node list past 64K); the generative port (MIND, GEN, GRU); SPEED;
  its own files (COPY, MKDIR, RENAME and ERA on A:).
- **M** (13): it holds no key for the control vCPC until it is given one; M makes two more
  for it when asked, and refuses a size it cannot use.
- **The node** (14 to 20): it boots to the control vCPC and N with no clients; the NODE
  command makes clients, lists them, gives the network and ends one; NODE in a client is
  refused and the client carries on with its next command; the ids (1, 1.1C, 1.2L, 1.1C.1C,
  and a used number not given out again); 70 clients made and ended one after another, more
  than the table's 64 places; the control vCPC cannot be duplicated, ended, given the
  network or have a like version; a client that works without a break is ended.
- **Duplicate and like version** (21 to 23): a duplicate made from the control vCPC has the
  file the original wrote, the paused slot exactly as it stood and its key, and knows it is
  the copy; "duplicate me" asked by a client; "a like version of me" asked by a client has
  no key and no file of the first one's.
- **Time** (24, 25): beside a client that works for 3 seconds without once giving up its
  turn, the control vCPC's ten 100 ms waits still take about a second; an idle machine halts.
- **The walls round a client** (26 to 32): a client breaks one rule, the hypervisor must
  stop it with the expected fault, and the control vCPC must carry on. Writing to the vCPC
  program; writing to CyborgOS's files; reading the hypervisor; reading M; touching the byte
  after its own RAM; reading a hardware port; turning interrupts off.
- **N** (33 to 38): a client not given the network has none; given it, bytes go to N and
  its answer comes back; taken back, it has none again; a duplicate has the network, a like
  version has not, and a connection is no use to a vCPC that did not open it; N is served
  only its own calls and a client is refused N's; N can write the one port on its list.
- **The walls round N** (39 to 45): N breaks one rule, the hypervisor must stop it, and the
  vCPCs must carry on with no network. Reading the hypervisor; reading M; reading an
  environment's RAM; reading a hardware port not on its list; turning interrupts off;
  calling M's gate; writing to its own code. For the first three Bochs must report the
  segment wall (fault 13) and QEMU the page table wall (fault 14 at that address).
- **Typed keys** (46 to 50, under QEMU): Control + \ gives a client the network and takes
  it back; NODE typed at the control vCPC, the console passed to a client, Esc twice back,
  Control + T then Q ends the node; a single Esc and a terminal's arrow keys are not taken
  for Esc twice; the control vCPC stopped for a fault is started again with its client
  still there; and the same on the PC keyboard and text screen.

Checks 1 to 11 are the vCPC's own (cyborg-os-vcpc's `tools/regress/vcpctest.sh`), less the
ones that need a network.
