#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Pixel 10's pads and PCIe ports, as this kernel drives them (drivers/soc/lga/gpio/hakios.lga_pad.h one pad,
# hakios.lga_pcie_seq.h a port from switched off to a trained link and back, hakios.lga_pcie_ports.h the two ports'
# facts; what drivers/soc/lga/gpio/hakios.lga_gpio.c and hakios.lga_pcie.c are made of) on this machine:
# tools/lga_pcie_test.c built against them under the address and undefined-behaviour sanitizers and run against a
# made-up pin controller and a model of a port that counts what a real one would not forgive. The headers are plain C.
# Then the same test against copies of the headers with one mistake in each: every one has to fail, or the test
# would not have caught that mistake.
# usage: tools/lga-pcie-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" -I drivers/soc/lga/gpio -I drivers/soc/lga/cpm -I drivers/soc/pci tools/lga_pcie_test.c -o "$2"
}
build drivers/soc/lga/pcie "$tmp/lga_pcie_test"
"$tmp/lga_pcie_test"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp drivers/soc/lga/pcie/*.h drivers/soc/lga/gpio/*.h drivers/soc/lga/cpm/*.h "$tmp/m$n/"
	python3 - "$tmp/m$n/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("lga-pcie-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "lga-pcie-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "lga-pcie-test: caught: $4"
}
mistake hakios.lga_pad.h '#define LGA_PAD_TX_DOUT         (1u << 2)' '#define LGA_PAD_TX_DOUT         (1u << 1)' 'the level written into the pull'
mistake hakios.lga_pad.h 'uint32_t tx = b->rd32(b->ctx, off) & LGA_PAD_TX_PULL_MASK;' 'uint32_t tx = b->rd32(b->ctx, off);' 'a pad driven low still carrying the old level'
mistake hakios.lga_pad.h 'return b != NULL && b->rd32 != NULL && b->wr32 != NULL && pad < b->pads;' 'return b != NULL && b->rd32 != NULL && b->wr32 != NULL && pad <= b->pads;' 'a pad past the end of the controller'
mistake hakios.lga_pad.h 'b->rd32(b->ctx, off) & (LGA_PAD_TX_PULL_MASK | LGA_PAD_TX_DOUT)' 'b->rd32(b->ctx, off) & LGA_PAD_TX_DOUT' 'the pull lost when a pad is let go'
mistake hakios.lga_pad.h '| (high ? 0 : LGA_PAD_TX_OE)' '| (high ? LGA_PAD_TX_OE | LGA_PAD_TX_DOUT : LGA_PAD_TX_OE)' 'a shared wire driven high'
mistake hakios.lga_pad.h '(b->rd32(b->ctx, off) & LGA_PAD_TX_PULL_MASK) | (high' '(b->rd32(b->ctx, off) & ~LGA_PAD_TX_OE) | (high' 'a shared wire driven to the old level'
mistake hakios.lga_pad.h '(tx & (LGA_PAD_TX_DOUT | LGA_PAD_TX_OE)) | pull' '(tx & LGA_PAD_TX_DOUT) | pull' 'a pad let go with its pull changed'
mistake hakios.lga_pad.h '|| pull > LGA_PAD_TX_PULL_MASK' '' 'a pull written over the level'
mistake hakios.lga_pad.h '		if (dmuxsel == (1u << n)) {' '		if (dmuxsel == n) {' 'DMUXSEL read as a number, not as one bit'
mistake hakios.lga_pad.h '	b->wr32(b->ctx, base + LGA_PAD_DMUXSEL, 1u << n);' '	b->wr32(b->ctx, base + LGA_PAD_DMUXSEL, n);' 'a function written as a number, not as one bit'
mistake hakios.lga_pad.h 'if (!lga_pad_ok(b, pad) || n >= LGA_PAD_FUNCTIONS) {' 'if (!lga_pad_ok(b, pad)) {' 'a tenth function written'
mistake hakios.lga_pad.h '	if (b->rd32(b->ctx, base + LGA_PAD_TXDATA) & LGA_PAD_TX_OE) {
		return false;
	}
	b->wr32(b->ctx, base + LGA_PAD_DMUXSEL' '	b->wr32(b->ctx, base + LGA_PAD_DMUXSEL' 'a pad still driven from here handed to a block'
mistake hakios.lga_pad.h 'b->wr32(b->ctx, off, param | LGA_PAD_PARAM_INPUT);' 'b->wr32(b->ctx, off, LGA_PAD_PARAM_INPUT);' 'the drive strength lost with the input let in'
mistake hakios.lga_pad.h '#define LGA_PAD_PARAM_INPUT     (1u << 8)' '#define LGA_PAD_PARAM_INPUT     (1u << 7)' 'another bit of the pad for its input'
mistake hakios.lga_pad.h '#define LGA_PAD_RX_WHILE_LOW    (0x4u << 1)' '#define LGA_PAD_RX_WHILE_LOW    (0x5u << 1)' 'an interrupt while the pad is high, which is all the time'
mistake hakios.lga_pad.h ' & ~LGA_PAD_RX_TRIGGER_MASK) | LGA_PAD_RX_WHILE_LOW' ') | LGA_PAD_RX_WHILE_LOW' 'the old trigger mixed into the new one'
mistake hakios.lga_pad.h '	b->wr32(b->ctx, base + LGA_PAD_ISR, 1);
' '' 'an old interrupt let through when it is switched on'
mistake hakios.lga_pad.h 'b->rd32(b->ctx, base + LGA_PAD_DMUXSEL) != 1u << LGA_PAD_PLAIN ||' '' 'the interrupt of a pad a block has'
mistake hakios.lga_pad.h '	b->wr32(b->ctx, pad * LGA_PAD_STRIDE + LGA_PAD_ISR_OVF, 1);
' '' 'the second of two interrupts never cleared'
mistake hakios.lga_pad.h '	if (off % LGA_PAD_STRIDE <= LGA_PAD_DMUXSEL) {' '	if (off % LGA_PAD_STRIDE < LGA_PAD_DMUXSEL) {' 'the function of a shared pad looked for in its second page'
mistake hakios.lga_pad.h '		12, 13, 14, 15, 16, 17, 22, 23, 24, 25, 41, 42, 55, 56, 57, 58, 65, 66' '		12, 13, 14, 15, 16, 17, 22, 23, 24, 25, 42, 41, 55, 56, 57, 58, 65, 66' 'the two amplifiers selects swapped'
mistake hakios.lga_pad.h '			*second = i * LGA_PAD_STRIDE + off % LGA_PAD_STRIDE;' '			*second = off;' 'the second pages taken to be laid out as the first'
mistake hakios.lga_pad.h '		if (shared[i] == off / LGA_PAD_STRIDE) {' '		if (shared[i] >= off / LGA_PAD_STRIDE) {' 'a pad that is not shared sent to a second page'
mistake hakios.lga_pcie_seq.h 'const uint8_t order[] = { p->rst_init, p->rst_power_up, p->rst_perst };' 'const uint8_t order[] = { p->rst_perst, p->rst_power_up, p->rst_init };' 'the resets released in the wrong order'
mistake hakios.lga_pcie_seq.h '	/* the endpoint in reset before anything of the port wakes */
	why = hw->pad(hw->ctx, p->bank, p->perst_pad, false);' '	why = NULL;' 'PERST# not held low before the port wakes'
