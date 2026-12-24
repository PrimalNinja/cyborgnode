#!/bin/sh
# cnode - boot the image in vCPC mode (the control vCPC, 0, running CyborgOS) with no screen and
# capture the serial console. For runs that end by themselves: the control vCPC started with --script.
# usage: tools/vcpc-boot.sh <bochs|qemu> <serial-output-file> "<vCPC command line>" [timeout-seconds]
#   bochs  the reference: it enforces segment limits. A GRUB boot CD is made with
#          build/kernel.elf (command line: vcpc <vCPC command line>) and build/sys.img as its module.
#   qemu   quick: -kernel build/kernel.elf -initrd build/sys.img -append "vcpc <vCPC command line>"
# exit 0 only if the hypervisor reported that the control vCPC ended with nothing stopped for a fault
cd "$(dirname "$0")/.."
strHow="$1"
strOut="$(readlink -f "$2" 2>/dev/null || echo "$2")"
strLine="$3"
intMax="${4:-300}"
strTmp="$(mktemp -d)"

if [ ! -f build/sys.img ]
then
	echo "no build/sys.img: node tools/mksys.js <cyborg-os>/build/next/CYBORGOS build/sys.img" > "$strOut"
	exit 1
fi

if [ "$strHow" = qemu ]
then
	timeout "$intMax" qemu-system-i386 -kernel build/kernel.elf -initrd build/sys.img -append "vcpc $strLine" \
	    -nographic -no-reboot -net none -m 128 -device isa-debug-exit,iobase=0xf4,iosize=0x04 2>/dev/null </dev/null | sed 's/\r$//' > "$strOut"
else
	mkdir -p "$strTmp/iso/boot/grub"
	cp build/kernel.elf "$strTmp/iso/boot/kernel.elf"
	cp build/sys.img "$strTmp/iso/boot/sys.img"
	# (the line goes into GRUB's config as it is: a --script with ; or spaces in it must be in "quotes",
	# which GRUB takes off and puts back when it hands the line over)
	printf 'set timeout=0\nset default=0\nmenuentry "cnode" {\n  multiboot /boot/kernel.elf vcpc %s\n  module /boot/sys.img\n  boot\n}\n' "$strLine" > "$strTmp/iso/boot/grub/grub.cfg"
	grub-mkrescue -o "$strTmp/cnode.iso" "$strTmp/iso" >/dev/null 2>&1

	cat > "$strTmp/bochsrc.txt" <<RC
memory: guest=128, host=128
romimage: file=/usr/share/bochs/BIOS-bochs-legacy
vgaromimage: file=/usr/share/bochs/VGABIOS-lgpl-latest
ata0-master: type=cdrom, path=$strTmp/cnode.iso, status=inserted
boot: cdrom
display_library: rfb, options="timeout=0"
com1: enabled=1, mode=file, dev=$strTmp/serial.txt
log: $strTmp/bochs.log
cpu: count=1, ips=500000000, reset_on_triple_fault=0
RC
	echo "c" > "$strTmp/go.txt"
	( cd "$strTmp" && exec bochs -q -f bochsrc.txt -rc go.txt >"$strTmp/stdout.txt" 2>&1 </dev/null ) &
	intPid=$!

	intWaited=0
	blnDone=0
	while [ "$blnDone" -eq 0 ] && [ "$intWaited" -lt "$intMax" ]
	do
		sleep 1
		intWaited=$((intWaited + 1))
		if grep -q CNODE_HALT "$strTmp/serial.txt" 2>/dev/null
		then
			blnDone=1
		fi
		if ! kill -0 "$intPid" 2>/dev/null
		then
			blnDone=1
		fi
	done
	kill "$intPid" 2>/dev/null
	wait "$intPid" 2>/dev/null

	if [ -f "$strTmp/serial.txt" ]
	then
		sed 's/\r$//' "$strTmp/serial.txt" > "$strOut"
	else
		echo "bochs produced no serial output" > "$strOut"
		tail -5 "$strTmp/bochs.log" >> "$strOut" 2>/dev/null
	fi
fi
find "$strTmp" -depth -delete
grep -q "^\[H\] the control vCPC has ended$" "$strOut"
