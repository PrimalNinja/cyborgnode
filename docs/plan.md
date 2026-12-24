# Cyborg Node - plan

Cyborg Node (cnode) is a hypervisor for hypervisors: it boots on a PC, takes the machine, and
runs CyborgOS instances on it. Each instance is a vCPC, and CyborgOS inside a vCPC is itself
a hypervisor for its 20 slots.

This file is the plan as agreed on 2026-12-21. "Status" at the end says what is built.

## 1. The four parts and their rings

| part | ring | what it is |
| --- | --- | --- |
| H | 0 | the hypervisor: builds every wall, owns the machine |
| M | 1 | the memory heap manager with the keys, the secured store and the mailboxes |
| E | 2 | an environment: one vCPC running one CyborgOS |
| N | 3 | the network, and later other outside-facing devices |

- The order is the CPU's own and cannot be rearranged: a lower number has more rights.
- H, M and N are the system and are trusted, but each is still walled off from the others.
  E is the user's operating system and is not trusted.
- H holds no secrets of its own, but everything rests on it: it builds the segment table, the
  page tables, the gates and the port lists, and ring 0 can read all memory. It stays small,
  takes no outside input, and can be read in full.
- N is outermost because it is the part strangers can send data to. Ring 3 is the one ring
  the page tables can shut out as well as the segments, so N gets two walls. Nothing H hands
  out by mistake can let N look upward; the ring order itself is against it.
- E stays in ring 2 exactly as cnode has it now, with the tests that already pass.

## 2. E: a vCPC as the environment

- An environment is the vCPC program (the Z80, the 4 MB of banks, the discs, the consoles,
  the services) running CyborgOS's own KERNEL.CYB and the same .CYB and .COM files as a CPC.
- 20 slots in each vCPC, and as many vCPCs as the RAM holds.
- The vCPC's code is one read-only image shared by every vCPC. Each vCPC's data is its own.
- What a vCPC needs from H, all through calls (it touches no hardware):
  - the console: a screen to draw, keys to read
  - the clock
  - CyborgOS's files (a read-only image shared by every vCPC) and its own files
  - "duplicate me", "start a like version", "give up my turn", "exit"
- What it asks of M is unchanged: keys by handle, store, retrieve, mailboxes, nudges.
- Two vCPCs talk through M's mailboxes. That takes the place of the sockets a vCPC uses
  between nodes on a PC.

## 3. The control vCPC, ids, duplicate and like version

- **The hypervisor's front end is a vCPC.** It is the control vCPC, id `0`: a full CyborgOS,
  so the same tools and commands, slots for its own services, a dead slot reset from
  another, plus the node's own commands (NODE). H serves the node's asks to it and refuses
  them to every other environment; ring 0 itself has no commands. In a client NODE fails
  cleanly: a refusal, and back to the prompt.
- **One set of files** for the control vCPC and the clients; they only behave differently.
- **It boots to the control vCPC alone.** Clients are made from it and switched between;
  Esc twice comes back to it. Nothing in its slots may be untrusted, and it never has the
  network: H can tell which vCPC is asking, not which slot.
- **Ids carry the line.** The first client is 1; one made from nothing gets the next whole
  number. A duplicate or like version is its parent's id, a dot, which child it is, and C
  (duplicate) or L (like version), at every level: 1.1L, 1.2C, 1.2C.1C. Up to 65535
  children each. A number that has been used is not given out again while the machine is up.
- **Later**: the list of clients brought up by Esc twice; other kinds of environment beside
  vCPCs (the Z80 is one choice of small, forced-small machine); a client's "duplicate me"
  and "like me" as commands.

- **Duplicate**: a real full copy - identity and all. Memory, slots, running programs and
  files are copied as they stand, and its keys go across.
- **Like version**: a new one of the same kind. New identity, fresh start, and it may not
  have been given keys yet.
- Both are asked for from the control vCPC (NODE DUP, NODE LIKE), or by a client for itself.
- Nobody can read a key in M. Keys are only given, and handles passed around when they are
  to be shared.

## 4. Keys: giving up and sharing

These are the points raised and where they stand.

- **What M does today**: it keeps one copy of each key and counts the lists that hold it.
  "Remove a key" takes the key off the asker's list only; the key is wiped when no list
  holds it any more. So giving up for one holder is what is built. Nothing below is.
- **Give up** (for me only) and **revoke** (for everyone) should be two separate asks.
- An **owner** mark on a holder, so that only an owner may grant a key on or take it back
  from one holder.
- A **grant** ask (hand a key I hold straight to a named environment). Today a key is passed
  through a mailbox.
- Sharing has to be careful from the sharer's side: once given, a key is the other
  environment's until it gives it up or an owner takes it back.
- Undecided: whether give-up-per-holder is what is wanted, or one give-up removing it across
  the board.

## 5. N: the network

Built so far (the first cut): N as its own task in ring 3 behind both walls, the path through
H, connection numbers that say nothing of who, the opt-in grant, and the port list. N has no
card and no stack yet: it answers by itself. The rest of this section is the design the
card and the stack go into.

