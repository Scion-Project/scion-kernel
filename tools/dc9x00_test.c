// SPDX-License-Identifier: MIT-0
/*
 * drivers/display/dpu/lga/hakios.dc9x00.h on a computer (tools/dc9x00-test.sh, under the sanitizers): a model of the DC9x00
 * as far as this kernel uses it. The model keeps, for every layer, the registers written and the registers the hardware
 * is using, takes the one for the other at a frame's start where the layer's switch is on, and notes everything that
 * would be seen on a phone: a store to a register that is not on the list restated here, a layer's buffer changed while
 * its switch was on (the hardware could take half of it), a frame with no layer on (a blank panel), a frame started
 * with the output not started or with a switch off. The numbers are restated from the facts, not taken from the header.
 */
#include <stdio.h>
#include <string.h>
#include "hakios.dc9x00.h"

static int checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; printf("FAIL %s (line %d)\n", what, __LINE__); } } while (0)

static bool
is(const char *why, const char *text)
{
	return why != NULL && strcmp(why, text) == 0;
}

#define CHIP_SIZE       0xB8000u
#define LAYERS          16
enum { L_ADDR, L_HIGH, L_STRIDE, L_SIZE, L_CONF, L_REGS };
static const uint32_t layer_reg[L_REGS] = { 0x2c, 0x30, 0x44, 0x5c, 0x88 };

static struct chip {
	uint32_t reg[CHIP_SIZE / 4];            /* as written (a layer's: the set the next frame takes) */
	uint32_t act[LAYERS][L_REGS];           /* a layer's as the hardware is using them */
	bool open;                              /* a frame is being sent */
	/* seen */
	unsigned reads, writes, bad_writes, wild, torn, kept_changed, blank, unstarted, unswitched, frames, over, selector_bits;
	unsigned layer_unswitched;
	uint64_t shown;                         /* the buffer of the last frame */
	uint32_t shown_stride;
	uint32_t acked;
} C;

static uint32_t
layer_base(int layer)
{
	if (layer >= 0 && layer < 6) {
		return 0x18000u + (uint32_t)layer * 0x4000u;
	}
	if (layer >= 8 && layer < 14) {
		return 0x58000u + (uint32_t)(layer - 8) * 0x4000u;
	}
	return 0;
}

/* which layer's register an offset is, and which of the five; -1 if none */
static int
layer_of(uint32_t offset, int *which)
{
	for (int layer = 0; layer < LAYERS; layer++) {
		uint32_t base = layer_base(layer);
		for (int r = 0; base != 0 && r < L_REGS; r++) {
			if (offset == base + layer_reg[r]) {
				*which = r;
				return layer;
			}
		}
	}
	return -1;
}

/* the registers this kernel may store to, restated */
static bool
listed(uint32_t offset)
{
	if (offset == 0x80008 || offset == 0x8c000 || offset == 0xb6000 || offset == 0xb6004 || offset == 0xb606c ||
	    offset == 0x140 || offset == 0x40140) {
		return true;
	}
	for (int layer = 0; layer < LAYERS; layer++) {
		uint32_t base = layer_base(layer);
		if (base != 0 && (offset == base || offset == base + 0x2c || offset == base + 0x30 || offset == base + 0x44)) {
			return true;
		}
	}
	return false;
}

static uint32_t
chip_rd(void *ctx, uint32_t offset)
{
	int which, layer = layer_of(offset, &which);

	(void)ctx;
	C.reads++;
	if (offset >= CHIP_SIZE || (offset & 3) != 0) {
		C.wild++;
		return 0xdeadbeef;
	}
	if (layer >= 0 && (C.reg[(layer < 8 ? 0x140 : 0x40140) / 4] & 1) != 0) {
		return C.act[layer][which];
	}
	return C.reg[offset / 4];
}

