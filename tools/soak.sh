#!/bin/sh
# cnode soak - boot the built image many times and count the boots that behave correctly.
# Keys, padding lengths and address choices are random per boot, so one green boot proves
# little; this is the check to run before trusting a build.
#
# usage: tools/soak.sh [qemu-boots] [bochs-boots]      (default 100 and 3)
#   QEMU boots are fast, so most of the soak runs there. A QEMU boot counts as correct when
#   it fails exactly the eleven lines QEMU cannot pass (no segment limit checks) and nothing
#   else. Bochs boots must pass outright.
# exit 0 only if every boot was correct
cd "$(dirname "$0")/.."
intQemu="${1:-100}"
intBochs="${2:-3}"
intBad=0

strKnown="$(mktemp)"
cat > "$strKnown" <<'KNOWN'
  [FAIL] 1. every expected check ran (none skipped silently)
  [FAIL] 1. reading M's heap, where the keys and mailboxes are, is stopped (outside its segment)
  [FAIL] 1. reading M's own RAM is stopped (outside its segment)
  [FAIL] 1. reading another environment's RAM is stopped (outside its segment)
  [FAIL] 1. writing to M's heap is stopped (outside its segment)
  [FAIL] 1. writing to hypervisor memory is stopped (outside its segment)
  [FAIL] 5. read memory outside its segment and was NOT stopped
  [FAIL] 6. wrote to memory outside its segment and was NOT stopped
  [FAIL] 7. read memory outside its segment and was NOT stopped
  [FAIL] 8. read memory outside its segment and was NOT stopped
  [FAIL] 9. wrote to memory outside its segment and was NOT stopped
KNOWN

intI=1
intOk=0
while [ "$intI" -le "$intQemu" ]
do
	strOut="$(mktemp)"
	timeout 60 qemu-system-i386 -kernel build/kernel.elf -nographic -no-reboot -net none \
	    -device isa-debug-exit,iobase=0xf4,iosize=0x04 2>/dev/null | sed 's/\r$//' > "$strOut"
	strFails="$(mktemp)"
	grep -aE 'FAIL\]|PANIC' "$strOut" | LC_ALL=C sort > "$strFails"
	if cmp -s "$strFails" "$strKnown" && grep -aq "RESULTS: 77 passed, 11 failed" "$strOut"
	then
		intOk=$((intOk + 1))
	else
		intBad=$((intBad + 1))
		echo "qemu boot $intI unexpected:"
		diff "$strKnown" "$strFails" | sed 's/^/    /'
		grep RESULTS "$strOut"
	fi
	rm -f "$strOut" "$strFails"
	intI=$((intI + 1))
done
echo "soak qemu: $intOk of $intQemu boots correct (the 11 known QEMU failures and nothing else)"

intI=1
intOk=0
while [ "$intI" -le "$intBochs" ]
do
	strOut="$(mktemp)"
	if tools/bochs-boot.sh build/kernel.elf "$strOut"
	then
		intOk=$((intOk + 1))
	else
		intBad=$((intBad + 1))
		echo "bochs boot $intI failed:"
		grep -E 'FAIL|PANIC|RESULTS' "$strOut" | sed 's/^/    /'
	fi
	rm -f "$strOut"
	intI=$((intI + 1))
done
echo "soak bochs: $intOk of $intBochs boots passed all checks"
rm -f "$strKnown"
[ "$intBad" -eq 0 ]