- CyborgOS does not bang a network card, on a CPC or here. On a CPC the M4 or the Pi holds
  the whole network stack and CyborgOS asks it for connections. N is that same thing inside
  the PC: the card driver, IP, TCP, UDP, address set-up, name lookup, and a socket-level
  interface on top. It is treated like the Pi or the M4: if something is broken into, it is
  N, not the rest of the system.
- A vCPC asks N for a connection the way it asks the M4 or the Pi now. Requests go through
  H (the CPU does not allow a call outward to a less privileged ring): E asks H, H passes it
  to N, the answer comes back the same way. N runs as its own task.
- **Opt-in.** A new environment has no route to N. H keeps a grant per environment and only
  carries requests for those that have it. A duplicate carries the grant across; a like
  version starts without it. The grant is given from the control vCPC (NODE NET) or by the
  person at the console. Undecided: whether a client that has it may pass it on.
- **N never learns who is who.** H hands it a connection number and no more.
- **Sealed before N.** Anything that matters is sealed through M before N sees it and checked
  on arrival. Plain traffic is open to N, as it is to an M4 now.
- **The card's addresses stay in H.** A network card writes received packets into memory at
  addresses it is given, and reads outgoing ones the same way. It is not the CPU, so no ring,
  segment or page table applies to it. Whoever sets those addresses can read or write any
  memory through the card. So:
  - H owns the two buffer tables and the two table-address registers, fills them once with
    N's own buffers, and keeps them out of N's reach. About a hundred lines.
  - N gets the rest of the card's registers through a port list (one bit per port) and the
    buffer contents. The card's memory-mapped registers are not mapped for N: they are one
    page, all or nothing.
  - With that, a fully taken-over N can stop the network working and nothing else.
- The TCP/IP stack does not need writing from scratch; lwIP (BSD licence) is the usual small
  one.
- The same ring can hold other drivers that only ever carry sealed bytes (disk, serial, USB
  later), each in its own box with its own port list. For any device that writes memory, the
  address part stays in H.

## 6. Native hardware

Target: the cheap small-form PCs from about ten years back, the Dell Wyse 5020 as the
example (AMD GX-415GA quad core, 4 GB, USB only, DisplayPort and DVI, Realtek gigabit).

- **CPU**: fine. cnode stays 32-bit: the walls are segment limits, and 64-bit mode ignores
  them. That caps it at 4 GB of RAM, which is what a 5020 has.
- **Booting**: cnode is a Multiboot image; GRUB loads it. First thing to find out on a real
  unit: does the firmware offer legacy boot, and does the USB keyboard work at the GRUB menu.
- **Keyboard and text screen**: in H. With legacy boot the firmware makes a USB keyboard look
  like the old kind and leaves an 80 x 25 text screen. If there is no legacy boot, the
  console is drawn on GRUB's framebuffer with a font from the start.
- **Random seed**: the cycle counter, with keystroke timing mixed in. That chip has no
  hardware random number instruction as far as is known.
- **No I/O memory protection** on that chip as far as is known, which is why the card's
  address part lives in H (section 5). On an Intel machine with VT-d the chipset can enforce
  it as well.
- **Disk**: SATA flash. The driver goes with H owning the addresses. Until it exists, GRUB
  loads CyborgOS's files into RAM at boot and a vCPC's own files are lost at power-off.
- **Cores**: one is used.
- **Graphics** (stretch): GRUB's framebuffer, then a new vCPC device for CyborgOS to draw on.

## 7. Order of work

| step | what | state |
| --- | --- | --- |
| 1 | vCPC as an environment: boots CyborgOS from files in RAM, console on the serial port | done |
| 2 | keyboard and 80 x 25 text screen in H; switching the console between vCPCs | done |
| 3 | duplicate (full copy, keys across) and like version | done |
| 4 | timer interrupt: time slices, and an idle machine halts | done |
| 5 | N, first cut: ring 3 task, both walls, the path through H, the opt-in grant, the port list | done, with no card and no stack |
| 6 | the control vCPC (0), the NODE command, the ids, places used again, Esc twice: a RAM-based system booted to the hypervisor's front end, clients made and switched between from it | done |
| 7 | a real PC: GRUB on a USB stick, the two questions in section 6 | not started |
| 8 | a client's "duplicate me" and "like me" as CyborgOS commands; the list on Esc twice; keys given to a client from the control vCPC; CyborgOS's key manager talking to M | not started |
| 9 | the vCPC's socket calls carried to N, so CyborgOS's own network commands reach it | not started |
| 10 | N's card: H's part (buffer tables and their registers), the driver, lwIP | not started |
| 11 | a vCPC's own files kept through a power-off: sealed through M, then a disk driver | not started |
| 12 | key give-up against revoke, owner, grant (section 4), once decided | not started |
| 13 | graphics; other kinds of environment | not started |

## 8. Status

README.md says what this build does and what its checks cover; docs/ANALYSIS.LOG has each
step.
