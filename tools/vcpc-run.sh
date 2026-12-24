#!/bin/sh
# cnode - run vCPC mode under QEMU and use it: CyborgOS in a vCPC, as an environment.
# usage: tools/vcpc-run.sh [screen] [the control vCPC's command line]
#   (nothing)  this terminal is the serial console. It starts at the control vCPC (0): NODE
#              lists the environments, NODE NEW makes a client, NODE GO id passes the console
#              to one, and Esc twice brings it back. Control + T then Q in the control vCPC
#              ends the node. Control + \ gives the network to the client that has the
#              console, or takes it back.
#   screen     QEMU's curses display: this terminal shows the PC's own 80 x 25 text screen
#              and is its keyboard (F11 for the network). Alt + 2 is QEMU's monitor (type
#              quit there to end), Alt + 1 comes back.
# Needs build/kernel.elf (./build.sh) and build/sys.img (tools/mksys.js).
cd "$(dirname "$0")/.."
if [ ! -f build/sys.img ]
then
	echo "no build/sys.img: node tools/mksys.js <cyborg-os>/build/next/CYBORGOS build/sys.img"
	exit 1
fi
if [ "$1" = screen ]
then
	shift
	qemu-system-i386 -kernel build/kernel.elf -initrd build/sys.img -append "vcpc $*" -display curses -no-reboot -net none -m 128
else
	strOld="$(stty -g 2>/dev/null)"
	stty raw -echo 2>/dev/null
	qemu-system-i386 -kernel build/kernel.elf -initrd build/sys.img -append "vcpc $*" -display none -serial stdio -no-reboot -net none -m 128 \
	    -device isa-debug-exit,iobase=0xf4,iosize=0x04
	[ -n "$strOld" ] && stty "$strOld" 2>/dev/null
	echo
fi