static void
chip_frame(void)
{
	int on = 0;

	C.frames++;
	C.over += C.open ? 1 : 0;
	C.unstarted += (C.reg[0xb6000 / 4] & 1) ? 0 : 1;
	/* Google's driver never starts a frame with the panel's or the output's switch off */
	C.unswitched += ((C.reg[0x8c000 / 4] & 1) && (C.reg[0xb606c / 4] & 1)) ? 0 : 1;
	for (int layer = 0; layer < LAYERS; layer++) {
		uint32_t base = layer_base(layer);
		if (base == 0) {
			continue;
		}
		C.layer_unswitched += ((C.act[layer][L_CONF] & 1) && (C.reg[base / 4] & 1) == 0) ? 1 : 0;
		if (C.reg[base / 4] & 1) {
			for (int r = 0; r < L_REGS; r++) {
				C.act[layer][r] = C.reg[(base + layer_reg[r]) / 4];
			}
		}
		if (C.act[layer][L_CONF] & 1) {
			on++;
			C.shown = ((uint64_t)(C.act[layer][L_HIGH] & 0xff) << 32) | C.act[layer][L_ADDR];
			C.shown_stride = C.act[layer][L_STRIDE];
		}
	}
	C.blank += on == 0 ? 1 : 0;
	C.open = true;
	C.reg[0x80008 / 4] |= 1u << 0;          /* frame start */
}

static void
chip_done(void)
{
	if (C.open) {
		C.open = false;
		C.reg[0x80008 / 4] |= 1u << 1;  /* frame done */
		C.reg[0xb6434 / 4]++;
	}
}

static void
chip_wr(void *ctx, uint32_t offset, uint32_t value)
{
	int which, layer = layer_of(offset, &which);

	(void)ctx;
	C.writes++;
	C.bad_writes += listed(offset) ? 0 : 1;
	if (offset >= CHIP_SIZE || (offset & 3) != 0) {
		C.wild++;
		return;
	}
	if (layer >= 0) {
		C.torn += (C.reg[layer_base(layer) / 4] & 1) ? 1 : 0;
		C.kept_changed += (which == L_SIZE || which == L_CONF) ? 1 : 0;
	}
	if (offset == 0x140 || offset == 0x40140) {
		C.selector_bits += ((C.reg[offset / 4] ^ value) & ~1u) ? 1 : 0;
	}
	if (offset == 0x80008) {                /* written 1 to clear */
		C.acked |= value;
		C.reg[offset / 4] &= ~value;
		return;
	}
	C.reg[offset / 4] = value;
	if (offset == 0xb6004 && (value & 1) != 0) {
		chip_frame();
	}
}

static const struct dc9x00 D = { chip_rd, chip_wr, NULL };

#define BOOT_BUFFER     0x8fd000000ull          /* above 4 GB: the high byte matters */
#define BOOT_STRIDE     4320u                   /* 1080 x 4 */
#define BOOT_SIZE       ((2404u << 16) | 1080u)
#define CONF_ON_XRGB    ((1u << 24) | 1u)       /* X8R8G8B8, linear, unrotated, on */

/* a layer as the boot loader could have left it, in both register sets */
static void
chip_layer(int layer, uint64_t address, uint32_t stride, uint32_t size, uint32_t conf)
{
	uint32_t base = layer_base(layer), v[L_REGS] = { (uint32_t)address, (uint32_t)(address >> 32), stride, size, conf };

	for (int r = 0; r < L_REGS; r++) {
		C.reg[(base + layer_reg[r]) / 4] = v[r];
		C.act[layer][r] = v[r];
	}
}

