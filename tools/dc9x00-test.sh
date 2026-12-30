#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Pixel 10's display controller as this kernel drives it (drivers/display/dpu/lga/hakios.dc9x00.h and
# hakios.dc9x00_regs.h: the layer the boot loader left on taken over without a blank frame, another buffer shown on it, a
# frame started, what the controller reported) on this machine: tools/dc9x00_test.c built against them under the address
# and undefined-behaviour sanitizers and run against a model of the controller that keeps the registers written apart
# from the registers in use, and that notes every store off the list, every buffer changed under a switch that was on and
# every frame that would have been blank. Then the same test against copies of the headers with one mistake in each:
# every one has to fail, or the test would not have caught that mistake.
# usage: tools/dc9x00-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <output> <include dir>...
	out=$1
	shift
	inc=
	for d in "$@"; do inc="$inc -I $d"; done
	# shellcheck disable=SC2086
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all $inc tools/dc9x00_test.c -o "$out"
}
build "$tmp/dc9x00_test" drivers/display/dpu/lga drivers/display/core
"$tmp/dc9x00_test"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp drivers/display/dpu/lga/hakios.dc9x00.h drivers/display/dpu/lga/hakios.dc9x00_regs.h drivers/display/dpu/lga/hakios.lga_fb_regs.h \
	    drivers/display/core/hakios.disp_pacing.h drivers/display/core/hakios.disp_timing.h "$tmp/m$n/"
	python3 - "$tmp/m$n/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("dc9x00-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n/test" "$tmp/m$n"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "dc9x00-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "dc9x00-test: caught: $4"
}
R=hakios.dc9x00_regs.h
H=hakios.dc9x00.h
# the map
mistake $R '#define  DC9X00_CHIP_ID_9400            0x9400u ' '#define  DC9X00_CHIP_ID_9400            0x9000u ' 'another controller taken for this one'
mistake $R '#define DC9X00_CHIP_ID                  0x000020u' '#define DC9X00_CHIP_ID                  0x000024u' 'the revision read as the identity'
mistake $R '#define DC9X00_LAYER_CONFIG_OFFSET      0x000000u' '#define DC9X00_LAYER_CONFIG_OFFSET      0x000088u' 'the layer enable taken for its switch: a blank panel'
mistake $R '#define  DC9X00_REG_SWITCH              (1u << 0)' '#define  DC9X00_REG_SWITCH              (1u << 1)' 'the wrong bit for the switch'
mistake $R '#define DC9X00_BE_INTR_STATUS           0x080008u' '#define DC9X00_BE_INTR_STATUS           0x080004u' 'the interrupt enables written for the status'
mistake $R '#define  DC9X00_BE_OUT0_FRM_START       (1u << 0)' '#define  DC9X00_BE_OUT0_FRM_START       (1u << 3)' 'the frame start of another output'
mistake $R '#define  DC9X00_BE_OUT0_FRM_DONE        (1u << 1)' '#define  DC9X00_BE_OUT0_FRM_DONE        (1u << 4)' 'the frame done of another output'
mistake $R '#define  DC9X00_BE_OUT0_UNDERRUN        (1u << 2)' '#define  DC9X00_BE_OUT0_UNDERRUN        (1u << 5)' 'the underrun of another output'
mistake $R '#define  DC9X00_BE_OUT0_TE_RISING       (1u << 25)' '#define  DC9X00_BE_OUT0_TE_RISING       (1u << 27)' 'the tearing-effect edge of another output'
mistake $R '#define  DC9X00_BE_OUT0_TE_FALLING      (1u << 26)' '#define  DC9X00_BE_OUT0_TE_FALLING      (1u << 28)' 'the falling edge of another output'
mistake $R '#define DC9X00_PANEL0_CONFIG            0x08C000u' '#define DC9X00_PANEL0_CONFIG            0x08C004u' 'the panel switch a register off'
mistake $R '#define DC9X00_OUT0_START               0x0B6000u' '#define DC9X00_OUT0_START               0x0B6008u' 'the mode register written for the start'
mistake $R '#define DC9X00_OUT0_SW_CONFIG           0x0B6004u' '#define DC9X00_OUT0_SW_CONFIG           0x0B600Cu' 'the start of frame written somewhere else'
mistake $R '#define  DC9X00_OUT0_MODE_COMMAND       (1u << 1)' '#define  DC9X00_OUT0_MODE_COMMAND       (1u << 2)' 'video mode taken for command mode'
mistake $R '#define DC9X00_OUT0_CONFIG              0x0B606Cu' '#define DC9X00_OUT0_CONFIG              0x0B6068u' 'the output switch a register off'
mistake $R '#define DC9X00_DSI0_FRAME_CNT           0x0B6434u' '#define DC9X00_DSI0_FRAME_CNT           0x0B6430u' 'the frame counter a register off'
# the list of writes
mistake $R '	case DC9X00_BE_INTR_STATUS:
	case DC9X00_PANEL0_CONFIG:' '	case DC9X00_BE_INTR_STATUS:
	case DC9X00_BE_INTR_ENABLE:
	case DC9X00_PANEL0_CONFIG:' 'the interrupt enables let through'
