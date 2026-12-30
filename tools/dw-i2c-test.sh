#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The DesignWare I2C master as this kernel drives it (drivers/soc/i2c/hakios.dw_i2c.h; what the Pixel 10's I2C driver,
# drivers/soc/lga/i2c/hakios.lga_i2c.c, is made of) on this machine: tools/dw_i2c_test.c built against it under the
# address and undefined-behaviour sanitizers and run against a model of the block and a device (tools/dw_i2c_model.h). The headers are plain C.
# Then the same test against copies of the headers with one mistake in each: every one has to fail, or the test
# would not have caught that mistake.
# usage: tools/dw-i2c-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" -I tools tools/dw_i2c_test.c -o "$2"
}
build drivers/soc/i2c "$tmp/dw_i2c_test"
"$tmp/dw_i2c_test"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp drivers/soc/i2c/*.h "$tmp/m$n/"
	python3 - "$tmp/m$n/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("dw-i2c-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "dw-i2c-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "dw-i2c-test: caught: $4"
}
H=hakios.dw_i2c.h
mistake $H 'return addr >= 0x08 && addr <= 0x77;' 'return addr <= 0x77;' 'a reserved address sent to'
mistake $H 'return addr >= 0x08 && addr <= 0x77;' 'return addr >= 0x08 && addr <= 0x7f;' 'the ten-bit prefix sent to'
mistake $H 'if (clock_hz == 0 || hz == 0 || hz > DW_I2C_FAST_HZ) {' 'if (clock_hz == 0 || hz == 0) {' 'a speed above fast mode made'
mistake $H 'uint64_t period = ((uint64_t)clock_hz + hz - 1) / hz;' 'uint64_t period = (uint64_t)clock_hz / hz;' 'a clock faster than was asked for'
mistake $H 'c->fast = hz > DW_I2C_STANDARD_HZ;' 'c->fast = hz >= DW_I2C_STANDARD_HZ;' 'fast mode at 100 kHz'
mistake $H 'uint64_t high = period * (c->fast ? 40 : 46) / 100;' 'uint64_t high = period * (c->fast ? 50 : 46) / 100;' 'the clock low for too short a time in fast mode'
mistake $H 'uint64_t high = period * (c->fast ? 40 : 46) / 100;' 'uint64_t high = period * (c->fast ? 40 : 36) / 100;' 'the clock high for too short a time in standard mode'
mistake $H 'c->hcnt = (uint32_t)(high - spike - 7);' 'c->hcnt = (uint32_t)(high);' 'what the block adds to the high time forgotten: slower than need be'
mistake $H 'c->hcnt = (uint32_t)(high - spike - 7);' 'c->hcnt = (uint32_t)(high - spike - 7 - spike);' 'the high time cut short'
mistake $H 'c->lcnt = (uint32_t)(low - 1);' 'c->lcnt = (uint32_t)(low - 8);' 'the low time cut short'
mistake $H 'if (high < (uint64_t)spike + 7 + spike + 5 || low < (uint64_t)spike + 7 + 1) {' 'if (0) {' 'counts below what the block accepts'
mistake $H 'if (c->hcnt > 0xffff || c->lcnt > 0xffff) {' 'if (0) {' 'a count the register does not hold'
mistake $H '* DW_I2C_HOLD_NS + 999999999u) / 1000000000u);' '* DW_I2C_HOLD_NS) / 1000000000u);' 'the hold time rounded down: under 300 ns'
mistake hakios.dw_i2c_regs.h '#define   DW_I2C_COMP_TYPE_IS   0x44570140u' '#define   DW_I2C_COMP_TYPE_IS   0u' 'nothing there taken for the block'
mistake $H 's->rx_fifo = ((param >> 8) & 0xff) + 1;
	s->tx_fifo = ((param >> 16) & 0xff) + 1;' 's->tx_fifo = ((param >> 8) & 0xff) + 1;
	s->rx_fifo = ((param >> 16) & 0xff) + 1;' 'the two FIFO depths swapped'
mistake $H '		s->rx_fifo = s->tx_fifo = 0;
		return "the I2C block gives no FIFO depths";' '		return "the I2C block gives no FIFO depths";' 'a block without FIFOs left usable'
mistake $H 'if (s->tx_fifo < 2 || ntx + nrx > s->tx_fifo || nrx > s->rx_fifo) {' 'if (s->tx_fifo < 2 || ntx > s->tx_fifo || nrx > s->rx_fifo) {' 'a message longer than the transmit FIFO'
mistake $H 'if (s->tx_fifo < 2 || ntx + nrx > s->tx_fifo || nrx > s->rx_fifo) {' 'if (s->tx_fifo < 2 || ntx + nrx > s->tx_fifo) {' 'more to read than the receive FIFO holds'
mistake $H '	if (!dw_i2c_off(s)) {
		return "the I2C block did not switch off";
	}
	if (!dw_i2c_clock' '	(void)dw_i2c_off(s);
	if (!dw_i2c_clock' 'a block that stays on set up anyway'
mistake $H '	s->wr32(s->ctx, DW_I2C_INTR_MASK, 0);
' '' 'interrupts left unmasked'
mistake $H '(c.fast ? DW_I2C_CON_FAST : DW_I2C_CON_STANDARD));' '(c.fast ? DW_I2C_CON_STANDARD : DW_I2C_CON_FAST));' 'the two speed modes swapped'
mistake $H 's->wr32(s->ctx, DW_I2C_CON, DW_I2C_CON_MASTER | DW_I2C_CON_NO_SLAVE | DW_I2C_CON_RESTART |' 's->wr32(s->ctx, DW_I2C_CON, DW_I2C_CON_MASTER | DW_I2C_CON_RESTART |' 'the block left a slave too'
mistake $H '	s->wr32(s->ctx, DW_I2C_SDA_HOLD, c.hold);
' '' 'no hold time set'
mistake $H '	s->wr32(s->ctx, DW_I2C_TAR, addr);
	s->wr32(s->ctx, DW_I2C_ENABLE, 1);' '	s->wr32(s->ctx, DW_I2C_ENABLE, 1);
	s->wr32(s->ctx, DW_I2C_TAR, addr);' 'the address written while the block is on'
mistake $H 'tx[i] | (i + 1 == ntx && nrx == 0 ? DW_I2C_CMD_STOP : 0));' 'tx[i] | (i + 1 == ntx ? DW_I2C_CMD_STOP : 0));' 'a stop between the register number and its read'
mistake $H 'tx[i] | (i + 1 == ntx && nrx == 0 ? DW_I2C_CMD_STOP : 0));' 'tx[i]);' 'a write with no stop'
mistake $H '(i + 1 == nrx ? DW_I2C_CMD_STOP : 0));' '(i == 0 ? DW_I2C_CMD_STOP : 0));' 'a stop after the first byte read'
mistake $H 'DW_I2C_CMD_READ | (i == 0 && ntx != 0 ? DW_I2C_CMD_RESTART : 0) |' 'DW_I2C_CMD_READ | DW_I2C_CMD_RESTART |' 'a repeated start before every byte read'
mistake $H '		if (raw & DW_I2C_INTR_TX_ABRT) {' '		if (0) {' 'a message the block gave up counted as sent'
mistake $H '	if (source & DW_I2C_ABRT_NO_ADDR) {
		return "no device answered at the address";
	}
	if (source & DW_I2C_ABRT_NO_DATA) {' '	if (source & DW_I2C_ABRT_NO_DATA) {' 'no device and a refused byte not told apart'
mistake $H '		if (raw & DW_I2C_INTR_RX_OVER) {' '		if (0) {' 'a lost byte not noticed'
mistake $H '		if (stopped && s->rd32(s->ctx, DW_I2C_RXFLR) == 0) {
			why = "the I2C message ended with bytes missing";
		} else if' '		if' 'a short read waited for until the time is up'
mistake $H '		} else if (polls > DW_I2C_IDLE_POLLS) {
			why = "the I2C block did not finish the message";' '		} else if (polls > DW_I2C_IDLE_POLLS * 4u) {
			why = "the I2C block did not finish the message";' 'a dead bus waited for four times as long'
mistake $H '		if (polls > DW_I2C_IDLE_POLLS) {
			why = "the I2C block stayed busy";' '		if (polls > DW_I2C_IDLE_POLLS) {
			why = NULL;' 'a block that stays busy counted as done'
mistake $H '	(void)s->rd32(s->ctx, DW_I2C_CLR_INTR);
	if (!dw_i2c_off(s) && why == NULL) {' '	if (why == NULL) {' 'the block left on after a message'
echo "dw-i2c-test: $n mistakes, all caught"
