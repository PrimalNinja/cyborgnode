#!/bin/sh
# cnode mutation check - proves the tests can fail.
# Each case breaks ONE protection in a throwaway copy of the source, builds it, boots it
# under Bochs, and expects the harness to FAIL. If a broken build still passes, the test for
# that protection is worthless. The real source is never touched.
# usage: tools/mutate.sh [first-case] [last-case]     (default: all)
# exit 0 only if every broken build was caught
cd "$(dirname "$0")/.."
strRoot="$(pwd)"
intFirst="${1:-1}"
intLast="${2:-99}"
intBad=0
intCase=0

runCase()
{
	strName="$1"; strFile="$2"; strFrom="$3"; strTo="$4"
	intCase=$((intCase + 1))
	if [ "$intCase" -ge "$intFirst" ] && [ "$intCase" -le "$intLast" ]
	then
		strTmp="$(mktemp -d)"
		mkdir -p "$strTmp/tools"
		cp -a "$strRoot/src" "$strRoot/build.sh" "$strTmp/"
		if ! grep -qF "$strFrom" "$strTmp/src/$strFile"
		then
			echo "$intCase MUTATION NOT APPLIED ($strName): text not found in $strFile"
			intBad=$((intBad + 1))
		else
			python3 - "$strTmp/src/$strFile" "$strFrom" "$strTo" <<'PY'
import sys
p, a, b = sys.argv[1], sys.argv[2], sys.argv[3]
s = open(p).read()
open(p, 'w').write(s.replace(a, b, 1))
PY
			(cd "$strTmp" && ./build.sh >/dev/null 2>&1)
			if "$strRoot/tools/bochs-boot.sh" "$strTmp/build/kernel.elf" "$strTmp/out.txt"
			then
				echo "$intCase NOT CAUGHT: $strName (broken build still passed)"
				intBad=$((intBad + 1))
			else
				echo "$intCase caught: $strName"
				grep -aE 'FAIL|PANIC|no serial' "$strTmp/out.txt" | head -4 | sed 's/^/    /'
			fi
		fi
		rm -rf "$strTmp"
	fi
}

runCase "ring 2 segment limit removed (addresses can wrap round to anywhere)" kernel.c \
	"gdtSegment(ENV_LINEAR, ENV_SEG_LIMIT, 0xD2u)" "gdtSegment(ENV_LINEAR, 0xFFFFFFFFu, 0xD2u)"
runCase "read-only not enforced for rings below 3 (CR0.WP off)" kernel.c \
	"intCr0 |= 0x80010000u;" "intCr0 |= 0x80000000u;"
runCase "environment given one page more RAM than its size" kernel.c \
	"pageMap(intDir, ENV_LINEAR + ENV_PRIV, intPrivate, intBytes_a, PTE_RW)" "pageMap(intDir, ENV_LINEAR + ENV_PRIV, intPrivate, intBytes_a + 4096u, PTE_RW)"
runCase "environments run with I/O privilege" kernel.c \
	"intEflags = 0x00000002u;   /* interrupts off, IOPL 0 */" "intEflags = 0x00002002u;"
runCase "M's data segment open to ring 2" kernel.c \
	"gdtSegment(M_LINEAR, M_SEG_LIMIT, 0xB2u)" "gdtSegment(M_LINEAR, M_SEG_LIMIT, 0xD2u)"
runCase "hypervisor does not check addresses passed to it" kernel.c \
	"if ((intLen_a > 0) && (intEnd > intPtr_a))" "byResult = (u8 *)intPtr_a; if (0)"
runCase "M does not check addresses passed to it" m.c \
	"if ((intLen_a > 0) && (intLast >= intPtr_a) && (intLast <= ENV_SEG_LIMIT))" "if (1)"
runCase "the tamperproof check always gives the same answer" m.c \
	"byOut_a[intK] = byState[intK];" "byOut_a[intK] = 0;"
runCase "a key handle works for an environment that does not hold the key" m.c \
	"arrKeyFirst[objState->intCurrent];

	while ((intLink != 0) && (intResult == 0))
	{
		if ((intHandle_a != 0)" "arrKeyFirst[0];

	while ((intLink != 0) && (intResult == 0))
	{
		if ((intHandle_a != 0)"
runCase "a duplicate is given keys the original added later, not only what it started with" m.c \
	"intLink = objState->arrBootFirst[objState->intHB];" "intLink = objState->arrKeyFirst[objState->intHB];"
runCase "a new one of the same type is given the original's keys instead of new ones" kernel.c \
	"keyGive(intNew, 0);
						intKeys -= 1;" "mHyper(H_ENV_DUPLICATE, (u32)intNew, (u32)intContext_a);
						intKeys = 0;"
runCase "M not told which environment is running" kernel.c \
	"g_objMState->intCurrent = (u32)intContext_a;" "g_objMState->intCurrent = 0;"
runCase "a message sent with keys is offered to a reader who cannot open it" m.c \
	"else if (chainIdentify(objMsg->intFirstChunk, &intInner, &intOuter))" "else if (1)"
runCase "M leaves a nudge for the sender instead of the environment named" m.c \
	"intTarget = intI;" "intTarget = objState->intCurrent;"
runCase "removing a key reports success but leaves the key in use" m.c \
	"if (listRemove(&objState->arrKeyFirst[intEnv], &objState->arrKeyCount[intEnv], intKey))
		{
			keyRelease(intKey);" "if (1)
		{"
runCase "the hand-over buffer is not wiped after the hypervisor gives M a key" m.c \
	"memFill((u8 *)M_XFER, 0, KEY_BYTES);" "(void)0;"
runCase "the harness's damage call open to every environment" kernel.c \
	"if (objContext->intTester != 0)" "if (1)"
runCase "M makes the same key every time it is asked for one" m.c \
	"intX = (((u64)intHigh) << 32) | intLow;" "intX = 12345;"
runCase "M makes a key of a size its scheme cannot use" m.c \
	"if (objReq_a->intLength == KEY_BYTES)" "if (objReq_a->intLength <= KEY_BYTES)"
runCase "a key M makes is not given to the one that asked" m.c \
	"			intKey = keyAdopt(intKey);
			if (listAdd(&objState->arrKeyFirst[intEnv], &objState->arrKeyCount[intEnv], intKey))" "			intKey = keyAdopt(intKey);
			if (0)"

echo "mutation check: $intBad not caught"
[ "$intBad" -eq 0 ]