mistake hakios.lga_pcie_seq.h '		if (why) {
			lga_pcie_hold(hw, p, i);
		}' '' 'resets left released after one was refused'
mistake hakios.lga_pcie_seq.h '	if (why) {
		(void)hw->domain(hw->ctx, p->pd_group, p->pd_id, false);
		if (p->aux_clock != LGA_PCIE_NO_CLOCK) {
			(void)hw->aux_clock(hw->ctx, p->lpcm, p->aux_clock, false);
		}
	}
	return why;' '	return why;' 'the clock left running after the domain was refused'
mistake hakios.lga_pcie_seq.h 'if (++polls > LGA_PCIE_SRAM_POLLS) {' 'if (++polls > 0) {' 'the PHY not waited for'
mistake hakios.lga_pcie_seq.h '	lga_pcie_set(hw, LGA_PCIE_PHY_CFG1, 0, LGA_PCIE_SRAM_EXT_LD_DONE);
' '' 'the PHY let go without its firmware accepted'
mistake hakios.lga_pcie_seq.h 'LGA_PCIE_AW_VC_MASK | LGA_PCIE_AR_VC_MASK, LGA_PCIE_VC(1, 1)' 'LGA_PCIE_AW_VC_MASK | LGA_PCIE_AR_VC_MASK, LGA_PCIE_VC(1, 0)' 'reads left on channel 0'
mistake hakios.lga_pcie_seq.h '	hw->wait_us(hw->ctx, p->perst_delay_us);
' '' 'the link started the moment PERST# is released'
mistake hakios.lga_pcie_seq.h '		hw->wait_us(hw->ctx, p->enable_delay_us);
' '' 'PERST# released the moment the endpoint has power'
mistake hakios.lga_pcie_seq.h '	if (why) {
		lga_pcie_link_stop(hw, p);
		return why;
	}' '	if (why) {
		return why;
	}' 'the endpoint left powered after PERST# was refused'
