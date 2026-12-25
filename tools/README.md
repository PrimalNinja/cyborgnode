# cnode tools

Plain shell scripts and one node script; nothing to build by hand. Run them from anywhere
after `./build.sh`. The first five are for the test harness; the rest are for vCPC mode
(the control vCPC and its clients, each a CyborgOS in a vCPC).

## bochs-boot.sh

What it does: wraps a kernel image in a GRUB boot CD, boots it under Bochs with no screen,
waits for the harness to finish, and writes the serial output to a file. About 30 seconds.

Why Bochs: it enforces segment limits. cnode relies on them to keep ring 1 and ring 2 out of
the hypervisor's memory and ring 2 out of M's. QEMU's emulation does not check segment
limits on data access, so it cannot confirm those walls.

Run: `tools/bochs-boot.sh build/kernel.elf out.txt [timeout-seconds]`. Exit 0 only if the
harness printed ALL TESTS PASSED. Needs `bochs`, `bochsbios`, `vgabios`, `grub-pc-bin`,
`xorriso`, `mtools`. It uses the legacy Bochs BIOS; the newer one faults before boot in
Bochs 2.7. `./run.sh` calls this.

## run-qemu.sh

What it does: boots `build/kernel.elf` under QEMU and prints the harness. About a second.

Expected result under QEMU: 77 passed, 11 failed. The failures are the five segment-limit
checks (environments 5 to 9, two lines each) and the check count. Useful for a fast look
at everything else; not a verdict.

Run: `tools/run-qemu.sh`.

## soak.sh

What it does: boots the image many times and counts the boots that behave correctly. Keys,
padding lengths and address choices are random on every boot, so a check that depends on
luck passes some boots and fails others; one green boot is not evidence.

Most boots run under QEMU because it is fast. A QEMU boot counts as correct when it fails
exactly the eleven known lines and nothing else. Bochs boots must pass outright.

Run: `tools/soak.sh` (100 QEMU, 3 Bochs) or `tools/soak.sh 300 5`. Exit 0 only if every boot
was correct. If a check is added or reworded, the known-lines list in the script and the
"77 passed, 11 failed" line need updating to match.

## mutate.sh

What it does: for each case it copies `src/` to a temporary folder, breaks exactly one
protection there (one line changed), builds, boots under Bochs, and expects the harness to
fail. The real source is never touched. Twenty cases: ring 2 segment limit removed;
write-protect off; one page too much RAM; I/O privilege; M's data segment open to ring 2;
hypervisor not checking addresses; M not checking addresses; the tamperproof check always
giving the same answer; a key handle working for an environment that does not hold the key;
a duplicate given keys the original added later; a new one given the original's keys; M not
told who is running; a message sent with keys offered to a reader who cannot open it; a
nudge left for the sender; removing a key reporting success but leaving it in use; the
hand-over buffer not wiped; the harness's damage call open to everyone; M making the same
key every time; M making a key of a size it cannot use; a made key not given to its asker.

Why: it proves each check can fail. A broken build that still passes means a test is
worthless. It has found five such tests so far, each since fixed.

Run: `tools/mutate.sh` (all, about 12 minutes) or `tools/mutate.sh 1 7` for a range. Exit 0
only if every broken build was caught. Needs `python3`. If a source line a case depends on
is reworded, the case reports "MUTATION NOT APPLIED" and counts as a failure, so the list
cannot silently rot.

## interop.sh

What it does: checks that M's scheme is the same as the JavaScript references. The scheme is
the tamperproof check (Rolling Hash 2, 64-bit), then microBRICS2, then BRICS2. It takes that
code straight out of `src/m.c` (the same source that runs in ring 1), builds it for the
build machine, and for many random messages and random 128 KiB keys:

- puts a message through M's code and takes it back out with the references
- puts a message through the references and takes it back out with M's code
- checks that a wrong key does not give the message back

The two-layer reference is used without its pi ride, which M does not use.