/* the controller as the boot loader leaves it: command mode, output started, one layer on, the switches on or off */
static void
chip_new(int layer, bool switches)
{
	memset(&C, 0, sizeof(C));
	C.reg[0x20 / 4] = 0x9400;
	C.reg[0x24 / 4] = 0x5701;
	C.reg[0x30 / 4] = 0x318;
	C.reg[0xa8 / 4] = 0x9400;
	C.reg[0xb6000 / 4] = 1;
	C.reg[0xb6008 / 4] = 0x6;               /* command mode, start-of-frame generation */
	C.reg[0xb60b4 / 4] = 1;
	C.reg[0x80004 / 4] = 0x06000007;
	C.reg[0xb6434 / 4] = 1000;
	/* other bits in the switch registers, which have to stay */
	C.reg[0x8c000 / 4] = 0x30 | (switches ? 1 : 0);
	C.reg[0xb606c / 4] = 0x500 | (switches ? 1 : 0);
	if (layer >= 0) {
		C.reg[layer_base(layer) / 4] = 0xa | (switches ? 1 : 0);
		chip_layer(layer, BOOT_BUFFER, BOOT_STRIDE, BOOT_SIZE, CONF_ON_XRGB);
	}
}

static void
tame(const char *what)
{
	CHECK(C.bad_writes == 0, what);
	CHECK(C.wild == 0, "no access outside the controller");
	CHECK(C.torn == 0, "no layer's buffer changed while its switch was on");
	CHECK(C.kept_changed == 0, "no layer's size, format or enable written");
	CHECK(C.blank == 0, "no frame with no layer on");
	CHECK(C.unstarted == 0 && C.unswitched == 0 && C.layer_unswitched == 0, "no frame with the output not started or a switch off");
	CHECK((C.reg[0x140 / 4] & 1) == 0 && (C.reg[0x40140 / 4] & 1) == 0, "the read selectors are as they were");
	CHECK(C.selector_bits == 0, "and no other bit of them was ever changed");
}

static void
list(void)
{
	unsigned allowed = 0;

	for (uint32_t offset = 0; offset < 0x100000u; offset += 4) {
		bool may = dc9x00_may_write(offset);
		allowed += may ? 1 : 0;
		if (may != listed(offset)) {
			CHECK(false, "the list of writes is the one restated here");
			printf("  at 0x%x\n", offset);
			break;
		}
	}
	CHECK(allowed == 7 + 12 * 4, "seven registers and four of each of the twelve layers");
	CHECK(!dc9x00_may_write(0x80004) && !dc9x00_may_write(0x80018), "the interrupt enables are not on it");
	CHECK(!dc9x00_may_write(0xec), "nor the front end's");
	CHECK(!dc9x00_may_write(0x18000 + 0x5c) && !dc9x00_may_write(0x18000 + 0x88), "nor a layer's size or its enable");
	CHECK(!dc9x00_may_write(0xb6008) && !dc9x00_may_write(0xb60b4) && !dc9x00_may_write(0xd4004), "nor the mode, the clock gate, the mux");
	CHECK(!dc9x00_may_write(0x18000 + 0x2d) && !dc9x00_may_write(0x80009), "nor anything between registers");
	CHECK(!dc9x00_may_write(0x30000) && !dc9x00_may_write(0x34000) && !dc9x00_may_write(0x70000), "nor layers 6, 7 and 14, which are not there");

	chip_new(0, true);
	CHECK(!dc9x00_put(&D, 0x80004, 0xffffffff) && !dc9x00_put(&D, 0x18088, 0) && !dc9x00_put(&D, 0xb6008, 0), "a store not on the list is refused");
	CHECK(C.writes == 0, "and not made");
	CHECK(dc9x00_put(&D, 0xb6000, 1) && C.writes == 1 && C.bad_writes == 0, "one on the list is made");
}

