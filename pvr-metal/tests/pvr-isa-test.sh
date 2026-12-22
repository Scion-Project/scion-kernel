#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The instructions of the Pixel 10's GPU (pvr-metal/compiler/isa) on this machine, under the address and
# undefined-behaviour sanitizers; then with one mistake at a time, each of which has to be caught.
# usage: pvr-metal/tests/pvr-isa-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <source dir> <output>
	cc -std=c11 -O1 -g -Wall -Wextra -Werror -Wno-missing-field-initializers -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" -I tests \
		tests/pvr_isa_test.c "$1/pvr_isa.c" "$1/pvr_isa_tables.c" -o "$2"
}
build compiler/isa "$tmp/pvr_isa_test"
"$tmp/pvr_isa_test"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp compiler/isa/*.[ch] "$tmp/m$n/"
	python3 - "$tmp/m$n/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) < 1:
    sys.exit("pvr-isa-test: the line of a mistake is not there: " + was)
open(path, "w").write(text.replace(was, bad, 1))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "pvr-isa-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "pvr-isa-test: caught: $4"
}
mistake pvr_isa.c 'v == NULL || (v->room != PVR_NO_INDEX && (in->field[v->field + 1u] & ~all_ones(v->room)) != 0)' 'v == NULL' 'a register its bank does not have'
mistake pvr_isa.c 'if ((in->field[f->field] & ~all_ones(f->width)) != 0) {' 'if (0) {' 'a number too large for its field'
mistake pvr_isa.c 'if (in->field[f] != 0 && !pvr_isa_has(in->kind, (enum pvr_field)f)) {' 'if (0) {' 'a field of another kind passed over'
mistake pvr_isa.c 'all[n - 1] == k->left_out[n - 1]' 'all[n - 1] == 0' 'words left out that are not what is assumed'
mistake pvr_isa.c '& looked_at[w] & ~index[w]' '& looked_at[w]' 'a register taken for another bank'
mistake pvr_isa.c 'while (length <= n && length' 'while (length' 'words read behind the end'
mistake pvr_isa.c 'known && pvr_isa_encode(&in, again) == length && memcmp(again, words, length * sizeof(again[0])) == 0' 'known && pvr_isa_encode(&in, again) != 0' 'bits of no field passed over'
python3 - "$tmp" <<'PY'
# every number and every value in the tables, each wrong once
import re, subprocess, sys, shutil, concurrent.futures, os
tmp = sys.argv[1]
text = open("compiler/isa/pvr_isa_tables.c").read()
rows = [m for m in re.finditer(r"\t\{ PVR_\w+, \d+, .*\},\n", text)]
def one(i):
    row = rows[i].group(0)
    if re.match(r"\t\{ PVR_\w+, \d+, \w+, \{", row):
        bad = re.sub(r"(\{ PVR_\w+, \d+, \w+, \{ )(\w+)", lambda m: m.group(1) + "0x%xu" % (int(m.group(2), 0) ^ 0x400), row)
    else:
        bad = re.sub(r"(\{ PVR_\w+, \d+, \{ )(\d+)", lambda m: m.group(1) + str(int(m.group(2)) ^ 1), row)
    if bad == row:
        return row + " (not changed)"
    d = "%s/t%d" % (tmp, i)
    os.mkdir(d)
    open(d + "/pvr_isa_tables.c", "w").write(text[:rows[i].start()] + bad + text[rows[i].end():])
    subprocess.run(["cc", "-std=c11", "-O1", "-Icompiler/isa", "-Itests", "tests/pvr_isa_test.c", "compiler/isa/pvr_isa.c",
        d + "/pvr_isa_tables.c", "-o", d + "/test"], check=True)
    r = subprocess.run([d + "/test"], stdout=subprocess.DEVNULL).returncode
    shutil.rmtree(d)
    return None if r else row
with concurrent.futures.ThreadPoolExecutor(os.cpu_count()) as pool:
    missed = [r for r in pool.map(one, range(len(rows))) if r]
if missed:
    sys.exit("pvr-isa-test: NOT CAUGHT in the tables: " + "".join(missed))
print("pvr-isa-test: caught: a mistake in each of the %d rows of the tables" % len(rows))
PY
echo "pvr-isa-test: $n mistakes in the code, all caught"
