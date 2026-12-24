#!/bin/sh
# cnode mutation check for vCPC mode - proves the vCPC checks can fail.
# Each case breaks ONE thing in a throwaway copy of the source, builds it, and runs the one
# check of tools/vcpctest.sh (or, for the last case, the harness) that is there to catch it.
# The check must FAIL. If a broken build still passes, that check is worthless. The real
# source is never touched.
# usage: tools/vcpcmutate.sh [first-case] [last-case]     (default: all)
# The cases about segment limits boot under Bochs; the rest under QEMU, which is quicker.
# (N has two walls, and a case for each: with its segment limit removed Bochs must see the
# page tables stop it instead; with the hypervisor's pages opened to ring 3 QEMU must see it
# get through, because QEMU does not check segment limits.)
# exit 0 only if every broken build was caught
cd "$(dirname "$0")/.."
strRoot="$(pwd)"
intFirst="${1:-1}"
intLast="${2:-99}"
intBad=0
intCase=0

# runCase "what is broken" file "text" "text in its place" how check
#   how: qemu or bochs (which the check boots under), or harness (the test harness under QEMU:
#   check is then the line that must turn up as a FAIL)
runCase()
{
	strName="$1"; strFile="$2"; strFrom="$3"; strTo="$4"; strHow="$5"; strCheck="$6"
	intCase=$((intCase + 1))
	if [ "$intCase" -ge "$intFirst" ] && [ "$intCase" -le "$intLast" ]
	then
		strTmp="$(mktemp -d)"
		mkdir -p "$strTmp/docs" "$strTmp/build"
		cp -a "$strRoot/src" "$strRoot/build.sh" "$strRoot/tools" "$strTmp/"
		cp "$strRoot/docs/build-info.txt" "$strTmp/docs/"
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
			if ! (cd "$strTmp" && ./build.sh >/dev/null 2>&1)
			then
				echo "$intCase MUTATION DOES NOT BUILD ($strName)"
				intBad=$((intBad + 1))
			elif [ "$strHow" = harness ]
			then
				timeout 60 qemu-system-i386 -kernel "$strTmp/build/kernel.elf" -nographic -no-reboot -net none \
				    -device isa-debug-exit,iobase=0xf4,iosize=0x04 2>/dev/null </dev/null | sed 's/\r$//' > "$strTmp/out.txt"
				if grep -aF "[FAIL]" "$strTmp/out.txt" | grep -qF "$strCheck"
				then
					echo "$intCase caught: $strName"
					grep -aF "[FAIL]" "$strTmp/out.txt" | grep -F "$strCheck" | head -2 | sed 's/^/    /'
				else
					echo "$intCase NOT CAUGHT: $strName (the harness did not fail that check)"
					intBad=$((intBad + 1))
				fi
			else
				cp "$strRoot/build/sys.img" "$strTmp/build/sys.img"
				if (cd "$strTmp" && VCPC_TIMEOUT=90 tools/vcpctest.sh "$strHow" "$strCheck" "$strCheck" > "$strTmp/out.txt" 2>&1)
				then
					echo "$intCase NOT CAUGHT: $strName (check $strCheck still passed)"
					intBad=$((intBad + 1))
				else
					echo "$intCase caught: $strName"
					grep -aE '^[0-9]+ FAIL|^     (missing|not wanted|did not|ten waits|the paused|X\.CYB|halts|screen|refused|client|seen|the opener)' "$strTmp/out.txt" | head -4 | sed 's/^/    /'
				fi
			fi
		fi
		find "$strTmp" -depth -delete
	fi
}

runCase "the timer is never let through (nothing ends a vCPC's turn)" kernel.c \
	"outb(0x21, 0xFE);                                 /* only the timer is let through */" "outb(0x21, 0xFF);" qemu 24
runCase "a client is served the node's own asks" kernel.c \
	"if ((byText != 0) && objContext->blnControl)" "if (byText != 0)" qemu 16
