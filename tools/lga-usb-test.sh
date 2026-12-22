#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Pixel 10's USB port, as this kernel drives it (drivers/usb/lga/hakios.lga_usb_seq.h from switched off to a running USB
# 2.0 PHY in device mode and back, hakios.lga_usb_port.h the port's facts; what drivers/usb/lga/hakios.lga_usb.c is made of) on
# this machine: tools/lga_usb_test.c built against them under the address and undefined-behaviour sanitizers and run
# against a model of the port, cold and as a boot loader leaves it running, with each request to the power-management
# processor refused in turn. The headers are plain C. Then the same test against copies of the headers with one mistake in
# each: every one has to fail, or the test would not have caught that mistake.
# usage: tools/lga-usb-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <-I of the headers> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all $1 -I drivers/soc/lga/cpm tools/lga_usb_test.c -o "$2"
}
build "-I drivers/usb/dwc3 -I drivers/usb/lga" "$tmp/lga_usb_test"
"$tmp/lga_usb_test"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp drivers/usb/dwc3/*_regs.h drivers/usb/dwc3/*_tune.h drivers/usb/lga/*.h "$tmp/m$n/"
	python3 - "$tmp/m$n/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("lga-usb-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "-I $tmp/m$n" "$tmp/m$n/test"
	if "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "lga-usb-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "lga-usb-test: caught: $4"
}
seq=hakios.lga_usb_seq.h port=hakios.lga_usb_port.h
mistake $seq '		why = hw->domain(hw->ctx, p->pd_group, p->pd_top);      /* the outer one first */' '		why = hw->domain(hw->ctx, p->pd_group, p->pd_core);' 'the inner power domain before the outer one'
mistake $seq '	lga_usb_change(hw, LGA_USB_CFG, LGA_USB_TOP_CTRL, 0, LGA_USB_TOP_CTRL_USB2ONLY);
' '' "the controller left waiting for SuperSpeed's clock"
mistake $seq '		why = hw->reset(hw->ctx, p->lpcm, p->rst_top_csr, true);
	}' '	}' "the glue's registers reached while in reset"
mistake $seq '{ p->clk_non_sticky, p->clk_sticky, p->clk_phy_apb }' '{ p->clk_non_sticky, p->clk_sticky }' "the PHYs' bus left without its clock"
mistake $seq '{ p->rst_non_sticky, p->rst_sticky, p->rst_bus, p->rst_phy_apb }' '{ p->rst_bus, p->rst_non_sticky, p->rst_sticky, p->rst_phy_apb }' 'the bus let go before the core'
mistake $seq '			(void)hw->reset(hw->ctx, p->lpcm, resets[--r], false);' '			r--;' 'resets left released after one was refused'
mistake $seq '			(void)hw->clock(hw->ctx, p->lpcm, clocks[--c], false);' '			c--;' 'clocks left running after a refusal'
mistake $seq '		while (r > 0) {
			(void)hw->reset(hw->ctx, p->lpcm, resets[--r], false);
		}
		while (c > 0) {
			(void)hw->clock(hw->ctx, p->lpcm, clocks[--c], false);
		}' '		while (c > 0) {
			(void)hw->clock(hw->ctx, p->lpcm, clocks[--c], false);
		}
		while (r > 0) {
			(void)hw->reset(hw->ctx, p->lpcm, resets[--r], false);
		}' 'the clocks stopped before the resets are held'
mistake $seq '	lga_usb_phy_stop(hw);
	why = hw->reset(hw->ctx, p->lpcm, p->rst_phy, false);' '	why = hw->reset(hw->ctx, p->lpcm, p->rst_phy, false);' 'a running PHY reset without being disabled'
