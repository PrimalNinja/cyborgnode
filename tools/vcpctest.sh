#!/bin/sh
# cnode - the vCPC checks: Cyborg Node booted to its control vCPC (0), which runs CyborgOS.
# Every check is one boot in vCPC mode (tools/vcpc-boot.sh) with a script typed into the
# control vCPC; what the serial console then holds is looked at. Clients are made by the
# script. A vCPC prints only while it has the console, so a script passes the console to a
# client (!N go id), the client waits for it (!w), prints and ends, and the console comes back.
# Needs build/kernel.elf (./build.sh) and build/sys.img (tools/mkcyb.sh, then tools/mksys.js).
# usage: tools/vcpctest.sh [bochs|qemu] [first-check] [last-check]      (default: bochs, all)
#   bochs  the verdict: it enforces segment limits
#   qemu   quick. QEMU does not check segment limits, so the two checks that depend on them
#          (a client reading the hypervisor, a client reading M) are left out there and said so.
# Seven checks are run under QEMU whichever is asked for: the five that type keys, which need
# keys sent in while it runs, and the two with a lot of Z80 work in them, which Bochs would
# take the best part of an hour over.
# VCPC_TIMEOUT=seconds in the environment cuts every boot short at that (tools/vcpcmutate.sh: a
# broken build may never end).
# exit 0 only if every check passed
cd "$(dirname "$0")/.."
strHow="${1:-bochs}"
intFirst="${2:-1}"
intLast="${3:-99}"
strBase="--sys /sys --sys /sys/C --data /data --slots 4"
strOut="$(mktemp)"
intCase=0
intPass=0
intFail=0
blnRun=0

# next "name": the next check; sets blnRun to 1 if it is in the range asked for
next()
{
	intCase=$((intCase + 1))
	strName="$1"
	blnRun=0
	if [ "$intCase" -ge "$intFirst" ] && [ "$intCase" -le "$intLast" ]
	then
		blnRun=1
		blnOk=1
		strWhy=""
	fi
}

# boot "<the vCPC's options after the discs>" [timeout]: the serial console into $strOut
boot()
{
	tools/vcpc-boot.sh "$strHow" "$strOut" "$strBase $1" "${VCPC_TIMEOUT:-${2:-400}}"
	intBoot=$?
}

# has "pattern": the console must hold a line matching it (grep -E)
has()
{
	if ! grep -aEq -- "$1" "$strOut"
	then
		blnOk=0
		strWhy="$strWhy
     missing: $1"
	fi
}

# hasnt "pattern": the console must hold no line matching it
hasnt()
{
	if grep -aEq -- "$1" "$strOut"
	then
		blnOk=0
		strWhy="$strWhy
     not wanted: $1"
	fi
}

# clean: the hypervisor reported that the control vCPC ended and nothing was stopped for a fault
clean()
{
	if [ "$intBoot" -ne 0 ]
	then
		blnOk=0
		strWhy="$strWhy
     did not end cleanly (the control vCPC ended, nothing stopped for a fault)"
	fi
}

# done_: report the check
done_()
{
	if [ "$blnOk" -eq 1 ]
	then
		intPass=$((intPass + 1))
		echo "$intCase ok   $strName"
	else
		intFail=$((intFail + 1))
		echo "$intCase FAIL $strName$strWhy"
		tail -25 "$strOut" | sed 's/^/     | /'
	fi
}

# ---- CyborgOS itself in the control vCPC, as on any vCPC
next "boots: VER shows the build, DIR Z: finds the commands"
if [ $blnRun -eq 1 ]; then boot '--wait 1200 --script "ver;dir z:h*.cyb" --show 1'; clean
	has '^CyborgOS 20[0-9][0-9][01][0-9][0-3][0-9]\.[0-9][0-9][0-9] \(vCPC\)'; has 'HELP\.CYB'; done_; fi

next "PS lists the slots"
if [ $blnRun -eq 1 ]; then boot '--wait 1200 --script "ps" --show 1'; clean; has '2   -'; done_; fi