mistake $R '	case DC9X00_OUT0_SW_CONFIG:
	case DC9X00_OUT0_CONFIG:' '	case DC9X00_OUT0_SW_CONFIG:
	case DC9X00_OUT0_MODE:
	case DC9X00_OUT0_CONFIG:' 'the output mode let through'
mistake $R 'offset == base + LGA_DPU_LAYER_HIGH_ADDR_OFFSET || offset == base + LGA_DPU_LAYER_STRIDE_OFFSET)) {' 'offset == base + LGA_DPU_LAYER_HIGH_ADDR_OFFSET || offset == base + LGA_DPU_LAYER_STRIDE_OFFSET || offset == base + LGA_DPU_LAYER_CONFIG_OFFSET)) {' 'a layer enable let through'
mistake $R 'offset == base + LGA_DPU_LAYER_HIGH_ADDR_OFFSET || offset == base + LGA_DPU_LAYER_STRIDE_OFFSET)) {' 'offset == base + LGA_DPU_LAYER_HIGH_ADDR_OFFSET || offset == base + LGA_DPU_LAYER_STRIDE_OFFSET || offset == base + LGA_DPU_LAYER_SIZE_OFFSET)) {' 'a layer size let through'
mistake $R 'if (base != 0 && (offset == base + DC9X00_LAYER_CONFIG_OFFSET' 'if ((offset == base + DC9X00_LAYER_CONFIG_OFFSET' 'the layers that are not there let through as offsets from nothing'
mistake $R '(offset == base + DC9X00_LAYER_CONFIG_OFFSET || offset == base + LGA_DPU_LAYER_ADDRESS_OFFSET ||' '((offset >= base + DC9X00_LAYER_CONFIG_OFFSET && offset <= base + LGA_DPU_LAYER_STRIDE_OFFSET) ||' 'everything between a layer switch and its row length let through'
mistake $H '	if (!dc9x00_may_write(offset)) {
		return false;
	}
	dc->wr' '	dc->wr' 'the list of writes not asked'
# looking
mistake $H 'id->is_dc9x00 = id->chip == DC9X00_CHIP_ID_9400;' 'id->is_dc9x00 = id->chip != 0;' 'anything that answers taken for the controller'
mistake $H 'id->out0_mode = id->is_dc9x00 ? dc->rd(dc->ctx, DC9X00_OUT0_MODE) : 0;' 'id->out0_mode = dc->rd(dc->ctx, DC9X00_OUT0_MODE);' 'a block that is not the controller read further'
mistake $H 'id->command_mode = id->is_dc9x00 && (id->out0_mode & DC9X00_OUT0_MODE_COMMAND) != 0;' 'id->command_mode = id->is_dc9x00;' 'video mode not told from command mode'
mistake $H 'id->frames = id->is_dc9x00 ? dc->rd(dc->ctx, DC9X00_DSI0_FRAME_CNT) : 0;' 'id->frames = id->is_dc9x00 ? dc->rd(dc->ctx, DC9X00_OUT0_START) : 0;' 'the frame counter not read in a look'
mistake $R '#define  DC9X00_SMMU_CR0_SMMUEN         (1u << 0)' '#define  DC9X00_SMMU_CR0_SMMUEN         (1u << 2)' 'another bit of the SMMU taken for its enable'
mistake $H '	if (((cr0 ^ cr0ack) & DC9X00_SMMU_CR0_SMMUEN) != 0) {
		return DC9X00_SMMU_BETWEEN;
	}' '	(void)cr0ack;' 'an SMMU that is being turned on taken as off'