mistake hakios.lga_pcie_seq.h '== LGA_PCIE_LINKUP &&' '!= 0 &&' 'a link counted as up with only one of its layers'
mistake hakios.lga_pcie_seq.h '	       !(dwc_dbi_rd(core, DWC_PORT_DEBUG1) & DWC_DEBUG1_IN_TRAINING);' '	       (dwc_dbi_rd(core, DWC_PORT_DEBUG1) | 1);' 'a link counted as up while it trains'
mistake hakios.lga_pcie_seq.h 'for (unsigned polls = 0; polls <= LGA_PCIE_LINK_POLLS; polls++) {' 'for (unsigned polls = 0; polls < LGA_PCIE_LINK_POLLS; polls++) {' 'one poll too few for the link'
mistake hakios.lga_pcie_seq.h '	lga_pcie_link_stop(hw, p);
	return "the link never came up";' '	(void)p;
	return "the link never came up";' 'a link that never trained left started'
mistake hakios.lga_pcie_seq.h '	lga_pcie_hold(hw, p, 4);
	(void)hw->domain(hw->ctx, p->pd_group, p->pd_id, false);' '	(void)hw->domain(hw->ctx, p->pd_group, p->pd_id, false);
	lga_pcie_hold(hw, p, 4);' 'the domain switched off before its resets are held'
mistake hakios.lga_pcie_ports.h 'CPM_SS_HSIO_S, CPM_PD_HSIO_S, CPM_PD_HSIO_PCIE, 6, 4, 2, 0, 1, 0x10,' 'CPM_SS_HSIO_S, CPM_PD_HSIO_S, CPM_PD_HSIO_PCIE, 6, 2, 3, 0, 1, 0x10,' 'the Wi-Fi port given the modem port reset numbers'
mistake hakios.lga_pcie_ports.h '200000, 18000, 1, 2, true, 0x49 }' '10000, 18000, 1, 2, true, 0x49 }' 'the Wi-Fi chip given 10 ms to wake'
mistake hakios.lga_pcie_ports.h '200000, 18000, 1, 2, true, 0x49 }' '200000, 18000, 1, 3, true, 0x49 }' 'the Wi-Fi port trained to generation 3'
mistake hakios.lga_pcie_ports.h '200000, 18000, 1, 2, true, 0x49 }' '200000, 18000, 1, 2, true, 0x51 }' 'the Wi-Fi port given the credits of the tree under the overlay'
mistake hakios.lga_pcie_ports.h '0x3c520000ull, 0x3c550000ull' '0x3c520000ull, 0x0c550000ull' 'the modem PHY corrected for the Wi-Fi one'
mistake hakios.lga_pcie_phy_table.h 'length != LGA_PCIE_PHY_FILE' 'length < LGA_PCIE_PHY_FILE' 'a table with more rows than the RAM has'
mistake hakios.lga_pcie_phy_table.h 'row < LGA_PCIE_PHY_ROWS; row++' 'row + 1 < LGA_PCIE_PHY_ROWS; row++' 'the last row of the table not looked at'
mistake hakios.lga_pcie_phy_table.h ' | (uint32_t)r[2] << 16 | (uint32_t)r[3] << 24;' ';' 'an offset past the RAM read as one inside it'
mistake hakios.lga_pcie_phy_table.h 'return (uint16_t)(r[4] | r[5] << 8);' 'return (uint16_t)(r[5] | r[4] << 8);' 'the values with their bytes swapped'
mistake hakios.lga_pcie_seq.h 'table != NULL && row < LGA_PCIE_PHY_ROWS; row++' 'table != NULL && row + 1 < LGA_PCIE_PHY_ROWS; row++' 'the last correction left out'
mistake hakios.lga_pcie_seq.h '	for (uint32_t row = 0; table != NULL && row < LGA_PCIE_PHY_ROWS; row++) {
		hw->phy_ram(hw->ctx, lga_pcie_phy_row_offset(table, row), lga_pcie_phy_row_value(table, row));
	}
	lga_pcie_set(hw, LGA_PCIE_PHY_CFG1, 0, LGA_PCIE_SRAM_EXT_LD_DONE);' '	lga_pcie_set(hw, LGA_PCIE_PHY_CFG1, 0, LGA_PCIE_SRAM_EXT_LD_DONE);
	for (uint32_t row = 0; table != NULL && row < LGA_PCIE_PHY_ROWS; row++) {
		hw->phy_ram(hw->ctx, lga_pcie_phy_row_offset(table, row), lga_pcie_phy_row_value(table, row));
	}' 'the corrections written after the PHY was told to go on'
mistake hakios.lga_pcie_ports.h 'return asked == 0 || asked > p->max_speed ? p->max_speed : asked;' 'return asked == 99 ? 99 : p->max_speed;' "the modem's boot ROM trained too fast"
mistake hakios.lga_pcie_ports.h 'asked == 0 || asked > p->max_speed ?' 'asked == 0 ?' "a link trained faster than its port allows"
echo "lga-pcie-test: $n mistakes, all caught"
