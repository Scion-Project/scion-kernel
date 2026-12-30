#!/bin/sh
# SPDX-License-Identifier: MIT-0
# What every Samsung modem's driver here shares (drivers/modem/sipc/hakios.sipc5.h a SIPC5 frame, hakios.sipc_ctl.h the
# control message's words, hakios.sipc_mem.h the shared memory's first words and its byte queues) on this machine: tools/modem/sipc_test.c built against them under
# the address and undefined-behaviour sanitizers and run. The headers are plain C.
# Then the same test against copies of the headers with one mistake in each: every one has to fail, or the test
# would not have caught that mistake.
# usage: tools/modem/sipc-test.sh
set -e
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/modem/sipc_test.c -o "$2"
}
build drivers/modem/sipc "$tmp/sipc_test"
"$tmp/sipc_test"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp drivers/modem/sipc/*.h "$tmp/m$n/"
	python3 - "$tmp/m$n/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("sipc-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "sipc-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "sipc-test: caught: $4"
}
mistake hakios.sipc5.h '((f[0] & 3) == 3 ? 5 : 6)' '((f[0] & 3) == 3 ? 6 : 5)' 'a multi-frame header read as a long one'
mistake hakios.sipc5.h ' | (uint32_t)f[5] << 24 :' ' :' 'the 32-bit length without its top byte'
mistake hakios.sipc5.h 'frame[7] = 0;' 'frame[7] = seq;' 'a control frame whose reserved byte is not zero'
mistake hakios.sipc5.h 'frame[9] = id;' 'frame[9] = (uint8_t)(id + 1);' 'a file answer with another request id'
mistake hakios.sipc5.h 'frame[0] = 0xfc;' 'frame[0] = 0xf8;' 'a boot frame with the ordinary marker'
mistake hakios.sipc5.h '&& frame[1] == SIPC5_CH_BOOT;' ';' 'any channel taken for the boot loader'
mistake hakios.sipc_ctl.h '#define SIPC_CMD_PHONE_START    0x08' '#define SIPC_CMD_PHONE_START    0x09' 'the modem taken for crashed when it is ready'
mistake hakios.sipc_ctl.h '#define SIPC_CTL_RAW            0x01' '#define SIPC_CTL_RAW            0x02' 'the wrong queue looked at'
mistake hakios.sipc_mem.h 'return q->size != 0 && *head < q->size && *tail < q->size;' 'return q->size != 0 && *head <= q->size && *tail < q->size;' 'a head one past the buffer followed'
mistake hakios.sipc_mem.h 'return q->size != 0 && *head < q->size && *tail < q->size;' 'return q->size != 0 && *head < q->size;' 'a tail outside the buffer followed'
mistake hakios.sipc_mem.h 'n >= q->size - sipc_q_used(q, head, tail)' 'n > q->size - sipc_q_used(q, head, tail)' 'a queue filled to its last byte'
mistake hakios.sipc_mem.h 'q->buf + (head + i) % q->size) = data[i];' 'q->buf + head + i) = data[i];' 'a write running past the end of the buffer'
mistake hakios.sipc_mem.h 'q->buf + (tail + i) % q->size);' 'q->buf + tail + i);' 'a read running past the end of the buffer'
mistake hakios.sipc_mem.h '	if (sync != NULL) {
		sync();
	}
	sipc_mem_wr32(q->mem, q->head, (head + n) % q->size);' '	sipc_mem_wr32(q->mem, q->head, (head + n) % q->size);
	if (sync != NULL) {
		sync();
	}' 'the head moved before the barrier'
mistake hakios.sipc_mem.h '(tail + (all ? have : n)) % q->size' '(tail + (!all ? have : n)) % q->size' 'everything taken when only some was asked for, and the other way round'
mistake hakios.sipc_mem.h '(tail + (all ? have : n)) % q->size' 'tail + (all ? have : n)' 'a tail left past the end of the buffer'
mistake hakios.sipc_mem.h '(have = sipc_q_used(q, head, tail)) < n || n == 0' '(have = sipc_q_used(q, head, tail)) < n - 1 || n == 0' 'a byte read that was never written'
mistake hakios.sipc_mem.h '#define SIPC_MEM_RAW_TX_TAIL    28' '#define SIPC_MEM_RAW_TX_TAIL    24' 'the tail word on top of the head word'
echo "sipc-test: $n mistakes, all caught"
