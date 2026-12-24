#!/bin/sh
# cnode - build the CyborgOS commands that are cnode's own (src/cyb/*.bas, NTC BASIC) into
# build/cyb/: for each NAME.bas a NAME.CYB, with its NAME.ASM and NAME.sym beside it.
# usage: tools/mkcyb.sh <NTC folder> [sjasmplus]
#   <NTC folder>  an NTC BASIC checkout (its test/cli.js is the compiler; node must be able to
#                 find acorn: npm install in its test/ folder, or NODE_PATH)
#   [sjasmplus]   the assembler (default: sjasmplus on the PATH, or $NTC_SJASM)
# The commands are built for NTC's cyborgos platform, as CyborgOS's own are.
# tools/mksys.js --add puts them in build/sys.img beside CyborgOS's files.
cd "$(dirname "$0")/.."
strNtc="$1"
strAsm="${2:-${NTC_SJASM:-sjasmplus}}"
if [ ! -f "$strNtc/test/cli.js" ]
then
	echo "usage: tools/mkcyb.sh <NTC folder> [sjasmplus]"
	exit 1
fi
strNtc="$(cd "$strNtc" && pwd)"
strRoot="$(pwd)"
mkdir -p build/cyb
intFail=0
for strSource in src/cyb/*.bas
do
	strName="$(basename "$strSource" .bas)"
	if (cd "$strNtc/test" && node cli.js "$strRoot/$strSource" --platform=cyborgos --amsdos="$strName" > "$strRoot/build/cyb/$strName.ASM" 2> "$strRoot/build/cyb/$strName.err") \
		&& ! grep -q "^ERR" "build/cyb/$strName.err" \
		&& (cd build/cyb && "$strAsm" --nologo --msg=err --sym="$strName.sym" "$strName.ASM" > /dev/null)
	then
		# (NTC names the file it saves NAME.BIN; a CyborgOS command is NAME.CYB)
		[ -f "build/cyb/$strName.BIN" ] && mv "build/cyb/$strName.BIN" "build/cyb/$strName.CYB"
		rm -f "build/cyb/$strName.err"
		ls -l "build/cyb/$strName.CYB"
	else
		echo "$strName failed:"
		cat "build/cyb/$strName.err"
		intFail=1
	fi
done
exit $intFail
