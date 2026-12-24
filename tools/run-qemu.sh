#!/bin/sh
# cnode - quick boot under QEMU (about a second, against about half a minute for Bochs).
# QEMU's emulation does not check segment limits on data access, so the five checks that
# depend on them (environments 5 to 9) FAIL here, and the check count with them: 77
# passed, 11 failed is the expected QEMU result. Use ./run.sh for the real verdict.
cd "$(dirname "$0")/.."
timeout 60 qemu-system-i386 -kernel build/kernel.elf -nographic -no-reboot -net none \
    -device isa-debug-exit,iobase=0xf4,iosize=0x04 2>/dev/null | sed 's/\r$//'
