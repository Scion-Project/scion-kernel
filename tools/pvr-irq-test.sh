#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The interrupt of a PowerVR core's firmware (drivers/gpu/pvr/interrupt/hakios.pvr_irq.h) on this machine:
# tools/pvr_irq_test.c under the address and undefined-behaviour sanitizers, then against copies of the header with one
# mistake in each: every one has to fail.
# usage: tools/pvr-irq-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/pvr_irq_test.c -o "$2"
}
build drivers/gpu/pvr/interrupt "$tmp/test"
"$tmp/test"

n=0
mistake() {     # mistake <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	python3 - drivers/gpu/pvr/interrupt/hakios.pvr_irq.h "$tmp/m$n/hakios.pvr_irq.h" "$1" "$2" <<'PY'
import sys
path, to, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("pvr-irq-test: the line of a mistake is not there exactly once: " + was)
open(to, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 20 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "pvr-irq-test: NOT CAUGHT: $3" >&2
		exit 1
	fi
	echo "pvr-irq-test: caught: $3"
}
mistake '#define PVR_CR_IRQ_CLEAR        0x0be0u' '#define PVR_CR_IRQ_CLEAR        0x0bd8u' 'the wrong register written'
mistake ' & PVR_IRQ_ANY;' ';' 'bits that are not ours taken for reasons'
mistake 'PVR_CR_IRQ_CLEAR, why);' 'PVR_CR_IRQ_CLEAR, PVR_IRQ_ANY);' 'a reason taken back that was never seen'
mistake '	io->wr32(io->ctx, PVR_CR_IRQ_CLEAR, why);
' '' 'a line that never goes down'
mistake '	(void)io->rd32(io->ctx, PVR_CR_IRQ_STATUS);     /* the write' '	/* the write' 'the end of the interrupt ahead of the clear'
mistake '	irq->strays = 0;
' '' 'strays counted over a whole life'
mistake 'PVR_IRQ_NOTHING : PVR_IRQ_GIVE_UP;' 'PVR_IRQ_NOTHING : PVR_IRQ_NOTHING;' 'a line up for nothing borne with for ever'
mistake '	__atomic_add_fetch(&irq->wakes, 1, __ATOMIC_RELEASE);
' '' 'a waiter told nothing'
mistake 'wakes != irq->seen;' 'wakes > irq->seen;' 'one lost when the count goes round'
mistake '	irq->seen = wakes;
' '' 'a waiter that never sleeps again'
echo "pvr-irq-test: $n mistakes, all caught"