Files: `tools/interop/z2.js` and `pi.json` (the two-layer reference and the digits it
loads), `tools/interop/rh2.js` (the Rolling Hash 2 reference), `tools/interop/ref.js` (puts
the three together), `tools/interop/host-main.c` (the command line wrapped round M's code).

Run: `tools/interop.sh` (40 rounds) or `tools/interop.sh 200`. Exit 0 only if every round
matched. Needs `gcc`, `python3`, `node`.

## mkcyb.sh

What it does: builds the CyborgOS commands that are cnode's own - `src/cyb/NODE.bas`, NTC
BASIC - into `build/cyb/`: `NODE.CYB`, with `NODE.ASM` and `NODE.sym` beside it. It compiles
with NTC's `test/cli.js` for NTC's cyborgos platform, as CyborgOS's own commands are, and
assembles with sjasmplus.

Run: `tools/mkcyb.sh <NTC folder> [sjasmplus]`. The NTC folder is an NTC BASIC checkout (node
must find acorn: `npm install` in its `test/` folder, or `NODE_PATH`). The assembler is
`sjasmplus` on the PATH, or `$NTC_SJASM`, or the second argument. Needs `node`.

## mksys.js

What it does: packs a folder of CyborgOS's files into the image a vCPC inside cnode reads
them from, with any `--add` files beside them. The loader hands the image to cnode as a
module; the hypervisor maps it read-only into every vCPC, the control vCPC and the clients
alike; the vCPC's C library (`src/vcpc/cnode/cnlib.c`) finds the files in it.

The image: `CNODEFS1`, the number of entries, the image's length, then one 128 byte entry for
each folder and file (where its content is, its length, its time, 1 for a folder, its path),
then the contents. A path longer than 111 characters is left out and named.

Run: `node tools/mksys.js <cyborg-os>/build/next/CYBORGOS build/sys.img --add build/cyb/NODE.CYB`.
The files appear inside a vCPC under `/sys`, which is why a vCPC is started with
`--sys /sys --sys /sys/C`. CyborgOS's folder is only read. Needs `node`.

## vcpc-boot.sh

What it does: boots the image in vCPC mode with no screen and writes the serial console to a
file. It is for runs that end by themselves: the control vCPC given `--script`. Under Bochs
it makes a GRUB boot CD with `build/kernel.elf` (command line `vcpc ...`) and `build/sys.img`
as its module; under QEMU it uses `-kernel`, `-initrd` and `-append`.

Bochs here is set to count 500 million instructions as a second (the harness's
`bochs-boot.sh` uses 50 million). A vCPC's waits are in milliseconds of the machine's own
clock, and the Z80 inside needs enough instructions in each one to get its work done.

Run: `tools/vcpc-boot.sh bochs out.txt '--sys /sys --sys /sys/C --data /data --slots 4 --wait 1200 --script "ver" --show 1'`
(or `qemu` for `bochs`). A script with `;` or spaces in it must be in "quotes". Exit 0 only
if the hypervisor reported that the control vCPC ended with nothing stopped for a fault.
Needs the same as `bochs-boot.sh`, and `qemu-system-i386`.

## vcpc-run.sh

What it does: runs vCPC mode under QEMU for a person to use. It starts at the control vCPC.

Run: `tools/vcpc-run.sh` - this terminal becomes the serial console. `node` lists the
environments, `node new` makes a client, `node go 1` passes the console to it, Esc twice
brings it back. Control + T then Q in the control vCPC ends the node. Control + \ gives the
network to the client that has the console, or takes it back.

Run: `tools/vcpc-run.sh screen` - QEMU's curses display: the terminal shows the PC's own
80 x 25 text screen and is its keyboard (F11 for the network). Alt + 2 is QEMU's monitor
(`quit` ends it), Alt + 1 comes back.

Anything after that is the control vCPC's command line, in place of
`--sys /sys --sys /sys/C --data /data --tty`.

## vcpctest.sh

What it does: the vCPC checks. Each of the 50 is one boot in vCPC mode with a script typed
into the control vCPC, and what the serial console then holds is looked at (for the last
check, the PC's text screen, read out of QEMU's memory). `docs/checks.md` lists what each checks.

A vCPC prints only while it has the console. So a script makes a client with a script of
its own, passes the console to it, the client waits for the console, prints and ends, and
the console comes back to the control vCPC.

The scripts use the vCPC's own script commands and these, which exist only in the Cyborg
Node build of the vCPC:

- `!N line` a NODE line asked straight of the hypervisor (`!N new`, `!N dup 1`, `!N go 1`),
  with no CyborgOS command in between; the answer is printed
- `!n:S` in the control vCPC: a new client whose script is S (`,` where S has `;`); in a
  client: a like version of it. `!d` in a client: duplicate it
- `!R70` 70 clients made and ended one after another
- `!i` this vCPC's id and how many keys M holds for it; `!a` give M a new key; `!k` have M make one
  (`!k4096`: of that size)
- `!v` pass the console to the next vCPC; `!w` wait until this vCPC has the console
- `!t` this vCPC's clock; `!hN` work for N ms without giving up its turn
- `!e text` send text to N and print what N answers; `!o` open a connection to N and keep
  it; `!u` send on the kept connection at once, and print the result when this vCPC has the
  console; `!q` ask for what only N may ask
- `!e !xN` has N break its rule N (1 read the hypervisor, 2 read M, 3 read an environment's
  RAM, 4 read a port not on its list, 5 turn interrupts off, 6 call M's gate, 7 write its own
  code); `!e !c` has N ask for calls that are not its own; `!e !p` has N write the port on
  its list
- `!xN` break rule N on purpose (1 write the vCPC program, 2 write CyborgOS's files, 3 read
  the hypervisor, 4 read a hardware port, 5 touch the byte after its RAM, 6 turn interrupts
  off, 7 read M)

Run: `tools/vcpctest.sh` (Bochs, the verdict) or `tools/vcpctest.sh qemu` (quick), with a
first and last check number to run some of them: `tools/vcpctest.sh bochs 26 32`. Under
QEMU the two checks that depend on segment limits are left out and said so. Seven checks run
under QEMU whichever is asked for: the five that type keys, and the two with a lot of Z80
work in them. For N's walls both emulators are checks in their own right: Bochs must report
the segment wall, QEMU the page table wall. Exit 0 only if every check passed. Needs
`build/sys.img`, `node`, and what `vcpc-boot.sh` needs.

## vcpcmutate.sh

What it does: `mutate.sh` for vCPC mode. For each of its 32 cases it copies the source to a
temporary folder, breaks one thing there, builds, and runs the one check that is there to
catch it; the check must fail. The cases cover: the timer; the node's asks served to a
client; a whole number or a child number given out again; places and RAM not used again;
the control vCPC's protections; ending a client; a duplicate's keys (in the hypervisor, and
in M), its RAM, and its being told it is the copy; a like version's keys; the vCPC program
and CyborgOS's files mapped writable; the ring 2 segment limit (reaching the hypervisor,
reaching M); a page more RAM; I/O privilege (a port read, interrupts off); the network
served without the grant, not taken back, given to a like version; a connection served to a
vCPC that did not open it; N served calls that are not its own; N's segment limit removed
(Bochs must then see the page tables stop it); the hypervisor's memory marked for ring 3
(QEMU must then see N get through); every port on N's list; M's gate open to ring 3; Esc
twice passed on; the control vCPC not started again; what only a vCPC may ask served to
every environment (caught by the harness).

Run: `tools/vcpcmutate.sh` (all) or `tools/vcpcmutate.sh 1 6` for a range. Exit 0 only if
every broken build was caught. Needs `python3` and what `vcpctest.sh` needs.
