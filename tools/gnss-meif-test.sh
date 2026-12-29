#!/bin/sh
# SPDX-License-Identifier: MIT-0
# drivers/input/ssp/sensors/hakios.gnss_meif.h (shub_gnss_probe=1: the one question the kernel asks the Galaxy S9's GNSS engine,
# its framing, and the reading of the answer) with tools/gnss_meif_test.c built against it under the address and
# undefined-behaviour sanitizers, and run. The header is plain C.
#
# Then the test is tested: each line of the list below is one deliberate fault (a sed expression) put into a copy of the
# header; the test built against that copy has to FAIL. A fault that passes means the test does not look at that rule.
# usage: tools/gnss-meif-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
h=drivers/input/ssp/sensors/hakios.gnss_meif.h
flags="-O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all"
cc $flags -I drivers/input/ssp/sensors tools/gnss_meif_test.c -o "$tmp/gnss_meif_test"
"$tmp/gnss_meif_test"

n=0
while IFS='|' read -r what expr; do
	[ -n "$what" ] || continue
	n=$((n + 1))
	mkdir -p "$tmp/m$n"
	sed -e "$expr" "$h" > "$tmp/m$n/hakios.gnss_meif.h"
	if cmp -s "$h" "$tmp/m$n/hakios.gnss_meif.h"; then
		echo "gnss-meif-test: fault $n ($what) changed nothing: its sed expression no longer matches the header" >&2
		exit 1
	fi
	if cc $flags -I "$tmp/m$n" tools/gnss_meif_test.c -o "$tmp/m$n/t" 2> "$tmp/m$n/cc.log" &&
	    timeout 60 "$tmp/m$n/t" > "$tmp/m$n/run.log" 2>&1; then
		echo "gnss-meif-test: fault $n ($what) PASSED the test: the test misses it" >&2
		exit 1
	fi
done <<'FAULTS'
the question asks for RESET, not for the state|s/static const uint8_t ask\[2\] = { GNSS_STATE_REQ_CURRENT, 0 };/static const uint8_t ask[2] = { GNSS_STATE_RESET, 0 };/
the length counts the sum too|s/msg\[2\] = (uint8_t)n;/msg[2] = (uint8_t)(n + 2);/
an A5 of the message is not doubled|s/k += msg\[i\] == 0xA5 ? 2 : 1;/k += 1;/
the frame ends with A5 93|s/out\[k++\] = 0x68;/out[k++] = 0x93;/
the RPC's length field counts itself|s/out\[0\] = (uint8_t)n;/out[0] = (uint8_t)(n + 2);/
an odd payload is framed|s/if ((plen \& 1) != 0 || n + 2 > sizeof(msg)) {/if (n + 2 > sizeof(msg)) {/
the sum is not checked|s/if (sum != gnss_le16(m + len)) {/if (0) {/
the length is not checked|s/if (len != n - 2) {/if (0) {/
a doubled A5 ends the message|s/if (c == 0xA5) {                \/\* a doubled A5: one A5 of the message \*\//if (0) {/
a message too long is handed on cut|s/if (rx->over) {/if (0) {/
the states are read one field late|s/p->old_state = gnss_le16(m.payload);/p->old_state = gnss_le16(m.payload + 2);/
a STATE_REPORT too short for two states counts as an answer|s/} else if (m.id == GNSS_MEIF_STATE_REPORT \&\& m.plen >= 4) {/} else if (m.plen >= 4 || m.id == GNSS_MEIF_STATE_REPORT) {/
a lying RPC length is believed|s/if (n > len - 2) {/if (0) {/
an assert is ignored|s/if (id == GNSS_RPC_ASSERT) {/if (0) {/
a final result is overwritten|s/if (p->result != GNSS_PROBE_WAITING) {/if (0) {/
FAULTS
echo "gnss-meif-test: $n deliberate faults in the header, each caught"