static void
look(void)
{
	struct dc9x00_ident id;

	chip_new(0, true);
	dc9x00_look(&D, &id);
	CHECK(id.is_dc9x00 && id.command_mode, "the Tensor G5's controller, in command mode");
	CHECK(id.chip == 0x9400 && id.rev == 0x5701 && id.customer == 0x318 && id.product == 0x9400, "its identity as read");
	CHECK(id.out0_mode == 6 && id.out0_start == 1 && id.out0_clk_en == 1 && id.frames == 1000, "and the output's state");
	CHECK(id.intr_enable == 0x06000007, "and the interrupt enables the boot loader left");
	CHECK(C.writes == 0, "a look writes nothing");
	tame("a look");

	/* the SMMU's enable bit, asked for and acknowledged */
	CHECK(dc9x00_smmu_state(0, 0) == DC9X00_SMMU_OFF && dc9x00_smmu_state(0xc, 0xc) == DC9X00_SMMU_OFF, "the SMMU off: addresses are physical");
	CHECK(dc9x00_smmu_state(1, 1) == DC9X00_SMMU_ON && dc9x00_smmu_state(0xd, 0xd) == DC9X00_SMMU_ON, "the SMMU on");
	CHECK(dc9x00_smmu_state(1, 0) == DC9X00_SMMU_BETWEEN && dc9x00_smmu_state(0xc, 0xd) == DC9X00_SMMU_BETWEEN, "asked and not acknowledged, or the reverse: not off");

	chip_new(0, true);
	C.reg[0xb6008 / 4] = 0x4;
	dc9x00_look(&D, &id);
	CHECK(id.is_dc9x00 && !id.command_mode, "video mode is not command mode");

	chip_new(0, true);
	C.reg[0x20 / 4] = 0x8200;
	dc9x00_look(&D, &id);
	CHECK(!id.is_dc9x00 && !id.command_mode && C.reads == 4 && C.writes == 0, "another controller: nothing past its identity is read");
	CHECK(id.intr_enable == 0 && id.frames == 0 && id.out0_mode == 0, "and nothing is made up");
	chip_new(0, true);
	C.reg[0x20 / 4] = 0xffffffff;
	dc9x00_look(&D, &id);
	CHECK(!id.is_dc9x00 && !id.command_mode, "nothing there: not the controller");
}