mistake $H 'return (cr0 & DC9X00_SMMU_CR0_SMMUEN) != 0 ? DC9X00_SMMU_ON : DC9X00_SMMU_OFF;' 'return (cr0 & DC9X00_SMMU_CR0_SMMUEN) != 0 ? DC9X00_SMMU_OFF : DC9X00_SMMU_ON;' 'the SMMU on taken as off: a physical address given to it'
# reading a layer
mistake $H 'return layer < 8u ? LGA_DPU_FE0_REG_READ_SRC : LGA_DPU_FE1_REG_READ_SRC;' 'return layer < 16u ? LGA_DPU_FE0_REG_READ_SRC : LGA_DPU_FE1_REG_READ_SRC;' 'the second front end read through the first one selector'
mistake $H '	if (base == 0) {
		return false;
	}
	selector = dc->rd(dc->ctx, selector_offset);' '	selector = dc->rd(dc->ctx, selector_offset);' 'a layer that is not there read at offsets from nothing'
mistake $H '	if ((selector & LGA_DPU_READ_BANK_ACTIVE) == 0) {
		(void)dc9x00_put(dc, selector_offset, selector | LGA_DPU_READ_BANK_ACTIVE);
	}' '' 'the registers written read for the ones in use'
mistake $H '(void)dc9x00_put(dc, selector_offset, selector | LGA_DPU_READ_BANK_ACTIVE);' '(void)dc9x00_put(dc, selector_offset, LGA_DPU_READ_BANK_ACTIVE);' 'the selector other bits lost'
mistake $H '	if ((selector & LGA_DPU_READ_BANK_ACTIVE) == 0) {
		(void)dc9x00_put(dc, selector_offset, selector);
	}' '' 'the read selector left changed'
mistake $H '	if ((selector & LGA_DPU_READ_BANK_ACTIVE) == 0) {
		(void)dc9x00_put(dc, selector_offset, selector);
	}' '	(void)dc9x00_put(dc, selector_offset, selector);' 'a selector that was right written all the same'
mistake $H 'raw->address_high = dc->rd(dc->ctx, base + LGA_DPU_LAYER_HIGH_ADDR_OFFSET);' 'raw->address_high = 0;' 'a buffer above 4 GB taken for one below'
mistake $H 'raw->size = dc->rd(dc->ctx, base + LGA_DPU_LAYER_SIZE_OFFSET);' 'raw->size = dc->rd(dc->ctx, base + LGA_DPU_LAYER_STRIDE_OFFSET);' 'the row length read as the size'
# taking over
mistake $H 'if (!dc9x00_layer_read(dc, layer, &raw) || (raw.config & LGA_DPU_LAYER_ENABLE) == 0) {' 'if (!dc9x00_layer_read(dc, layer, &raw)) {' 'layers that are off counted'
mistake $H 'for (uint32_t layer = 0; layer < 8u + LGA_DPU_FE_LAYER_COUNT; layer++) {
		struct lga_fb_layer_raw raw;' 'for (uint32_t layer = 0; layer < LGA_DPU_FE_LAYER_COUNT; layer++) {
		struct lga_fb_layer_raw raw;' 'the second front end not looked at'
mistake $H '		if (++on > 1) {
			return "more than one layer is on";
		}' '		++on;' 'the last of several layers taken as the only one'
mistake $H '		if (!lga_fb_layer_decode(&raw, &info)) {
			return "the layer that is on has no buffer or no size";
		}' '		(void)lga_fb_layer_decode(&raw, &info);' 'a layer with no buffer taken over'
