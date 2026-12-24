#!/bin/sh
# cnode interop check - is M's scheme the same as the references?
# The scheme is: tamperproof (Rolling Hash 2, 64-bit), then microBRICS2, then BRICS2.
# This builds that code straight from src/m.c for the build machine, then for many random
# messages and random 128 KiB keys:
#   - puts a message through M's code and takes it back out with the JavaScript references
#     (tools/interop/z2.js for the two layers, tools/interop/rh2.js for the check)
#   - puts a message through the references and takes it back out with M's code
#   - checks that a wrong key does not give the message back
# usage: tools/interop.sh [rounds]      (default 40)    exit 0 only if every round matched
cd "$(dirname "$0")/.."
intRounds="${1:-40}"
strTmp="$(mktemp -d)"
intBad=0

python3 - src/m.c "$strTmp/host.c" tools/interop/host-main.c <<'PY'
import sys
s = open(sys.argv[1]).read()
a = s.index('__asm__(\n\t".section .entry')
b = s.index(');\n', a) + 3
s = s[:a] + s[b:]
old = '#define STATE       ((MState *)M_PRIV)'
assert old in s
s = s.replace(old, 'static MState g_objHost;\n#define STATE       (&g_objHost)')
s = s.replace('void *memcpy(', 'void *hostUnusedCopy(').replace('void *memset(', 'void *hostUnusedSet(')
open(sys.argv[2], 'w').write(s + '\n' + open(sys.argv[3]).read())
PY
if ! gcc -O1 -w -Isrc -o "$strTmp/host" "$strTmp/host.c"
then
	echo "interop: could not build the host copy of M's layer code"
	rm -rf "$strTmp"
	exit 1
fi

intI=1
while [ "$intI" -le "$intRounds" ]
do
	head -c 131072 /dev/urandom > "$strTmp/inner.key"
	head -c 131072 /dev/urandom > "$strTmp/outer.key"
	head -c 131072 /dev/urandom > "$strTmp/other.key"
	intLen=$(( (intI * 37) % 1024 + 1 ))
	head -c "$intLen" /dev/urandom > "$strTmp/msg"

	"$strTmp/host" enc "$strTmp/inner.key" "$strTmp/outer.key" "$strTmp/msg" "$strTmp/c.blob" "$intI" \
		&& node tools/interop/ref.js dec "$strTmp/inner.key" "$strTmp/outer.key" "$strTmp/c.blob" "$strTmp/c.out"
	node tools/interop/ref.js enc "$strTmp/inner.key" "$strTmp/outer.key" "$strTmp/msg" "$strTmp/js.blob" \
		&& "$strTmp/host" dec "$strTmp/inner.key" "$strTmp/outer.key" "$strTmp/js.blob" "$strTmp/js.out"
	"$strTmp/host" dec "$strTmp/inner.key" "$strTmp/other.key" "$strTmp/c.blob" "$strTmp/wrong.out" 2>/dev/null

	if ! cmp -s "$strTmp/msg" "$strTmp/c.out"
	then
		echo "round $intI ($intLen bytes): put through M's code, the references did not give it back"
		intBad=$((intBad + 1))
	fi
	if ! cmp -s "$strTmp/msg" "$strTmp/js.out"
	then
		echo "round $intI ($intLen bytes): put through the references, M's code did not give it back"
		intBad=$((intBad + 1))
	fi
	if cmp -s "$strTmp/msg" "$strTmp/wrong.out"
	then
		echo "round $intI ($intLen bytes): a wrong key gave the message back"
		intBad=$((intBad + 1))
	fi
	rm -f "$strTmp/c.blob" "$strTmp/c.out" "$strTmp/js.blob" "$strTmp/js.out" "$strTmp/wrong.out"
	intI=$((intI + 1))
done

rm -rf "$strTmp"
echo "interop: $intRounds rounds, $intBad mismatches"
[ "$intBad" -eq 0 ]