static void
layers(void)
{
	struct lga_fb_layer_raw raw;
	struct dc9x00_scanout s;

	/* what the hardware is using, not what was last written */
	chip_new(0, true);
	C.reg[(0x18000 + 0x2c) / 4] = 0x11110000;
	CHECK(dc9x00_layer_read(&D, 0, &raw) && raw.address_low == (uint32_t)BOOT_BUFFER && raw.address_high == 8, "a layer is read as the hardware is using it");
	CHECK(raw.stride == BOOT_STRIDE && raw.size == BOOT_SIZE && raw.config == CONF_ON_XRGB, "all five registers of it");
	CHECK(C.writes == 2 && C.bad_writes == 0 && (C.reg[0x140 / 4] & 1) == 0, "the read selector is set and put back");
	CHECK((C.reg[0x40140 / 4] & 1) == 0, "the other front end's is not touched");
	/* the selector already as wanted, with other bits: nothing written */
	chip_new(9, true);
	C.reg[0x40140 / 4] = 0x11;
	CHECK(dc9x00_layer_read(&D, 9, &raw) && raw.address_low == (uint32_t)BOOT_BUFFER && C.writes == 0, "a selector already right is left");
	chip_new(9, true);
	C.reg[0x40140 / 4] = 0x10;
	CHECK(dc9x00_layer_read(&D, 9, &raw) && C.reg[0x40140 / 4] == 0x10 && C.writes == 2 && C.selector_bits == 0, "the selector's other bits are kept");
	CHECK(raw.size == BOOT_SIZE, "the second front end's layers are read through its selector");
	chip_new(0, true);
	CHECK(!dc9x00_layer_read(&D, 6, &raw) && !dc9x00_layer_read(&D, 7, &raw) && !dc9x00_layer_read(&D, 14, &raw) &&
	    !dc9x00_layer_read(&D, 0xffffffff, &raw) && C.reads == 0 && C.writes == 0, "a layer that is not there is not read");

	/* the one layer on, wherever it is */
	for (int layer = 0; layer < 14; layer++) {
		if (layer_base(layer) == 0) {
			continue;
		}
		chip_new(layer, true);
		memset(&s, 0xff, sizeof(s));
		CHECK(dc9x00_takeover(&D, &s) == NULL && s.layer == (uint32_t)layer, "the layer the boot loader left on is found");
		CHECK(s.info.address == BOOT_BUFFER && s.info.stride_bytes == 4320 && s.info.width == 1080 && s.info.height == 2404, "with its buffer and its size");
		CHECK(C.frames == 0 && (C.reg[layer_base(layer) / 4] & 1) == 1, "nothing but the selectors was written");
		tame("a takeover");
	}
	/* the hardware's set is what counts: the written set says another buffer, and is not believed */
	chip_new(2, false);
	C.reg[(0x20000 + 0x2c) / 4] = 0x22220000;
	C.reg[(0x20000 + 0x88) / 4] = 0;
	CHECK(dc9x00_takeover(&D, &s) == NULL && s.layer == 2 && s.info.address == BOOT_BUFFER, "the set in use is believed, not the set written");

	chip_new(-1, true);
	CHECK(is(dc9x00_takeover(&D, &s), "no layer is on"), "no layer on");
	chip_new(0, true);
	chip_layer(9, 0x90000000, 4320, BOOT_SIZE, CONF_ON_XRGB);
	CHECK(is(dc9x00_takeover(&D, &s), "more than one layer is on"), "two layers on");
	chip_new(0, true);
	chip_layer(0, BOOT_BUFFER, BOOT_STRIDE, BOOT_SIZE, CONF_ON_XRGB | (1u << 16));
	CHECK(is(dc9x00_takeover(&D, &s), "the layer that is on is not a linear, unrotated 32-bit picture"), "a tiled layer");
	chip_new(0, true);
	chip_layer(0, BOOT_BUFFER, BOOT_STRIDE, BOOT_SIZE, CONF_ON_XRGB | (1u << 20));
	CHECK(is(dc9x00_takeover(&D, &s), "the layer that is on is not a linear, unrotated 32-bit picture"), "a rotated layer");
	chip_new(0, true);
	chip_layer(0, BOOT_BUFFER, BOOT_STRIDE, BOOT_SIZE, (4u << 24) | 1u);
	CHECK(is(dc9x00_takeover(&D, &s), "the layer that is on is not a linear, unrotated 32-bit picture"), "a 16-bit layer");
	chip_new(0, true);
	chip_layer(0, BOOT_BUFFER, 1080 * 2, BOOT_SIZE, CONF_ON_XRGB);
	CHECK(is(dc9x00_takeover(&D, &s), "the layer that is on is not a linear, unrotated 32-bit picture"), "rows too short for 32 bits");
	chip_new(0, true);
	chip_layer(0, 0, BOOT_STRIDE, BOOT_SIZE, CONF_ON_XRGB);
	CHECK(is(dc9x00_takeover(&D, &s), "the layer that is on has no buffer or no size"), "a layer with no buffer");
	chip_new(0, true);
	chip_layer(0, BOOT_BUFFER, BOOT_STRIDE, 0, CONF_ON_XRGB);
	CHECK(is(dc9x00_takeover(&D, &s), "the layer that is on has no buffer or no size"), "a layer with no size");
	tame("a takeover refused");
	/* a layer that is off does not count, whatever it holds */
	chip_new(3, true);
	chip_layer(0, 0x90000000, 4320, BOOT_SIZE, CONF_ON_XRGB & ~1u);
	chip_layer(12, 0, 0, 0, 0xfffffffe);
	CHECK(dc9x00_takeover(&D, &s) == NULL && s.layer == 3, "layers that are off do not count");
}