next "HELP reads its text from Z:"
if [ $blnRun -eq 1 ]; then boot '--wait 1200 --script "help pause" --show 1'; clean; has 'UNPAUSE slot'; done_; fi

next "a program runs in a slot and MEM shows its bank"
if [ $blnRun -eq 1 ]; then boot '--wait 1200 --script "run 2 ticker;mem" --show 1'; clean; has '^BBBBBBBBBBBB---'; done_; fi

next "PAUSE holds a slot and UNPAUSE lets it go on"
if [ $blnRun -eq 1 ]; then boot '--wait 1200 --script "run 2 ticker;pause 2;?2;ps;?2;unpause 2;?2" --show 1'; clean
	strA="$(grep -a -- '--- slot 2' "$strOut" | sed -n 1p)"; strB="$(grep -a -- '--- slot 2' "$strOut" | sed -n 2p)"; strC="$(grep -a -- '--- slot 2' "$strOut" | sed -n 3p)"
	if [ -z "$strA" ] || [ "$strA" != "$strB" ] || [ "$strB" = "$strC" ]; then blnOk=0; strWhy="
     slot 2: $strA / $strB / $strC"; fi
	done_; fi

next "DUMP writes a slot to a file and REVIVE brings it back in another slot"
if [ $blnRun -eq 1 ]; then boot '--wait 1200 --script "run 2 ticker;dump 2 t.dmp;revive 3 t.dmp;?3;ps;?3;unpause 3;?3" --show 1'; clean
	strA="$(grep -a -- '--- slot 3' "$strOut" | sed -n 1p)"; strB="$(grep -a -- '--- slot 3' "$strOut" | sed -n 2p)"; strC="$(grep -a -- '--- slot 3' "$strOut" | sed -n 3p)"
	if [ -z "$strA" ] || [ "$strA" != "$strB" ] || [ "$strB" = "$strC" ] || ! echo "$strC" | grep -q tick; then blnOk=0; strWhy="
     slot 3: $strA / $strB / $strC"; fi
	done_; fi

next "services talk through ports: RATS shows a decision from RAT and MODEL"
if [ $blnRun -eq 1 ]; then boot '--wait 1200 --script "run 2 model ratmodel;run 3 rat;rats 3" --show 1'; clean; has '^1: [a-z]'; done_; fi

next "GUI serves a window to GUIDEMO"
if [ $blnRun -eq 1 ]; then boot '--wait 2500 --script "run 2 gui;run 3 guidemo" --show 3'; clean; has 'GUIDEMO: window 0 on GUI'; done_; fi

# (these two are a lot of Z80 work: under Bochs they would take the best part of an hour, so they are run under QEMU whichever is asked for)
next "the slot lists: a 3000 node list past 64K (QEMU)"
if [ $blnRun -eq 1 ]; then strKeep="$strHow"; strHow=qemu; boot '--wait 45000 --script "run 2 lsttest 3000" --show 2' 900; strHow="$strKeep"; clean; has 'LST ok'; done_; fi

next "the generative port: MIND serves GEN and GRU generates (QEMU)"
if [ $blnRun -eq 1 ]; then strKeep="$strHow"; strHow=qemu; boot '--wait 8000 --script "run 2 mind gen;gru gen 40 0;Dim i As Integer;q" --show 1' 900; strHow="$strKeep"; clean; has 'GRU: done'; done_; fi

next "SPEED measures the Z80"
if [ $blnRun -eq 1 ]; then boot '--wait 2500 --script "speed 1" --show 1'; clean; has 'times a 4 MHz CPC'; done_; fi

# ---- its own files, in its own RAM
next "its own files: COPY, MKDIR, RENAME and ERA on A:"
if [ $blnRun -eq 1 ]; then boot '--wait 1200 --script "copy z:vde23.doc a:d.doc;mkdir a:work;copy a:d.doc a:work/e.doc;rename a:d.doc f.doc;copy a:f.doc a:g.doc;era a:g.doc;cls;dir a:f.doc;dir a:d.doc;dir a:g.doc;dir a:work/" --show 1'; clean
	has '^F\.DOC'; hasnt '^D\.DOC'; hasnt '^G\.DOC'; has '^E\.DOC'; done_; fi

