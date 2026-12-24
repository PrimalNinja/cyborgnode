#!/bin/sh
# cnode run - boot the built image under Bochs and print the test harness.
# Bochs is used because it enforces segment limits (see tools/README.md).
# exit 0 only if every check passed
cd "$(dirname "$0")"
strOut="$(mktemp)"
tools/bochs-boot.sh build/kernel.elf "$strOut"
intCode=$?
cat "$strOut"
rm -f "$strOut"
exit $intCode