static void
showing(bool switches)
{
	struct dc9x00_scanout s;
	const uint64_t other = 0x9a2340000ull;

	chip_new(1, switches);
	CHECK(dc9x00_takeover(&D, &s) == NULL, "taken over");
	C.writes = 0;
	CHECK(dc9x00_show(&D, &s, other, 4352) == NULL, "another buffer is taken");
	CHECK(C.frames == 0 && C.act[1][L_ADDR] == (uint32_t)BOOT_BUFFER, "nothing changes on the panel until a frame is started");
	CHECK(C.writes == 9, "three switches off, three registers, three switches on");
	CHECK(C.reg[0x1c000 / 4] == 0xb && C.reg[0x8c000 / 4] == 0x31 && C.reg[0xb606c / 4] == 0x501, "the switches are on after, their other bits kept");
	dc9x00_frame_start(&D, &s);
	CHECK(C.frames == 1 && C.shown == other && C.shown_stride == 4352, "the frame started after shows it");
	CHECK(C.act[1][L_SIZE] == BOOT_SIZE && C.act[1][L_CONF] == CONF_ON_XRGB, "the size, the format and the enable are the boot loader's still");
	CHECK(C.reg[0xb6000 / 4] == 1, "the output is started");
	tame("showing a buffer");

	/* the buffer below 4 GB after one above: the high byte is written too */
	chip_done();
	CHECK(dc9x00_show(&D, &s, 0x80000000ull, 4320) == NULL, "a buffer below 4 GB");
	dc9x00_frame_start(&D, &s);
	CHECK(C.shown == 0x80000000ull && C.shown_stride == 4320, "is shown from there, not from above");
	CHECK(dc9x00_show(&D, &s, 0xff00001000ull, 4320) == NULL, "the highest the controller can address");
	chip_done();
	dc9x00_frame_start(&D, &s);
	CHECK(C.shown == 0xff00001000ull, "is shown");
	tame("showing more buffers");

	/* refused: nothing written */
	C.writes = 0;
	CHECK(is(dc9x00_show(&D, &s, 0, 4320), "the buffer is outside what the controller can address"), "no buffer");
	CHECK(is(dc9x00_show(&D, &s, 0x10000000000ull, 4320), "the buffer is outside what the controller can address"), "a buffer past 40 bits");
	CHECK(is(dc9x00_show(&D, &s, other, 4316), "the row length does not hold the layer's width"), "rows too short");
	CHECK(is(dc9x00_show(&D, &s, other, 4322), "the row length does not hold the layer's width"), "rows that are not whole pixels");
	CHECK(is(dc9x00_show(&D, &s, other, 0x40000), "the row length does not hold the layer's width"), "rows longer than the register holds");
	CHECK(dc9x00_show(&D, &s, other, 0x3fffc) == NULL, "the longest rows it holds");
	CHECK(C.writes == 9, "what was refused wrote nothing");
	s.layer = 7;
	C.writes = 0;
	CHECK(is(dc9x00_show(&D, &s, other, 4320), "no such layer") && C.writes == 0, "a layer that is not there");
	tame("refusals");
}