runCase "a whole number is given out again after its client has ended" kernel.c \
	"			g_intTopNext += 1;
			strCopy(((BootBlock *)g_arrContext[intNew].intPrivatePhys)->strArgs," "			strCopy(((BootBlock *)g_arrContext[intNew].intPrivatePhys)->strArgs," qemu 17
runCase "a parent's child number is given out again" kernel.c \
	"			objParent->intKids += 1;
			blnResult = 1;" "			objParent->intKids = objParent->intKids;
			blnResult = 1;" qemu 17
runCase "the place of an ended environment is not used again" kernel.c \
	"objContext->blnSpare = 1;" "objContext->blnSpare = 0;" qemu 18
runCase "the RAM of an ended environment is not given back" kernel.c \
	"	netCloseAll(intContext_a);
	ramGive(intContext_a);" "	netCloseAll(intContext_a);" qemu 18
runCase "the control vCPC can be duplicated, ended and given the network" kernel.c \
	"else if (g_arrContext[intTarget].blnControl)" "else if (0)" qemu 19
runCase "ending a client does nothing" kernel.c \
	"			g_arrContext[intTarget].intState = STATE_EXITED;
			vcpcEnd(intTarget);" "			(void)intTarget;" qemu 20
runCase "a duplicate is given only the keys the original was started with" kernel.c \
	"if (mHyper(H_ENV_CLONE, (u32)intResult, (u32)intContext_a) != 0)" "if (mHyper(H_ENV_DUPLICATE, (u32)intResult, (u32)intContext_a) != 0)" qemu 21
runCase "M copies only the starting keys for a full copy" m.c \
	"intLink = objState->arrKeyFirst[objState->intHB];
				while (intLink != 0)
				{
					if (listAdd(&objState->arrKeyFirst[intEnv]" "intLink = objState->arrBootFirst[objState->intHB];
				while (intLink != 0)
				{
					if (listAdd(&objState->arrKeyFirst[intEnv]" qemu 21
runCase "a duplicate's RAM is not copied" kernel.c \
	"memCopy((u8 *)objNew->intPrivatePhys, (const u8 *)objContext->intPrivatePhys, objContext->intPrivateBytes);" "(void)0;" qemu 21
runCase "a duplicate asked for by a client: the copy is not told it is the copy" kernel.c \
	"			if (blnSelf_a)
			{
				objNew->objFrame.intEax = 1;
			}" "			(void)blnSelf_a;" qemu 22
runCase "a like version is given the first one's keys" kernel.c \
	"memCopy((u8 *)objBoot->strArgs, byArgs_a, ARGS_MAX);" "memCopy((u8 *)objBoot->strArgs, byArgs_a, ARGS_MAX); mHyper(H_ENV_CLONE, (u32)intResult, (u32)intContext_a);" qemu 23
runCase "the vCPC program is mapped writable" kernel.c \
	"pageMap(intDir, ENV_LINEAR + VCPC_CODE, g_intVcpcImagePhys, g_intVcpcImageBytes, PTE_RO)" "pageMap(intDir, ENV_LINEAR + VCPC_CODE, g_intVcpcImagePhys, g_intVcpcImageBytes, PTE_RW)" qemu 26
runCase "CyborgOS's files are mapped writable" kernel.c \
	"pageMap(intDir, ENV_LINEAR + ENV_SYS, g_intSysPhys, g_intSysBytes, PTE_RO)" "pageMap(intDir, ENV_LINEAR + ENV_SYS, g_intSysPhys, g_intSysBytes, PTE_RW)" qemu 27
runCase "ring 2 segment limit removed: a client can reach the hypervisor" kernel.c \
	"gdtSegment(ENV_LINEAR, ENV_SEG_LIMIT, 0xD2u)" "gdtSegment(ENV_LINEAR, 0xFFFFFFFFu, 0xD2u)" bochs 28
runCase "ring 2 segment limit removed: a client can reach M" kernel.c \
	"gdtSegment(ENV_LINEAR, ENV_SEG_LIMIT, 0xD2u)" "gdtSegment(ENV_LINEAR, 0xFFFFFFFFu, 0xD2u)" bochs 29
runCase "a vCPC given one page more RAM than its size" kernel.c \
	"pageMap(intDir, ENV_LINEAR + ENV_PRIV, intPrivate, intBytes_a, PTE_RW)" "pageMap(intDir, ENV_LINEAR + ENV_PRIV, intPrivate, intBytes_a + 4096u, PTE_RW)" qemu 30
runCase "vCPCs run with I/O privilege: a hardware port can be read" kernel.c \
	"intEflags = 0x00000002u;   /* interrupts off, IOPL 0 */" "intEflags = 0x00002002u;" qemu 31
runCase "vCPCs run with I/O privilege: interrupts can be turned off" kernel.c \
	"intEflags = 0x00000002u;   /* interrupts off, IOPL 0 */" "intEflags = 0x00002002u;" qemu 32
runCase "a client that was not given the network is served" kernel.c \
	"if (g_arrContext[intContext_a].blnNet && (g_intNet >= 0)" "if ((g_intNet >= 0)" qemu 33
runCase "taking the network back does nothing" kernel.c \
	"g_arrContext[intTarget].blnNet = (objAsk_a->intOn != 0);" "g_arrContext[intTarget].blnNet = 1;" qemu 35
runCase "a like version is given the network" kernel.c \
	"objContext->blnNet = 0;   /* <--- NEW */" "objContext->blnNet = 1;" qemu 36
runCase "a connection is served to a vCPC that did not open it" kernel.c \
	"if ((objConn != 0) && (objConn->intState == CONN_OPEN) && (objConn->intEnv == intContext_a))" "if ((objConn != 0) && (objConn->intState == CONN_OPEN))" qemu 36
runCase "N is served calls that are not its own" kernel.c \
	"if (objContext->intProgram == PROG_NET)   /* <--- NEW (this branch: N is served its own calls, sleep, yield and exit, and nothing else) */" "if ((objContext->intProgram == PROG_NET) && (intNumber >= SYS_SLEEP))" qemu 37
runCase "N's segment limit removed (only the page tables are left to stop it)" kernel.c \
	"gdtSegment(N_LINEAR, N_SEG_LIMIT, 0xF2u)" "gdtSegment(N_LINEAR, 0xFFFFFFFFu, 0xF2u)" bochs 39
runCase "the hypervisor's memory marked for ring 3 (only the segments are left to stop N)" kernel.c \
	"g_arrKernelDir[intI] = (intI * 0x400000u) | 0x83u;" "g_arrKernelDir[intI] = (intI * 0x400000u) | 0x87u;" qemu 39
runCase "every hardware port is on N's list" kernel.c \
	"byMap[N_PORT >> 3] = (u8)(byMap[N_PORT >> 3] & ~(1u << (N_PORT & 7u)));" "memFill(byMap, 0, TSS_PORT_BYTES - 1u);" qemu 42
runCase "M's gate open to ring 3" kernel.c \
	"| (((u64)0xCCu) << 40)" "| (((u64)0xECu) << 40)" qemu 44
runCase "Esc twice is passed to the vCPC as two Escs" kernel.c \
	"		if (intByte_a == 27u)
		{
			consoleControl();
		}
		else" "		if (0)
		{
			consoleControl();
		}
		else" qemu 47
runCase "the control vCPC is not started again after a fault" kernel.c \
	"						g_intControl = contextBoot(-1, \"0\", PROG_VCPC, 0, VCPC_ENV_RAM);
						if (g_intControl < 0)" "						blnUp = 0;
						if (g_intControl < 0)" qemu 49
runCase "what only a vCPC may ask is served to every environment" kernel.c \
	"int        blnVcpc = (objContext->intProgram == PROG_VCPC);" "int        blnVcpc = 1;" harness "what only a vCPC may ask"

echo "vCPC mutation check: $intBad not caught"
[ "$intBad" -eq 0 ]
