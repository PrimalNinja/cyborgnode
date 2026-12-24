#!/bin/sh
# cnode - boot a kernel image under Bochs and capture its serial output.
# Bochs is the reference emulator for cnode because it enforces segment limits, which is
# what keeps ring 1 and ring 2 out of the hypervisor's memory. QEMU's emulation does not
# check segment limits on data access, so three of the checks cannot pass there.
# usage: tools/bochs-boot.sh <kernel.elf> <serial-output-file> [timeout-seconds]
# exit 0 only if the harness printed ALL TESTS PASSED
strKernel="$(readlink -f "$1")"
strOut="$(readlink -f "$2" 2>/dev/null || echo "$2")"
intMax="${3:-180}"
strTmp="$(mktemp -d)"

mkdir -p "$strTmp/iso/boot/grub"
cp "$strKernel" "$strTmp/iso/boot/kernel.elf"
printf 'set timeout=0\nset default=0\nmenuentry "cnode" {\n  multiboot /boot/kernel.elf\n  boot\n}\n' > "$strTmp/iso/boot/grub/grub.cfg"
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
cpu: count=1, ips=50000000, reset_on_triple_fault=0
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
rm -rf "$strTmp"
grep -q "ALL TESTS PASSED" "$strOut"
