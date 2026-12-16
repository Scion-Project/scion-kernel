#!/usr/bin/env bash
# The differential test of run.sh, for macho-lse.py (the rewrite of the Mach-O files outside the shared cache): the same 1520
# single-instruction cases and the 8-thread stress, but the test program is linked with a large header pad and rewritten
# by macho-lse.py the way a root's daemons are (thunks and bodies in the zero padding of __TEXT, no pool symbol, the
# data guard on). Needs an Apple Silicon Mac (LSE and LL/SC both run there). The rewritten binary must print what the
# original prints, except the documented Rs == Rn lines (ASLR'd pointer bits), and verify / restore must round-trip.
#   tools/ios27/lse/test/run-macho.sh [STRESS 0|1, default 1]      output in build/lse-test-macho/
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=$HERE/../../../../build/lse-test-macho
mkdir -p "$OUT"; cd "$OUT"
PY=${PY:-python3}
"$PY" -I "$HERE/gen-test.py" .
clang -O1 -o lsetest -I. "$HERE/driver.c" lsetest.s -lpthread -Wl,-headerpad,0x100000
mkdir -p root; cp lsetest root/lsetest-rw; rm -f rw.log
"$PY" -I "$HERE/../macho-lse.py" root "$PWD/root" --log rw.log | tail -1
"$PY" -I "$HERE/../macho-lse.py" verify "$PWD/root" --log rw.log
codesign -f -s - root/lsetest-rw 2>&1 | tail -1
( time ./lsetest "${1:-1}" > out-orig.txt ) 2>&1 | grep real
( time root/lsetest-rw "${1:-1}" > out-rw.txt ) 2>&1 | grep real
wc -l out-orig.txt out-rw.txt; grep STRESS out-orig.txt out-rw.txt || true
diff <(grep -v STRESS out-orig.txt) <(grep -v STRESS out-rw.txt) > diff.txt || true
echo "diff lines: $(grep -c '^<' diff.txt)"; head -6 diff.txt
cp root/lsetest-rw restored; mkdir -p rroot; mv restored rroot/lsetest-rw
"$PY" -I "$HERE/../macho-lse.py" restore "$PWD/rroot" --log rw.log
