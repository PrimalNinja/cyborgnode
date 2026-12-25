# Cyborg Node (cnode)

A hypervisor for x86 PCs that keeps its parts apart with the processor's four rings. It is
a standalone 32-bit Multiboot image: it boots, takes the machine, and runs small
environments on it. The environment it runs today is a vCPC running CyborgOS - a Z80
machine with 4 MiB of banked memory - so every client is a small, complete computer that
cannot see the others, the keys, or the hypervisor.

## The four parts

| ring | part | what it is | source |
| --- | --- | --- | --- |
| 0 | **H** | the hypervisor: memory, time, the console, who runs next | `src/kernel.c`, `src/boot.asm` |
| 1 | **M** | the keys and the secured store and mailboxes; keys go in and only handles come out | `src/m.c` |
| 2 | **E** | the environments: vCPCs running CyborgOS | `src/vcpc/` |
| 3 | **N** | the network: outermost, because it faces the outside | `src/n.c` |

An environment reaches M through one gate and H through one interrupt, and reaches N only
through H. N can reach nothing but its own memory.

## What it does today

- Boots to a **control vCPC** (id `0`): a full CyborgOS that is the node's front end.
- The `NODE` command there makes clients, duplicates one (a full copy, keys and all), makes
  a like version (a fresh one of the same kind), switches the console to one, gives or
  takes the network, and ends one. Run in a client, `NODE` is refused and nothing else
  happens.
- Esc twice brings the console back to the control vCPC from any client.
- Clients take turns on a 100 Hz timer; one that never gives up its turn does not hold the
  machine, and one that breaks a rule is stopped while the rest carry on.
- M stores data and passes messages under keys it alone holds, and makes keys on request.
- Everything is in RAM: CyborgOS's files come from one read-only image shared by every
  vCPC, and a vCPC's own files last as long as it does.
- N is a first cut: the ring, its walls and the path to it are in place, with no network
  card and no network stack behind it yet.

## Build

```
./build.sh
```

Needs `nasm`, `gcc` (able to build 32-bit), `ld` and `objcopy`. It builds `build/kernel.elf`.

The NODE command and the file image are built separately, and built copies are in `build/`:

```
tools/mkcyb.sh <NTC folder>          # src/cyb/NODE.bas -> build/cyb/NODE.CYB
node tools/mksys.js <cyborg-os>/build/next/CYBORGOS build/sys.img --add build/cyb/NODE.CYB
```

`build/sys.img` here was packed from CyborgOS 20261212-1's `build/next/CYBORGOS`, and
`build/cyb/NODE.CYB` was built with NTC 20261217-5.

## Run

```
tools/vcpc-run.sh
```

That boots it under QEMU with this terminal as the console, at the control vCPC:

```
node              list the environments
node new          make a client
node go 1         the console to client 1 (Esc twice comes back)
node dup 1        a duplicate of client 1
node like 1       a like version of client 1
node net 1 on     give client 1 the network
node kill 1       end client 1
```

Control + T then Q in the control vCPC ends the node. `tools/vcpc-run.sh screen` shows the
PC's own text screen instead.

Without the script: `qemu-system-i386 -kernel build/kernel.elf -initrd build/sys.img -append vcpc`.

From GRUB:

```
menuentry "Cyborg Node" {
  multiboot /boot/kernel.elf vcpc
  module /boot/sys.img
  boot
}
```

## Checks

Booted with nothing on its command line, the image runs its own test harness (83 checks)
and stops.

```
./run.sh              # the harness under Bochs; exit 0 only if every check passed
tools/vcpctest.sh     # the 50 vCPC checks under Bochs (tools/vcpctest.sh qemu: quick)
tools/soak.sh 100 3   # 100 QEMU boots and 3 Bochs boots of the harness
tools/interop.sh      # M's scheme against the JavaScript references, both directions
tools/mutate.sh       # break one thing at a time and confirm the harness catches it
tools/vcpcmutate.sh   # the same for the vCPC checks
```

These also need `python3`, `node`, `bochs` with `bochsbios` and `vgabios`, `grub-pc-bin`,
`xorriso`, `mtools` and `qemu-system-i386`.

Bochs is the reference emulator: it enforces segment limits. QEMU does not check them on
data access, so under QEMU the checks that depend on them fail (77 passed, 11 failed is the
expected QEMU result for the harness), and `tools/soak.sh` accepts exactly those failures
from QEMU and nothing else.

## Layout

- `src/` - the source: `kernel.c` and `boot.asm` (H), `m.c` (M), `n.c` (N), `vcpc/` (the
  vCPC program), `cyb/` (the NODE command), `user.c` (the harness's test environments).
- `build/` - built from this source.
- `tools/` - build helpers, runners and the checks; `tools/README.md` describes each.
- `docs/` - the rest of the documentation.

## Documentation

- `docs/design.md` - what each part does and how the walls between them are made.
- `docs/plan.md` - the plan and the order of work.
- `docs/choices.md` - choices made along the way, and what is not done.
- `docs/checks.md` - what every check checks.
- `docs/files.md` - every file and what it is.
- `docs/TODO.md` - what is marked to change later.
- `docs/build-info.txt` - build numbers, newest first.

## Licence

BRICS2 / microBRICS2: UNINTELLIGENCE SOFTWARE LICENSE v2.0. ZOSCII core: MIT.
`src/vcpc/z80/` is superzazu/z80, MIT.