mistake $H '	if (on == 0) {
		return "no layer is on";
	}' '' 'nothing taken over and nothing said'
mistake $H '	if (!lga_fb_layer_cpu_32(&out->info)) {
		return "the layer that is on is not a linear, unrotated 32-bit picture";
	}' '' 'a tiled or 16-bit layer taken over'
# showing
mistake $H '(void)dc9x00_put(dc, offset, on ? (value | DC9X00_REG_SWITCH) : (value & ~DC9X00_REG_SWITCH));' '(void)dc9x00_put(dc, offset, on ? DC9X00_REG_SWITCH : (value & 0));' 'a switch register other bits lost'
mistake $H '(void)dc9x00_put(dc, offset, on ? (value | DC9X00_REG_SWITCH) : (value & ~DC9X00_REG_SWITCH));' '(void)dc9x00_put(dc, offset, on ? (value & ~DC9X00_REG_SWITCH) : (value | DC9X00_REG_SWITCH));' 'the switches the wrong way round'
mistake $H '	dc9x00_switch(dc, DC9X00_PANEL0_CONFIG, on);
	dc9x00_switch(dc, DC9X00_OUT0_CONFIG, on);' '	dc9x00_switch(dc, DC9X00_OUT0_CONFIG, on);' 'the panel switch left'
mistake $H '	dc9x00_switch(dc, DC9X00_PANEL0_CONFIG, on);
	dc9x00_switch(dc, DC9X00_OUT0_CONFIG, on);' '	dc9x00_switch(dc, DC9X00_PANEL0_CONFIG, on);' 'the output switch left'
mistake $H '	if (s != NULL && lga_fb_layer_base(s->layer) != 0) {
		dc9x00_switches(dc, s->layer, true);
	} else {' '	if (s != NULL) {
		dc9x00_switches(dc, s->layer, true);
	} else {' 'the switch of a layer that is not there written'
mistake $H '	if (s != NULL && lga_fb_layer_base(s->layer) != 0) {
		dc9x00_switches(dc, s->layer, true);
	} else {
		dc9x00_switch(dc, DC9X00_PANEL0_CONFIG, true);
		dc9x00_switch(dc, DC9X00_OUT0_CONFIG, true);
	}' '	(void)s;' 'a frame started with the switches as they happened to be'
mistake $H '	} else {
		dc9x00_switch(dc, DC9X00_PANEL0_CONFIG, true);
		dc9x00_switch(dc, DC9X00_OUT0_CONFIG, true);
	}' '	}' 'no switch set when no layer was taken over'
