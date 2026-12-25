# Cyborg Node - files

- `src/boot.asm` - Multiboot header, entry, GDT/IDT/TSS loaders, trap and interrupt stubs,
  entering and leaving ring 1 and ring 2, and the three images carried as data.
- `src/kernel.c` - the hypervisor: the harness's outside checks, and vCPC mode (the console,
  the clock, the timer, CyborgOS's files, duplicate and like version).
- `src/m.c` - M: the two entries, the heap, keys and key lists, the scheme (tamperproof,
  microBRICS2, BRICS2), stored data, mailboxes, messages, nudges.
- `src/cyb/NODE.bas` - the NODE command (NTC BASIC, platform cyborgos).
- `src/n.c`, `src/n.ld` - N: its loop, its answers, and the rule-breaking the checks ask of
  it; its link script (no writable globals: the image is read-only).
- `src/user.c` - the environment image: the guest (2, 2-2, 4), the outsider (3), the
  rule-breakers (5 to 16) and the late one (17).
- `src/shared.h` - layout, selectors, operations, the request block and M's records.
- `src/linker.ld`, `src/m.ld`, `src/user.ld` - link scripts. The M and environment scripts
  refuse writable globals, because both images are mapped read-only.
- `src/vcpc/` - the vCPC program: `vcpc.c`, `compat.h`, `vfs.c`, `hf.c`, `genmdl.c`, `z80/`
  (superzazu/z80, MIT) as in cyborg-os-vcpc, and `vcpc.ld`, the link script that puts its
  code in the shared image and its variables in the vCPC's own RAM.
- `src/vcpc/cnode/` - what is under the vCPC inside cnode: `cnlib.c` and `cnlib.h` (its C
  library: memory, files and folders in RAM over CyborgOS's image, the console, the clock,
  the calls to the hypervisor and to M), `softsf.c` (64 bit division and single precision
  arithmetic done with whole numbers: the image uses no floating point hardware), and
  `include/` (the standard header names, all of them `cnlib.h`).
- `build.sh`, `run.sh` - build and boot.
- `tools/` - for the harness: `bochs-boot.sh`, `run-qemu.sh`, `soak.sh`, `mutate.sh`,
  `interop.sh` and `interop/`. For vCPC mode: `mkcyb.sh`, `mksys.js`, `vcpc-boot.sh`,
  `vcpc-run.sh`, `vcpctest.sh`, `vcpcmutate.sh`. See `tools/README.md`.
- `build/` - built from this source: `m.bin`, `user.bin`, `n.bin`, `vcpc.bin`, `kernel.elf` and the
  objects; `cyb/NODE.CYB` with its `.ASM` and `.sym`, built by `tools/mkcyb.sh`; and
  `sys.img`, packed by `tools/mksys.js` from CyborgOS's files and `cyb/NODE.CYB`.
- `docs/design.md`, `docs/checks.md`, `docs/choices.md`, `docs/files.md` - what the code does, what the checks check, choices made and what is not done, and this list.
- `docs/plan.md` - the plan: H, M, E and N, and the order of work.
- `docs/build-info.txt` - build numbers, newest first.
- `docs/TODO.md` - what is marked to be changed later.
- `docs/ANALYSIS.LOG` - work log, model and UTC time per entry.
- `docs/last-run.txt` - the serial output of one Bochs boot of this build (the harness).
- `docs/last-vcpctest.txt` - what `tools/vcpctest.sh` printed for this build.