mistake $seq '	why = hw->reset(hw->ctx, p->lpcm, p->rst_phy, false);' '	why = NULL;' 'a running PHY given new settings'
mistake $seq '	if (why != NULL) {
		return why;
	}
	lga_usb_change(hw, LGA_USB_CFG, LGA_USB_CFG21, LGA' '	lga_usb_change(hw, LGA_USB_CFG, LGA_USB_CFG21, LGA' 'going on after the PHY was not held'
mistake $seq 'LGA_USB_CFG21_TX_DIG_BYPASS | LGA_USB_CFG21_REF_SEL_MASK, 0)' 'LGA_USB_CFG21_TX_DIG_BYPASS, 0)' "the loader's reference clock kept"
mistake $seq 'LGA_USB_CFG19_FB_DIV_MASK, LGA_USB_CFG19_FB_DIV(LGA_USB_PLL_FB_DIV)' '0, LGA_USB_CFG19_FB_DIV(LGA_USB_PLL_FB_DIV)' "the PLL's factor mixed with the old one"
mistake $seq '	lga_usb_change(hw, LGA_USB_DP, LGA_USB_DP_PHY_CFG1, 0, LGA_USB_DP_VBUSVALID);
' '' 'the controller never told that VBUS is there'
mistake $seq '	why = hw->clock(hw->ctx, p->lpcm, p->clk_phy, true);
	if (why == NULL) {
		why = hw->reset(hw->ctx, p->lpcm, p->rst_phy, true);' '	why = hw->reset(hw->ctx, p->lpcm, p->rst_phy, true);
	if (why == NULL) {
		why = hw->clock(hw->ctx, p->lpcm, p->clk_phy, true);' 'the PHY let go before its clock runs'
mistake $seq '		if (why != NULL) {
			(void)hw->clock(hw->ctx, p->lpcm, p->clk_phy, false);
		}' '' "the PHY's clock left running after its reset was refused"
mistake $seq '	if (why == NULL) {
		lga_usb_change(hw, LGA_USB_CFG, LGA_USB_CFG21, 0, LGA_USB_CFG21_ENABLE);
	}' '	lga_usb_change(hw, LGA_USB_CFG, LGA_USB_CFG21, 0, LGA_USB_CFG21_ENABLE);' 'a PHY without its clock enabled'
mistake $seq '(hw->rd32(hw->ctx, space, off) & ~clear) | set' '(hw->rd32(hw->ctx, space, off) & clear & ~clear) | set' "the PHY's tuning lost"
mistake $seq 'if ((cr0 ^ cr0ack) & 1u) {' 'if (cr0 != cr0ack && gbpa == 1) {' 'an SMMU half way taken for settled'
mistake $seq 'return (gbpa & LGA_USB_SMMU_ABORT) ? LGA_USB_SMMU_REFUSES : LGA_USB_SMMU_BYPASS;' '(void)gbpa; return LGA_USB_SMMU_BYPASS;' 'an SMMU that refuses everything taken for open'
mistake $seq 'pa - LGA_USB_ABL_PA <= LGA_USB_ABL_SIZE - size' 'pa - LGA_USB_ABL_PA <= LGA_USB_ABL_SIZE' "memory past the boot loader's own"
mistake $seq ' && size <= LGA_USB_ABL_SIZE' '' 'a size that wraps'
mistake $port '.rst_phy = 0x0d' '.rst_phy = 0x0e' "SuperSpeed's reset taken for the USB 2.0 PHY's"
mistake $port '.clk_phy = 0x11' '.clk_phy = 0x12' "SuperSpeed's clock taken for the USB 2.0 PHY's"
mistake $port '#define LGA_USB_CFG21           0x1cu' '#define LGA_USB_CFG21           0x20u' 'the wake-up interrupts written'
mistake $port '#define LGA_USB_TOP_CTRL        0x2cu' '#define LGA_USB_TOP_CTRL        0x04u' "the host's settings written"
mistake $port '#define LGA_USB_DMA_PA          0xbef00000ULL' '#define LGA_USB_DMA_PA          0xbe400000ULL' "the controller given the boot loader's picture"
echo "lga-usb-test: $n mistakes, each caught"
