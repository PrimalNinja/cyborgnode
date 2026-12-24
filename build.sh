#!/bin/sh
# cnode build - produces build/kernel.elf (Multiboot1, 32-bit) with the context images inside.
#   1. src/m.c      -> build/m.bin      M, ring 1
#   2. src/user.c   -> build/user.bin   the environment image of the test harness, ring 2
#   3. src/n.c      -> build/n.bin      N, ring 3   <--- NEW
#   4. src/vcpc/    -> build/vcpc.bin   the vCPC program, an environment, ring 2   <--- NEW
#   5. src/boot.asm (carries all four) + src/kernel.c -> build/kernel.elf   the hypervisor, ring 0
# CyborgOS's files are not built here: tools/mksys.js packs a CYBORGOS folder into build/sys.img.
set -e
cd "$(dirname "$0")"
mkdir -p build

strFlags="-m32 -O2 -ffreestanding -fno-pic -fno-stack-protector -fno-builtin -fno-asynchronous-unwind-tables -mgeneral-regs-only -Wall -Wextra"

gcc $strFlags -c src/m.c -o build/m.o
ld -m elf_i386 -T src/m.ld -nostdlib build/m.o -o build/m.elf
objcopy -O binary build/m.elf build/m.bin

gcc $strFlags -c src/user.c -o build/user.o
ld -m elf_i386 -T src/user.ld -nostdlib build/user.o -o build/user.elf
objcopy -O binary build/user.elf build/user.bin

gcc $strFlags -c src/n.c -o build/n.o
ld -m elf_i386 -T src/n.ld -nostdlib build/n.o -o build/n.elf
objcopy -O binary build/n.elf build/n.bin

# the vCPC: its own C library (src/vcpc/cnode), no other library under it; the build number VER
# shows is docs/build-info.txt's top entry (0 when the file is not there)   <--- NEW (this block)
strBuild="$(grep -m1 -E '^[0-9]{8}-[0-9]+' docs/build-info.txt 2>/dev/null || echo 0)"
strVFlags="-m32 -O2 -ffreestanding -fno-pic -fno-stack-protector -fno-builtin -fno-asynchronous-unwind-tables -mgeneral-regs-only -Wall -Wno-unused-function -Wno-unused-variable -nostdinc -isystem $(gcc -m32 -print-file-name=include) -Isrc/vcpc/cnode/include -Isrc/vcpc -Isrc/vcpc/z80 -DVCPC_CNODE -DCOS_BUILD=\"$strBuild\""
strObjs=""
for strFile in vcpc vfs hf genmdl z80/z80 cnode/cnlib cnode/softsf
do
	strObj="build/vcpc-$(basename "$strFile").o"
	gcc $strVFlags -c "src/vcpc/$strFile.c" -o "$strObj"
	strObjs="$strObjs $strObj"
done
ld -m elf_i386 -T src/vcpc/vcpc.ld -nostdlib $strObjs -o build/vcpc.elf
objcopy -O binary build/vcpc.elf build/vcpc.bin

nasm -f elf32 src/boot.asm -o build/boot.o
gcc $strFlags -c src/kernel.c -o build/kernel.o
ld -m elf_i386 -T src/linker.ld -nostdlib build/boot.o build/kernel.o -o build/kernel.elf

echo "built build/kernel.elf"
ls -l build/m.bin build/user.bin build/n.bin build/vcpc.bin build/kernel.elf