static void
starting(void)
{
	struct dc9x00_scanout s;

	chip_new(0, true);
	CHECK(dc9x00_takeover(&D, &s) == NULL, "taken over");
	/* a start reported for some earlier frame is cleared, so that the next one seen is this frame's */
	C.reg[0x80008 / 4] = (1u << 0) | (1u << 25) | (1u << 9);
	C.writes = 0;
	dc9x00_frame_start(&D, &s);
	CHECK(C.frames == 1 && C.writes == 6 && C.shown == BOOT_BUFFER, "a frame of the boot loader's picture: three switches, three stores");
	CHECK(C.reg[0x18000 / 4] == 0xb && C.reg[0x8c000 / 4] == 0x31 && C.reg[0xb606c / 4] == 0x501, "the switches' other bits kept");
	CHECK(C.acked == 1, "only the frame-start report was cleared before it");
	CHECK(C.reg[0x80008 / 4] == ((1u << 0) | (1u << 25) | (1u << 9)), "and this frame's start is there to be seen");
	tame("a frame started");
	/* the output not started and the switches off (the boot loader stopped there): all set before the frame */
	chip_new(0, false);
	C.reg[0xb6000 / 4] = 0;
	dc9x00_frame_start(&D, &s);
	CHECK(C.frames == 1 && C.unstarted == 0, "the output is started before the frame is");
	CHECK(C.unswitched == 0 && C.layer_unswitched == 0, "and the three switches are set before it");
	tame("a frame started from switches off");
	/* no layer was taken over (two were on, say): the panel's and the output's switches, no layer's */
	chip_new(0, false);
	chip_layer(9, 0x90000000, 4320, BOOT_SIZE, CONF_ON_XRGB);
	C.writes = 0;
	dc9x00_frame_start(&D, NULL);
	CHECK(C.frames == 1 && C.writes == 5 && C.unswitched == 0 && C.unstarted == 0 && C.blank == 0, "a frame with no layer taken over: two switches, three stores");
	CHECK((C.reg[0x18000 / 4] & 1) == 0 && (C.reg[0x7c000 / 4] & 1) == 0 && C.bad_writes == 0, "no layer's switch is touched then");
	s.layer = 7;
	C.writes = 0;
	C.reads = 0;
	dc9x00_frame_start(&D, &s);
	CHECK(C.frames == 2 && C.writes == 5 && C.reads == 2 && C.bad_writes == 0 && C.wild == 0, "nor for a layer that is not there: nothing of it is even read");
	CHECK(dc9x00_takeover(&D, &s) != NULL, "(two layers on: not taken over)");

	/* what is reported */
	chip_new(0, true);
	CHECK(dc9x00_events(&D) == 0 && C.writes == 0, "nothing reported, nothing cleared");
	dc9x00_frame_start(&D, &s);
	C.acked = 0;
	CHECK(dc9x00_events(&D) == DISP_EV_FRAME_START && C.acked == 1, "a frame's start, cleared as read");
	CHECK(dc9x00_events(&D) == 0, "and not reported twice");
	chip_done();
	CHECK(dc9x00_events(&D) == DISP_EV_FRAME_DONE, "a frame done");
	C.reg[0x80008 / 4] = 1u << 25;
	CHECK(dc9x00_events(&D) == DISP_EV_TE, "the tearing-effect pulse's rising edge");
	C.reg[0x80008 / 4] = 1u << 26;
	C.acked = 0;
	CHECK(dc9x00_events(&D) == 0 && C.acked == (1u << 26) && C.reg[0x80008 / 4] == 0, "its falling edge is cleared and is not a pulse");
	C.reg[0x80008 / 4] = 1u << 2;
	CHECK(dc9x00_events(&D) == DISP_EV_UNDERRUN, "an underrun");
	C.reg[0x80008 / 4] = 0x06000007;
	CHECK(dc9x00_events(&D) == (DISP_EV_TE | DISP_EV_FRAME_START | DISP_EV_FRAME_DONE | DISP_EV_UNDERRUN), "all at once");
	/* the other outputs' reports are nobody's here: not read as ours, not cleared */
	C.reg[0x80008 / 4] = 0xf9fffff8;
	C.acked = 0;
	C.writes = 0;
	CHECK(dc9x00_events(&D) == 0 && C.writes == 0 && C.reg[0x80008 / 4] == 0xf9fffff8, "other outputs' reports are left");
	C.reg[0x80008 / 4] = 0xffffffff;
	CHECK(dc9x00_events(&D) == 0xf && C.acked == 0x06000007 && C.reg[0x80008 / 4] == 0xf9fffff8, "only output 0's are cleared");
	tame("events");
}

