#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The DesignWare SPI master as this kernel drives it (drivers/soc/spi/hakios.dw_ssi.h; what the Pixel 10's SPI driver,
# drivers/soc/lga/spi/hakios.lga_spi.c, is made of) on this machine: tools/dw_ssi_test.c built against it under the
# address and undefined-behaviour sanitizers and run against a model of the block. The headers are plain C.
# Then the same test against copies of the headers with one mistake in each: every one has to fail, or the test
# would not have caught that mistake.
# usage: tools/dw-ssi-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/dw_ssi_test.c -o "$2"
}
build drivers/soc/spi "$tmp/dw_ssi_test"
"$tmp/dw_ssi_test"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp drivers/soc/spi/*.h "$tmp/m$n/"
	python3 - "$tmp/m$n/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("dw-ssi-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "dw-ssi-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "dw-ssi-test: caught: $4"
}
mistake hakios.dw_ssi.h 'uint32_t div = (clock_hz + hz - 1) / hz;' 'uint32_t div = clock_hz / hz;' 'a clock faster than was asked for'
mistake hakios.dw_ssi.h 'div = (div + 1) & ~1u;' 'div = div & ~1u;' 'an odd divider rounded down: faster than asked'
mistake hakios.dw_ssi.h 'return div <= 0xfffe ? div : 0;' 'return div;' 'a divider the register does not hold'
mistake hakios.dw_ssi.h 'return depth == 1 || depth == DW_SSI_FIFO_MAX ? 0 : depth;' 'return depth;' 'a block that is not there given a FIFO'
mistake hakios.dw_ssi.h '	s->wr32(s->ctx, DW_SSI_SSIENR, 0);
	s->wr32(s->ctx, DW_SSI_IMR, 0);' '	s->wr32(s->ctx, DW_SSI_IMR, 0);' 'the block configured while still enabled'
mistake hakios.dw_ssi.h '	s->wr32(s->ctx, DW_SSI_IMR, 0);
' '' 'interrupts left unmasked'
mistake hakios.dw_ssi.h 'DW_SSI_DFS32(8) | (m->cpol ? DW_SSI_SCPOL : 0) | (m->cpha ? DW_SSI_SCPH : 0)' 'DW_SSI_DFS32(8) | (m->cpol ? DW_SSI_SCPH : 0) | (m->cpha ? DW_SSI_SCPOL : 0)' 'the clock polarity and phase swapped'
mistake hakios.dw_ssi_regs.h '((((bits) - 1u) & 0x1fu) << 16)' '(((bits) & 0x1fu) << 16)' 'nine-bit frames'
mistake hakios.dw_ssi.h '	s->cs(s->ctx, true);
	s->wr32(s->ctx, DW_SSI_SER, 1);' '	s->wr32(s->ctx, DW_SSI_SER, 1);' 'bytes shifted with no device selected'
mistake hakios.dw_ssi.h 'uint32_t room = s->fifo - (uint32_t)(sent - got);' 'uint32_t room = s->fifo;' 'more bytes on their way than the receive FIFO holds'
mistake hakios.dw_ssi.h 's->wr32(s->ctx, DW_SSI_DR, tx != NULL ? tx[sent] : 0);' 's->wr32(s->ctx, DW_SSI_DR, tx != NULL ? tx[sent] : 0xff);' 'ones sent when there is nothing to send'
mistake hakios.dw_ssi.h '		if (s->rd32(s->ctx, DW_SSI_RISR) & DW_SSI_RISR_RXO) {' '		if (0) {' 'a lost byte not noticed'
mistake hakios.dw_ssi.h '		} else if (++idle > DW_SSI_IDLE_POLLS) {' '		} else if (++idle > DW_SSI_IDLE_POLLS * 3u) {' 'a block that never shifts waited for three times as long'
mistake hakios.dw_ssi.h '		if (idle > DW_SSI_IDLE_POLLS) {
			why = "the SPI block stayed busy";' '		if (idle > DW_SSI_IDLE_POLLS) {
			why = NULL;' 'a block that stays busy counted as done'
mistake hakios.dw_ssi.h '	s->wr32(s->ctx, DW_SSI_SER, 0);
	s->cs(s->ctx, false);
	s->wr32(s->ctx, DW_SSI_SSIENR, 0);
	return why;' '	s->wr32(s->ctx, DW_SSI_SER, 0);
	s->wr32(s->ctx, DW_SSI_SSIENR, 0);
	return why;' 'the device left selected'
echo "dw-ssi-test: $n mistakes, all caught"