mistake $H 'id->intr_enable = id->is_dc9x00 ? dc->rd(dc->ctx, DC9X00_BE_INTR_ENABLE) : 0;' 'id->intr_enable = id->is_dc9x00 ? dc->rd(dc->ctx, DC9X00_BE_INTR_STATUS) : 0;' 'the interrupt status read as the enables'
mistake $H '	dc9x00_switches(dc, s->layer, false);
	(void)dc9x00_put(dc, base + LGA_DPU_LAYER_ADDRESS_OFFSET' '	(void)dc9x00_put(dc, base + LGA_DPU_LAYER_ADDRESS_OFFSET' 'a buffer changed with the switch on'
mistake $H '	(void)dc9x00_put(dc, base + LGA_DPU_LAYER_STRIDE_OFFSET, stride);
	dc9x00_switches(dc, s->layer, true);' '	(void)dc9x00_put(dc, base + LGA_DPU_LAYER_STRIDE_OFFSET, stride);' 'the switches left off: the buffer never taken'
mistake $H '(void)dc9x00_put(dc, base + LGA_DPU_LAYER_HIGH_ADDR_OFFSET, (uint32_t)(address >> 32));' '' 'the buffer high byte not written'
mistake $H '(void)dc9x00_put(dc, base + LGA_DPU_LAYER_STRIDE_OFFSET, stride);' '' 'the row length not written'
mistake $H '(void)dc9x00_put(dc, base + LGA_DPU_LAYER_ADDRESS_OFFSET, (uint32_t)address);' '(void)dc9x00_put(dc, base + LGA_DPU_LAYER_ADDRESS_OFFSET, (uint32_t)address);
	dc->wr(dc->ctx, base + LGA_DPU_LAYER_SIZE_OFFSET, (s->info.height << 16) | s->info.width);' 'the layer size written, past the list'
mistake $H 'if (address == 0 || (address >> 32) > LGA_DPU_LAYER_ADDRESS_HI_MASK) {' 'if (address == 0) {' 'a buffer past 40 bits shown somewhere else'
mistake $H 'if (address == 0 || (address >> 32) > LGA_DPU_LAYER_ADDRESS_HI_MASK) {' 'if ((address >> 32) > LGA_DPU_LAYER_ADDRESS_HI_MASK) {' 'no buffer shown'
mistake $H 'if (address == 0 || (address >> 32) > LGA_DPU_LAYER_ADDRESS_HI_MASK) {' 'if (address == 0 || (address >> 32) >= LGA_DPU_LAYER_ADDRESS_HI_MASK) {' 'the top of what the controller addresses refused'
mistake $H 'if (stride < s->info.width * 4u || stride > LGA_DPU_LAYER_STRIDE_MASK || (stride & 3u) != 0) {' 'if (stride > LGA_DPU_LAYER_STRIDE_MASK || (stride & 3u) != 0) {' 'rows shorter than the picture'
mistake $H 'if (stride < s->info.width * 4u || stride > LGA_DPU_LAYER_STRIDE_MASK || (stride & 3u) != 0) {' 'if (stride < s->info.width * 4u || (stride & 3u) != 0) {' 'a row length the register does not hold'
mistake $H 'if (stride < s->info.width * 4u || stride > LGA_DPU_LAYER_STRIDE_MASK || (stride & 3u) != 0) {' 'if (stride < s->info.width * 4u || stride > LGA_DPU_LAYER_STRIDE_MASK) {' 'rows that are not whole pixels'
mistake $H '	if (base == 0) {
		return "no such layer";
	}' '' 'a layer that is not there written at offsets from nothing'
# starting a frame
mistake $H '	(void)dc9x00_put(dc, DC9X00_BE_INTR_STATUS, DC9X00_BE_OUT0_FRM_START);
	(void)dc9x00_put(dc, DC9X00_OUT0_START, 1);' '	(void)dc9x00_put(dc, DC9X00_OUT0_START, 1);' 'an old frame start left to be taken for this one'
mistake $H '	(void)dc9x00_put(dc, DC9X00_BE_INTR_STATUS, DC9X00_BE_OUT0_FRM_START);
	(void)dc9x00_put(dc, DC9X00_OUT0_START, 1);' '	(void)dc9x00_put(dc, DC9X00_BE_INTR_STATUS, DC9X00_BE_OUT0_ALL);
	(void)dc9x00_put(dc, DC9X00_OUT0_START, 1);' 'a pulse and a frame done thrown away at every start'
mistake $H '	(void)dc9x00_put(dc, DC9X00_OUT0_START, 1);
	(void)dc9x00_put(dc, DC9X00_OUT0_SW_CONFIG, 1);' '	(void)dc9x00_put(dc, DC9X00_OUT0_SW_CONFIG, 1);
	(void)dc9x00_put(dc, DC9X00_OUT0_START, 1);' 'the frame before the output is started'
mistake $H '	(void)dc9x00_put(dc, DC9X00_OUT0_START, 1);
	(void)dc9x00_put(dc, DC9X00_OUT0_SW_CONFIG, 1);' '	(void)dc9x00_put(dc, DC9X00_OUT0_START, 1);' 'no frame'
mistake $H '	(void)dc9x00_put(dc, DC9X00_OUT0_START, 1);
	(void)dc9x00_put(dc, DC9X00_OUT0_SW_CONFIG, 1);' '	(void)dc9x00_put(dc, DC9X00_OUT0_START, 1);
	(void)dc9x00_put(dc, DC9X00_OUT0_SW_CONFIG, 1);
	(void)dc9x00_put(dc, DC9X00_BE_INTR_STATUS, DC9X00_BE_OUT0_FRM_START);' 'this frame start cleared after it'
# what is reported
mistake $H 'uint32_t status = dc->rd(dc->ctx, DC9X00_BE_INTR_STATUS) & DC9X00_BE_OUT0_ALL, events = 0;' 'uint32_t status = dc->rd(dc->ctx, DC9X00_BE_INTR_STATUS), events = 0;' 'the other outputs reports cleared'
mistake $H '	if (status == 0) {
		return 0;
	}
	(void)dc9x00_put(dc, DC9X00_BE_INTR_STATUS, status);' '	(void)dc9x00_put(dc, DC9X00_BE_INTR_STATUS, status);' 'a store for nothing at every look'