# ---- M: keys by handle, through the gate
next "M holds no key for the control vCPC until it is given one or has M make one"
if [ $blnRun -eq 1 ]; then boot '--wait 600 --script "!i;!a;!i;!k;!k;!i;!k4096;!i" --show none'; clean
	has '^--- vCPC 0: 0 keys'; has '^--- vCPC 0: key added yes'; has '^--- vCPC 0: 1 keys'
	has '^--- vCPC 0: key of 131072 bytes made by M yes'; has '^--- vCPC 0: 3 keys'; has '^--- vCPC 0: key of 4096 bytes made by M no'
	if [ "$(grep -ac -- '^--- vCPC 0: 3 keys' "$strOut")" != 2 ]; then blnOk=0; strWhy="$strWhy
         wanted twice: --- vCPC 0: 3 keys"; fi
	done_; fi

# ---- the node: the control vCPC and its clients
next "it boots to the control vCPC and N, with no clients"
if [ $blnRun -eq 1 ]; then boot '--wait 600 --script "!N list" --show none'; clean
	has '^--- node: 0 +control +- +here'; has '^--- node: N +network'; hasnt 'client'; done_; fi

next "NODE, the CyborgOS command: clients made, listed, the network given, one ended"
if [ $blnRun -eq 1 ]; then boot '--wait 1500 --script "node new;node new;node net 2 on;node kill 1;cls;node" --show 1'; clean
	has '^2 +client +yes'; has '^0 +control +- +here'; hasnt '^1 +client'; done_; fi

next "NODE in a client is refused, and the client carries on with its next command"
if [ $blnRun -eq 1 ]; then boot '--wait 1200 --script "!n:node new,ver,!w;~6000;!N go 1;!w;!N list" --show none'; clean
	has '^NODE: refused - this is vCPC 1, and only the control vCPC \(0\) may ask'; has '^CyborgOS 20[0-9]*\.[0-9]* \(vCPC\)'; hasnt '^--- node: 2 '; done_; fi

next "ids: 1, then 1.1C and 1.2L, then 1.1C.1C; a number that was used is not given out again"
if [ $blnRun -eq 1 ]; then boot '--wait 600 --script "!N new;!N dup 1;!N like 1;!N dup 1.1C;!N kill 1.1C.1C;!N kill 1.2L;!N dup 1;!N kill 1.3C;!N dup 1;!N new;!N kill 2;!N new;!N list" --show none'; clean
	has '^--- node: vCPC 1\.1C is a duplicate of 1$'; has '^--- node: vCPC 1\.2L is a like version of 1$'; has '^--- node: vCPC 1\.1C\.1C is a duplicate of 1\.1C$'
	has '^--- node: vCPC 1\.3C is a duplicate of 1$'; has '^--- node: vCPC 1\.4C is a duplicate of 1$'; has '^--- node: vCPC 3 started'
	has '^--- node: 1\.4C +client'; has '^--- node: 3 +client'; hasnt '^--- node: 1\.3C +client'; hasnt '^--- node: 2 +client'; hasnt '^--- node: 1\.2L +client'; done_; fi

next "places and RAM are used again: 70 clients made and ended one after another (the table has 64 places)"
if [ $blnRun -eq 1 ]; then boot '--wait 600 --script "!R70;!N list" --show none'; clean
	has '^--- vCPC 0: 70 clients made and ended one after another, 0 refused; the last was vCPC 70'; hasnt 'client +'; done_; fi

next "the control vCPC cannot be duplicated, ended, given the network or have a like version"
if [ $blnRun -eq 1 ]; then boot '--wait 600 --script "!N dup 0;!N kill 0;!N net 0 on;!N like 0;!d;!e hello" --show 1'; clean
	intNo="$(grep -ac -- '^--- node: NODE: not for the control vCPC' "$strOut")"
	if [ "$intNo" != 4 ]; then blnOk=0; strWhy="
     refused $intNo of the 4"; fi
	has '^\[vCPC 0: no duplicate'; has '^--- vCPC 0: no network'; done_; fi

