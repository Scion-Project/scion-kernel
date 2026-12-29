#!/bin/sh
# SPDX-License-Identifier: MIT-0
# Which of the S9 sensor hub's log records reach the console (drivers/input/ssp/hub/hakios.ssp_logmask.h, hakios.ssp.c goes
# through it) on this machine: tools/ssp_logmask_test.c built against it under the address and undefined-behaviour
# sanitizers, and run; then broken copies of the header, each of which must fail.
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
flags="-O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all"
cc $flags tools/ssp_logmask_test.c -o "$tmp/ssp_logmask_test"
"$tmp/ssp_logmask_test"

# broken on purpose: name|sed expression on the header
h=drivers/input/ssp/hub/hakios.ssp_logmask.h
mkdir -p "$tmp/$(dirname "$h")" "$tmp/tools"
cp tools/ssp_logmask_test.c "$tmp/tools/"
n=0
while IFS='|' read -r name expr; do
	[ -n "$name" ] || continue
	sed "$expr" "$h" > "$tmp/$h"
	if cmp -s "$h" "$tmp/$h"; then
		echo "ssp-logmask: the broken variant '$name' changed nothing" >&2
		exit 1
	fi
	cc $flags "$tmp/tools/ssp_logmask_test.c" -o "$tmp/broken"
	if timeout 60 "$tmp/broken" > "$tmp/out" 2>&1; then
		echo "ssp-logmask: the broken variant '$name' passed" >&2
		exit 1
	fi
	n=$((n + 1))
done <<'BROKEN'
the text printed while the engine is used|s/if (m->gnss_used \&\& !m->print_all) {/if (m->gnss_used \&\& m->print_all) {/
the boot-arg ignored|s/if (m->gnss_used \&\& !m->print_all) {/if (m->gnss_used) {/
the text held back before any use|s/if (m->gnss_used \&\& !m->print_all) {/if (!m->print_all) {/
every held record says so|s/if (h != 1u \&\& h % SLM_EVERY != 0u) {/if (h == 0u) {/
the first held record says nothing|s/if (h != 1u \&\& h % SLM_EVERY != 0u) {/if (h % SLM_EVERY != 0u) {/
the count not kept|s/h = ++m->held;/h = m->held + 1u;/
the count written backwards|s/while (j > 0 \&\& k + 1 < outsz) {/for (size_t q = 0; q < j \&\& k + 1 < outsz; q++) { out[k++] = num[q]; } j = 0; while (j > 0) {/
the end of out ignored|s/k + 1 < outsz; i++) {/k < outsz; i++) {/
the line not terminated|s/^\tout\[k\] = 0;$/\tif (k < 3) out[k] = 0;/
non-printing bytes passed through|s/d\[i\] >= 0x20 \&\& d\[i\] < 0x7f ? (char)d\[i\] : '.'/(char)d[i]/
BROKEN
echo "ssp-logmask: all passed ($n broken variants failed)"