mistake $H '	(void)dc9x00_put(dc, DC9X00_BE_INTR_STATUS, status);
	if (status & DC9X00_BE_OUT0_TE_RISING) {' '	if (status & DC9X00_BE_OUT0_TE_RISING) {' 'a report never cleared: seen at every look'
mistake $H '	(void)dc9x00_put(dc, DC9X00_BE_INTR_STATUS, status);
	if (status & DC9X00_BE_OUT0_TE_RISING) {' '	(void)dc9x00_put(dc, DC9X00_BE_INTR_STATUS, DC9X00_BE_OUT0_ALL);
	if (status & DC9X00_BE_OUT0_TE_RISING) {' 'what came between the read and the clear thrown away'
mistake $H 'if (status & DC9X00_BE_OUT0_TE_RISING) {' 'if (status & (DC9X00_BE_OUT0_TE_RISING | DC9X00_BE_OUT0_TE_FALLING)) {' 'both edges of the pulse counted: twice the rate'
mistake $H '	if (status & DC9X00_BE_OUT0_FRM_DONE) {
		events |= DISP_EV_FRAME_DONE;
	}' '' 'a frame done not reported'
mistake $H '	if (status & DC9X00_BE_OUT0_UNDERRUN) {
		events |= DISP_EV_UNDERRUN;
	}' '' 'an underrun not reported'
mistake $H '		events |= DISP_EV_FRAME_START;' '		events |= DISP_EV_FRAME_DONE;' 'a frame start reported as its end'
# somebody else's surface
mistake $H '	if (smmu_state != DC9X00_SMMU_OFF) {
		return "the controller reads memory' '	if (smmu_state == DC9X00_SMMU_ON) {
		return "the controller reads memory' 'a surface shown while the SMMU is between on and off'
mistake $H 'if ((gbpa & DC9X00_SMMU_GBPA_ABORT) != 0) {' 'if (gbpa == DC9X00_SMMU_GBPA_ABORT + 1u) {' 'a surface the SMMU would refuse'
mistake $R '#define  DC9X00_SMMU_GBPA_ABORT         (1u << 20)' '#define  DC9X00_SMMU_GBPA_ABORT         (1u << 12)' 'the wrong bit for a refusal'
mistake $H 'if (address == 0 || (address & (DC9X00_SCAN_ALIGN - 1u)) != 0) {' 'if ((address & (DC9X00_SCAN_ALIGN - 1u)) != 0) {' 'a surface at address 0'
mistake $H '#define DC9X00_SCAN_ALIGN       256u' '#define DC9X00_SCAN_ALIGN       128u' 'a surface on 128 bytes'
mistake $H '#define DC9X00_SCAN_ALIGN       256u' '#define DC9X00_SCAN_ALIGN       512u' 'a surface on 256 bytes refused'
mistake $H 'if (((end - 1u) >> 32) > LGA' 'if (((end - end + address) >> 32) > LGA' 'a surface whose end is past what the controller can address'
mistake $H 'if (((end - 1u) >> 32) > LGA' 'if ((end >> 32) > LGA' 'the last place in memory refused'
mistake $H '(stride & (DC9X00_SCAN_ROW_ALIGN - 1u)) != 0) {' '(stride & 3u) != 0) {' 'rows that are not whole 64s'
echo "dc9x00-test: $n mistakes, all caught"