next "a client that works without a break is ended from the control vCPC"
if [ $blnRun -eq 1 ]; then boot '--wait 600 --script "!n:!h60000;~2500;!N list;!N kill 1;!N kill 1;!N list" --show none'; clean
	has '^--- node: 1 +client'; has '^--- node: vCPC 1 ended'; has '^--- node: NODE: there is no environment 1'
	if [ "$(grep -aEc -- '^--- node: 1 +client' "$strOut")" != 1 ]; then blnOk=0; strWhy="$strWhy
     client 1 is still listed after it was ended"; fi
	done_; fi

# ---- duplicate and like version
next "a duplicate made from the control vCPC: a full copy - files, slots as they stood, every key - with id 1.1C"
if [ $blnRun -eq 1 ]; then boot '--wait 1200 --script "!n:!a,copy z:ver.cyb a:x.cyb,run 2 ticker,~1500,pause 2,!w,!i,?2,dir a:x.cyb;~12000;!N dup 1;~1500;!N go 1;!w;!N go 1.1C;!w" --show none' 900; clean
	has '^--- vCPC 1: 1 keys'; has '^--- vCPC 1\.1C: 1 keys'; has '^\[vCPC 1\.1C: this is a duplicate of vCPC 1\]'
	intSame="$(grep -a -- '^--- slot 2: tick' "$strOut" | sort | uniq -c | awk '$1 == 2' | wc -l)"
	intFiles="$(grep -ac -- '^X\.CYB' "$strOut")"
	if [ "$intSame" != 1 ] || [ "$intFiles" != 2 ]; then blnOk=0; strWhy="$strWhy
     the paused slot's line twice the same: $intSame (1 wanted); X.CYB seen on $intFiles screens (2 wanted)"; fi
	done_; fi

next "\"duplicate me\", asked by a client: both carry on, the copy is 1.1C and has the key"
if [ $blnRun -eq 1 ]; then boot '--wait 1200 --script "!n:!a,!d,!w,!i;~5000;!N go 1;!w;!N go 1.1C;!w" --show none'; clean
	has '^--- vCPC 1: 1 keys'; has '^--- vCPC 1\.1C: 1 keys'; has '^\[vCPC 1: duplicated - the copy is vCPC 1\.1C\]'; has '^\[vCPC 1\.1C: this is a duplicate of vCPC 1\]'; done_; fi