/* the whole of it, as the kernel's driver does it: take over, then frame after frame, two buffers in turn */
static void
flow(bool switches)
{
	struct dc9x00_scanout s;
	const uint64_t buffer[2] = { BOOT_BUFFER, 0x9a2340000ull };

	chip_new(0, switches);
	CHECK(dc9x00_takeover(&D, &s) == NULL, "taken over");
	dc9x00_frame_start(&D, &s);
	CHECK(C.shown == BOOT_BUFFER && C.blank == 0, "the first frame is the boot loader's picture");
	for (int i = 1; i <= 200; i++) {
		uint32_t events;

		chip_done();
		events = dc9x00_events(&D);
		if ((events & DISP_EV_FRAME_DONE) == 0 || (events & DISP_EV_FRAME_START) == 0) {
			CHECK(false, "every frame's start and end are reported once");
			break;
		}
		if (dc9x00_show(&D, &s, buffer[i & 1], 4320) != NULL) {
			CHECK(false, "a buffer shown");
			break;
		}
		dc9x00_frame_start(&D, &s);
		if (C.shown != buffer[i & 1] || C.frames != (unsigned)i + 1) {
			CHECK(false, "each frame shows the buffer given for it");
			break;
		}
	}
	CHECK(C.frames == 201 && C.over == 0 && C.reg[0xb6434 / 4] == 1200, "two hundred frames, none over another");
	tame("two hundred frames");
}

/* somebody else's surface */
static void
scanning(void)
{
	const uint64_t at = 0x9a2340000ull;
	struct dc9x00_scanout s;
	uint32_t height;

	chip_new(0, true);
	CHECK(dc9x00_takeover(&D, &s) == NULL, "taken over");
	height = s.info.height;
	C.writes = C.reads = 0;
	CHECK(dc9x00_scannable(&s, DC9X00_SMMU_OFF, 0, at, 4352) == NULL, "iOS's rows of 1080 pixels, 4352 bytes");
	CHECK(dc9x00_scannable(&s, DC9X00_SMMU_OFF, 0x2e1f, at, 4352) == NULL, "whatever else the bypass says");
	CHECK(is(dc9x00_scannable(&s, DC9X00_SMMU_OFF, 1u << 20, at, 4352), "the SMMU is off and refuses what passes it"), "refused by the SMMU");
	CHECK(is(dc9x00_scannable(&s, DC9X00_SMMU_ON, 0, at, 4352), "the controller reads memory through its SMMU, which this does not program"), "through the SMMU");
	CHECK(dc9x00_scannable(&s, DC9X00_SMMU_BETWEEN, 0, at, 4352) != NULL, "nor between the two");
	CHECK(is(dc9x00_scannable(&s, DC9X00_SMMU_OFF, 0, 0, 4352), "the surface does not start on 256 bytes"), "no address");
	CHECK(dc9x00_scannable(&s, DC9X00_SMMU_OFF, 0, at + 128, 4352) != NULL, "on 128 bytes");
	CHECK(dc9x00_scannable(&s, DC9X00_SMMU_OFF, 0, at + 256, 4352) == NULL, "on 256");
	CHECK(is(dc9x00_scannable(&s, DC9X00_SMMU_OFF, 0, 1ull << 40, 4352), "the surface is outside what the controller can address"), "past 40 bits");
	CHECK(dc9x00_scannable(&s, DC9X00_SMMU_OFF, 0, (1ull << 40) - 4352ull * height, 4352) == NULL, "up to the last byte");
	CHECK(dc9x00_scannable(&s, DC9X00_SMMU_OFF, 0, (1ull << 40) - 4352ull * height + 256, 4352) != NULL, "its end past 40 bits");
	CHECK(is(dc9x00_scannable(&s, DC9X00_SMMU_OFF, 0, at, 4320), "the surface's rows are not whole 64s that hold the layer's width"), "rows of 4320");
	CHECK(dc9x00_scannable(&s, DC9X00_SMMU_OFF, 0, at, 4288) != NULL, "rows too short");
	CHECK(dc9x00_scannable(&s, DC9X00_SMMU_OFF, 0, at, 0x40000) != NULL, "rows longer than the register holds");
	s.layer = 7;
	CHECK(is(dc9x00_scannable(&s, DC9X00_SMMU_OFF, 0, at, 4352), "no such layer"), "a layer that is not there");
	CHECK(C.writes == 0 && C.reads == 0, "asking touches nothing");
	tame("asking");
}

int
main(void)
{
	list();
	look();
	layers();
	showing(true);
	showing(false);
	scanning();
	starting();
	flow(true);
	flow(false);
	printf("dc9x00-test: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
