#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The DesignWare serial port (drivers/soc/uart/hakios.dw_uart.h, hakios.dw_uart_regs.h), on this machine: tools/dw_uart_test.c
# built against them under the address and undefined-behaviour sanitizers and run against a model of the block (tools/dw_uart_model.h). Then the same
# test against copies with one mistake in each: every one has to fail, or the test would not have caught that mistake.
# usage: tools/dw-uart-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
D=drivers/soc/uart
build() {       # build <include dir> <output> <more>
	cc -O1 -g -Wall -Wextra -Werror $3 -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" -I tools tools/dw_uart_test.c -o "$2"
}
build $D "$tmp/test"
"$tmp/test"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp $D/*.h "$tmp/m$n/"
	python3 - "$tmp/m$n/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("dw-uart-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test" "-Wno-unused-parameter -Wno-unused-variable -Wno-unused-but-set-variable"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "dw-uart-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "dw-uart-test: caught: $4"
}
U=hakios.dw_uart.h
R=hakios.dw_uart_regs.h
mistake $U '(scaled + bit / 2) / bit' 'scaled / bit' 'the divisor cut off instead of rounded'
mistake $U 'off * 50 <= bit' 'off * 20 <= bit' 'a rate five per cent off taken'
mistake $U ' || divisor >> fraction_bits > 0xffff' '' 'a divisor that does not fit its register'
mistake $U 'fraction_bits > 8) {
		return 0;' 'fraction_bits > 31) {
		return 0;' 'a fraction no block has'
mistake $U 'if (u->rd32(u->ctx, DW_UART_SCRATCH) != v) {' 'if (v == 0) {' 'a port that is not there'
mistake $U '		if ((u->rd32(u->ctx, DW_UART_LCR) & 0xff) == lcr) {' '		if (lcr != 0) {' 'line settings a busy port did not take'
mistake $U '		(void)u->rd32(u->ctx, DW_UART_DATA);
' '		break;
' 'one try alone'
mistake $U 'return "the serial port stays busy";
	}
	/*' '
	}
	/*' 'a port that stays busy used'
mistake $U '	u->wr32(u->ctx, DW_UART_DLF, 0);
' '' 'the fraction left at all ones'
mistake $U 'if (fraction != 0 || u->fraction_bits > 8) {' 'if (u->fraction_bits > 8) {' 'a fraction with a hole'
mistake $U ': DW_UART_FIFO_LEAST;' ': 0;' 'no FIFO where the block does not say'
mistake $U 'DW_UART_IER, whole >> 8' 'DW_UART_IER, whole >> 4' 'the high byte of the divisor'
mistake $U 'divisor & ((1u << u->fraction_bits) - 1)' '0' 'no fraction'
mistake $U 'if (!dw_uart_line(u, DW_UART_LCR_8N1)) {
		return "the serial port stays on its divisor";' 'if (0) {
		return "";' 'the divisor left open'
mistake $U '(flow ? DW_UART_MCR_AFCE : 0)' '0' 'flow control asked for and not set'
mistake $U 'DW_UART_MCR_RTS | (flow' '(flow' 'RTS not held'
mistake $U 'DW_UART_MCR_LOOP)) != mcr' 'DW_UART_MCR_LOOP)) == 0' 'a port without flow control taken for one with'
mistake $U 'if (lsr & DW_UART_LSR_ERRORS) {
		u->errors++;' 'if (0) {
		u->errors++;' 'a lost byte not counted'
mistake $U 'if (lsr & DW_UART_LSR_ERRORS) {
			u->errors++; ' 'if (0) {
			u->errors++; ' 'an error seen while sending not counted'
mistake $U 'room = u->fifo;' 'room = u->fifo + 1;' 'one byte more than the FIFO holds'
mistake $U '		if (waited >= timeout_us) {' '		if (waited > 40 * timeout_us) {' 'waiting on when the other side does not let it send'
mistake $U 'DW_UART_MCR_LOOP | DW_UART_MCR_RTS);' 'DW_UART_MCR_RTS);' 'the loop never closed: the pattern at the pads'
mistake $U '	u->wr32(u->ctx, DW_UART_MCR, mcr);
	return why;' '	(void)mcr;
	return why;' 'the loop left closed'
mistake $U 'if (c != pattern[i] ||' 'if (' 'a deaf port'
mistake $R 'DW_UART_MSR_CTS       (1u << 4)' 'DW_UART_MSR_CTS       (1u << 5)' "another line taken for CTS"
mistake $R 'DW_UART_LSR_IDLE      (1u << 6)' 'DW_UART_LSR_IDLE      (1u << 0)' 'the last bit not waited for'
mistake $R '#define DW_UART_DLF             0xc0' '#define DW_UART_DLF             0xc4' "the fraction's register"
mistake $R '>> 16 & 0xffu' '>> 20 & 0xffu' "the FIFOs' size"
echo "dw-uart-test: all $n mistakes caught"