next "\"a like version of me\", asked by a client: 1.1L, a fresh start with no key and no file of the first one's"
if [ $blnRun -eq 1 ]; then boot '--wait 1200 --script "!n:!a,copy z:ver.cyb a:x.cyb,!n,!w,!i,dir a:x.cyb;~9000;!N go 1;!w;!N go 1.1L;!w" --show none' 900; clean
	has '^--- vCPC 1: 1 keys'; has '^--- vCPC 1\.1L: 0 keys'; has '^\[vCPC 1: started a like version - vCPC 1\.1L\]'
	intFiles="$(grep -ac -- '^X\.CYB' "$strOut")"
	if [ "$intFiles" != 1 ]; then blnOk=0; strWhy="$strWhy
     X.CYB seen on $intFiles screens (1 wanted: the first one's only)"; fi
	done_; fi

# ---- time
next "time slices: a client that never gives up its turn does not hold the machine"
if [ $blnRun -eq 1 ]; then boot '--wait 600 --script "!t;!n:!h3000;~100;!t;~100;!t;~100;!t;~100;!t;~100;!t;~100;!t;~100;!t;~100;!t;~100;!t;~100;!t" --show none'; clean
	intSpan="$(grep -a -- '^--- vCPC 0: at ' "$strOut" | awk 'NR == 1 { a = $5 } { b = $5 } END { print b - a }')"
	intTurns="$(grep -a 'turns ended by the timer' "$strOut" | sed 's/.*turns ended by the timer \([0-9]*\).*/\1/')"
	if [ -z "$intSpan" ] || [ "$intSpan" -gt 2400 ] || [ -z "$intTurns" ] || [ "$intTurns" -lt 20 ]; then blnOk=0; strWhy="
     ten waits of 100 ms took $intSpan ms beside a client working 3000 ms without a break (2400 at most wanted); turns ended by the timer: $intTurns"; fi
	done_; fi

next "an idle machine halts: the processor stops while every vCPC sleeps"
if [ $blnRun -eq 1 ]; then boot '--wait 300 --script "~3000" --show none'; clean
	intHalts="$(grep -a 'halts while every vCPC slept' "$strOut" | sed 's/.*slept \([0-9]*\).*/\1/')"
	if [ -z "$intHalts" ] || [ "$intHalts" -lt 100 ]; then blnOk=0; strWhy="
     halts: $intHalts (100 or more wanted in 3 seconds)"; fi
	done_; fi

# ---- the walls round a client: it breaks one rule; the hypervisor must stop it, and the control vCPC must carry on
rule()
{
	next "$2"
	if [ $blnRun -eq 1 ]
	then
		if [ "$strHow" = qemu ] && [ "$5" = limits ]
		then
			echo "$intCase left out under QEMU (it does not check segment limits): $strName"
		else
			boot "--wait 400 --script \"!n:!w,!x$1;~2500;!N go 1;!w;!i;!N list\" --show none"
			has "^--- vCPC 1: breaking rule $1"; hasnt 'NOT stopped'; has "stopped 1\\. : fault $3$4"; has '^--- vCPC 0: 0 keys'; hasnt '^--- node: 1 +client'
			has 'the control vCPC has ended \(stopped for a fault: 1; its own exit code: 0\)'
			done_
		fi
	fi
}
rule 1 "a client writing to the vCPC program is stopped (page fault there)" 14 ' touching linear 0x50800000'
rule 2 "a client writing to CyborgOS's files is stopped (page fault there)" 14 ' touching linear 0x60000000'
rule 3 "a client reading the hypervisor is stopped (outside its segment)" 13 '' limits
rule 7 "a client reading M is stopped (outside its segment)" 13 '' limits
rule 5 "a client touching the byte after its own RAM is stopped (page fault there)" 14 ' touching linear 0x91000000'
rule 4 "a client reading a hardware port is stopped" 13 ''
rule 6 "a client turning interrupts off is stopped" 13 ''

# ---- N: the network, ring 3. This N has no card: what it is sent comes back in reverse order
next "a client that has not been given the network has none"
if [ $blnRun -eq 1 ]; then boot '--wait 400 --script "!n:!w,!e hello,!o;~2500;!N go 1;!w" --show none'; clean
	has '^--- vCPC 1: no network'; has '^--- vCPC 1: connection refused'; done_; fi

next "given the network: bytes go from the client through the hypervisor to N, and N's answer comes back"
if [ $blnRun -eq 1 ]; then boot '--wait 400 --script "!n:!w,!e hello there;~2500;!N net 1 on;!N go 1;!w" --show none'; clean
	has '^--- vCPC 1: N answered: ereht olleh'; done_; fi

next "the network taken back: the client has none again"
if [ $blnRun -eq 1 ]; then boot '--wait 400 --script "!n:!w,!e hello;~2500;!N net 1 on;!N net 1 off;!N go 1;!w" --show none'; clean
	has '^--- node: the network is taken from vCPC 1'; has '^--- vCPC 1: no network'; done_; fi

next "a duplicate has the network, a like version has not, and a connection is its opener's alone"
if [ $blnRun -eq 1 ]; then boot '--wait 400 --script "!n:!w,!o,!u,!d,!u,~1500,!e abc;~2500;!N net 1 on;!N like 1;~2500;!N go 1;!w;!N go 1.2C;!w;!N go 1.1L;!w" --show none'; clean
	has '^--- vCPC 1: connection open'; has '^--- vCPC 1: N answered: cba'; has '^--- vCPC 1\.2C: bytes on the kept connection refused'; has '^--- vCPC 1\.2C: N answered: cba'
	has '^--- vCPC 1\.1L: connection refused'; has '^--- vCPC 1\.1L: no network'
	if [ "$(grep -ac -- '^--- vCPC 1: bytes on the kept connection taken' "$strOut")" != 2 ]; then blnOk=0; strWhy="$strWhy
     the opener's own two sends on its connection were not both taken"; fi
	done_; fi

next "N is served only its own calls, and a client is refused N's"
if [ $blnRun -eq 1 ]; then boot '--wait 400 --script "!n:!w,!e !c,!q;~2500;!N net 1 on;!N go 1;!w" --show none'; clean
	has '^--- vCPC 1: N answered: every one refused'; has "^--- vCPC 1: N's own calls refused"; done_; fi

next "N's port list: the one port on it can be written"
if [ $blnRun -eq 1 ]; then boot '--wait 400 --script "!n:!w,!e !p;~2500;!N net 1 on;!N go 1;!w" --show none'; clean
	has '^--- vCPC 1: N answered: port written'; hasnt 'stopped N'; done_; fi

# the walls round N: N breaks one rule; the hypervisor must stop it, and the vCPCs must carry on with no network.
# Where N reaches outside its segment, Bochs stops it at the segment (fault 13); QEMU does not check
# segment limits, and there the page tables stop it (fault 14 at the address): both walls are seen.
nrule()
{
	next "$2"
	if [ $blnRun -eq 1 ]
	then
		boot "--wait 400 --script \"!n:!w,!e !x$1,!e again;~2500;!N net 1 on;!N go 1;!w;!i\" --show none"
		if [ "$strHow" = qemu ]; then has "stopped N\\. : fault $4"; else has "stopped N\\. : fault $3"; fi
		hasnt 'NOT stopped'; has '^--- vCPC 1: no network'; has '^--- vCPC 0: 0 keys'; has 'the control vCPC has ended \(stopped for a fault: 1; its own exit code: 0\)'
		done_
	fi
}
nrule 1 "N reading the hypervisor is stopped" '13 at' '14 touching linear 0x00100000'
nrule 2 "N reading M is stopped" '13 at' '14 touching linear 0x40200000'
nrule 3 "N reading an environment's RAM is stopped" '13 at' '14 touching linear 0x90000000'
nrule 4 "N reading a hardware port that is not on its list is stopped" '13 at' '13 at'
nrule 5 "N turning interrupts off is stopped" '13 at' '13 at'
nrule 6 "N calling M's gate is stopped" '13 at' '13 at'
nrule 7 "N writing to its own code is stopped (page fault there)" '14 touching linear 0x30100000' '14 touching linear 0x30100000'

# ---- typed keys (QEMU: keys are sent in while it runs)
qemukeys()
{
	timeout 90 qemu-system-i386 -kernel build/kernel.elf -initrd build/sys.img -append "vcpc $1" \
	    -display none -serial stdio -no-reboot -net none -m 128 -device isa-debug-exit,iobase=0xf4,iosize=0x04 2>/dev/null | sed 's/\r$//' | sed 's/\x1b\[[0-9;?]*[A-Za-z]/\n/g' > "$strOut"
	intBoot=0
}

next "the person at the console gives a client the network and takes it back (Control + \\ on the serial line; QEMU)"
if [ $blnRun -eq 1 ]
then
	( sleep 6; printf '\034'; sleep 5; printf '\034'; sleep 9 ) | qemukeys "$strBase --wait 300 --script \"!n:!w,!e one,~5000,!e two,~5000,!e three;~1500;!N go 1;!w\" --show none"
	strSeen="$(grep -a -- '^--- vCPC 1: ' "$strOut" | sed 's/^--- vCPC 1: //' | tr '\n' '/')"
	if [ "$strSeen" != "no network/N answered: owt/no network/" ]; then blnOk=0; strWhy="
     seen: $strSeen (wanted: no network/N answered: owt/no network/)"; fi
	has '^\[H\] the network is given to 1\.'; has '^\[H\] the network is taken from 1\.'
	done_
fi

next "the serial console: NODE typed at the control vCPC, the console to a client, Esc twice back, Control + T then Q ends the node (QEMU)"
if [ $blnRun -eq 1 ]
then
	( sleep 4; printf 'node new\r'; sleep 3; printf 'node go 1\r'; sleep 3; printf 'node\r'; sleep 3; printf '\033\033'; sleep 2; printf 'node\r'; sleep 3; printf '\024q'; sleep 2 ) | qemukeys ""
	has 'vCPC 1 started'; has 'NODE: refused - this is vCPC 1, and only the control vCPC \(0\) may ask'; has '0 +control +- +here'; has '^\[H\] the control vCPC has ended$'
	done_
fi

next "a single Esc still reaches the vCPC; an arrow key from a terminal is not taken for Esc twice (QEMU)"
if [ $blnRun -eq 1 ]
then
	( sleep 4; printf 'node new\r'; sleep 3; printf 'node go 1\r'; sleep 3; printf '\033'; sleep 1; printf '\033[A'; sleep 1; printf '\033[A'; sleep 1; printf 'node\r'; sleep 3; printf '\033\033'; sleep 2; printf '\024q'; sleep 2 ) | qemukeys ""
	has 'NODE: refused - this is vCPC 1'; hasnt '0 +control +- +here'; has '^\[H\] the control vCPC has ended$'
	done_
fi

next "the control vCPC stopped for a fault is started again, and its client is still there (QEMU)"
if [ $blnRun -eq 1 ]
then
	( sleep 14; printf 'node\r'; sleep 4; printf '\024q'; sleep 2 ) | qemukeys "$strBase --wait 600 --script \"!N new;~2000;!x1\" --show none"
	has 'stopped 0\. : fault 14 touching linear 0x50800000'; has '^\[H\] the control vCPC was stopped and has been started again'; has '^1 +client'; has '0 +control +- +here'
	has 'the control vCPC has ended \(stopped for a fault: 1; its own exit code: 0\)'
	done_
fi

next "the PC keyboard and text screen: NODE typed, the console to a client, Esc twice back (QEMU)"
if [ $blnRun -eq 1 ]
then
	strDir="$(mktemp -d)"
	typekeys() { for strKey in "$@"; do echo "sendkey $strKey"; sleep 0.2; done; }
	(
		sleep 4
		typekeys n o d e spc n e w ret; sleep 3
		typekeys n o d e spc g o spc 1 ret; sleep 3
		typekeys n o d e ret; sleep 3; echo "pmemsave 0xb8000 4000 \"$strDir/one.bin\""
		typekeys esc esc; sleep 2
		typekeys n o d e ret; sleep 3; echo "pmemsave 0xb8000 4000 \"$strDir/two.bin\""
		sleep 1; echo quit
	) | timeout 90 qemu-system-i386 -kernel build/kernel.elf -initrd build/sys.img -append "vcpc" \
	    -display none -monitor stdio -serial file:"$strDir/serial.txt" -no-reboot -net none -m 128 >/dev/null 2>&1
	for strShot in one two
	do
		node -e 'var b = require("fs").readFileSync(process.argv[1]); var o = ""; for (var r = 0; r < 25; r++) { var l = ""; for (var c = 0; c < 80; c++) { var v = b[(r * 80 + c) * 2]; l += (v >= 32 && v < 127) ? String.fromCharCode(v) : " "; } o += l.replace(/ +$/, "") + "\n"; } process.stdout.write(o);' "$strDir/$strShot.bin" > "$strDir/$strShot.txt" 2>/dev/null
	done
	cat "$strDir/one.txt" "$strDir/two.txt" > "$strOut" 2>/dev/null
	intBoot=0
	for strPair in 'one:^NODE: refused - this is vCPC 1' 'two:^0 +control +- +here' 'two:^1 +client'
	do
		if ! grep -aEq -- "${strPair#*:}" "$strDir/${strPair%%:*}.txt" 2>/dev/null
		then
			blnOk=0
			strWhy="$strWhy
     screen ${strPair%%:*} lacks: ${strPair#*:}"
		fi
	done
	done_
	find "$strDir" -depth -delete
fi

rm -f "$strOut"
if [ "$intFail" -eq 0 ]
then
	echo "vcpctest ($strHow): $intPass passed - ALL PASS"
else
	echo "vcpctest ($strHow): $intFail failed, $intPass passed"
fi
[ "$intFail" -eq 0 ]
