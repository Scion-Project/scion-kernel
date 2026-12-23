/*
 * One pad of the Tensor G5's pin controllers, in plain C with no kernel headers so that tools/lga_pcie_test.c runs it
 * against a made-up controller on a computer (tools/lga-pcie-test.sh). Every pin controller of the SoC is the same
 * block: one page of registers per pad, the pads in the order of the device tree's pin numbers.
 *
 *   +0x00 PARAM    drive strength and the input enable. Google's driver knows three kinds of pad whose bits differ, and
 *                  its table for this SoC marks no pad as anything but the standard kind. Only that kind's input enable
 *                  (bit 8) is ever set here
 *   +0x04 DMUXSEL  which function has the pad: one bit set, bit n the pad's n-th function of at most nine. Function 0
 *                  is the pad as a plain pad on every controller; the others are per controller and per pad
 *   +0x08 TXDATA   1:0 the pull (0 none, 1 down, 2 up, 3 strong up), bit 2 the level driven, bit 3 output enable
 *   +0x10 RXDATA   bit 0 the level at the pad, 3:1 which change at it is an interrupt (4: the pad being low)
 *   +0x14 ISR      an interrupt of the pad, and +0x18 ISR_OVF one that came on top of it: written 1 to clear
 *   +0x1c IER      1: the change is caught. +0x20 IMR 1: ... and pulls the pad's own line to the GIC
 *
 * A pad is driven by one write that sets the level and the output enable together and leaves the pull as it was, so
 * that it never drives the old level for a moment. A pad is handed to a block (its second, third ... function) or
 * taken back (function 0) only while this kernel is not driving it, so that a pad driven as a plain pad never fights
 * the block it is handed to. A controller's registers are only there while its subsystem has power; that is the
 * caller's to know.
 *
 * The always-on core's controller (AoC) has eighteen pads it shares with the CPM, and each of those has a second page
 * in the CPM's part of the SoC. PARAM and DMUXSEL stay in the first page; the level, the output enable and the pull
 * are in the second one while the pad is on its CPM function, which is what makes it the main CPU's plain pad there
 * (LGA_PAD_SHARED_PLAIN, not function 0: that one is the AoC's own). lga_pad_aoc_second() says where a register is.
 *
 * Sources: the register offsets, the fields of TXDATA and RXDATA, the interrupt's four registers and DMUXSEL's one bit
 * per function are facts read from Google's GPL-2.0 pin controller driver for the SoC (drivers/pinctrl/google); none of
 * its code is here. Not yet run on a phone.
 */
#ifndef _HAKIOS_LGA_PAD_H_
#define _HAKIOS_LGA_PAD_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LGA_PAD_STRIDE          0x1000u
#define LGA_PAD_PARAM           0x00
#define LGA_PAD_PARAM_INPUT     (1u << 8)       /* on a pad of the standard kind alone */
#define LGA_PAD_DMUXSEL         0x04
#define LGA_PAD_TXDATA          0x08
#define LGA_PAD_RXDATA          0x10
#define LGA_PAD_TX_PULL_MASK    0x3u
#define LGA_PAD_PULL_NONE       0
#define LGA_PAD_PULL_UP         2
#define LGA_PAD_TX_DOUT         (1u << 2)
#define LGA_PAD_TX_OE           (1u << 3)
#define LGA_PAD_RX_LEVEL        (1u << 0)
#define LGA_PAD_RX_TRIGGER_MASK (0x7u << 1)
#define LGA_PAD_RX_WHILE_LOW    (0x4u << 1)
#define LGA_PAD_ISR             0x14
#define LGA_PAD_ISR_OVF         0x18
#define LGA_PAD_IER             0x1c
#define LGA_PAD_IMR             0x20
#define LGA_PAD_FUNCTIONS       9u              /* at most, on any pad */
#define LGA_PAD_PLAIN           0u              /* the function that makes it a plain pad */
#define LGA_PAD_SHARED_PLAIN    6u              /* ... that makes one of the AoC's shared pads the main CPU's plain pad */
#define LGA_PAD_AOC_SHARED      18u             /* how many pads of the AoC's controller have a second page */

/* the pin controllers this kernel reaches; hakios.lga_gpio.c says where each is */
enum lga_gpio_bank { LGA_GPIO_CPM, LGA_GPIO_HSION, LGA_GPIO_HSIOS, LGA_GPIO_LSION, LGA_GPIO_LSIOE, LGA_GPIO_LSIOS, LGA_GPIO_AOC, LGA_GPIO_BANKS };

struct lga_pads {
	uint32_t (*rd32)(void *ctx, uint32_t off);
	void (*wr32)(void *ctx, uint32_t off, uint32_t v);
	void *ctx;
	uint32_t pads;                          /* how many the mapping holds */
};

struct lga_pad_state {
	uint32_t function;                      /* DMUXSEL as read */
	uint8_t pull;
	bool driven, out_level, level;
};

static inline bool
lga_pad_ok(const struct lga_pads *b, uint32_t pad)
{
	return b != NULL && b->rd32 != NULL && b->wr32 != NULL && pad < b->pads;
}

/*
 * A plain pad's interrupt: its line to the GIC up while the pad is low, once what was caught before is cleared. Refused
 * for a pad on another function or driven from here: the line would say nothing about what is at the pad.
 */
static inline bool
lga_pad_low_irq(const struct lga_pads *b, uint32_t pad)
{
	uint32_t base = pad * LGA_PAD_STRIDE;
	if (!lga_pad_ok(b, pad) || b->rd32(b->ctx, base + LGA_PAD_DMUXSEL) != 1u << LGA_PAD_PLAIN ||
	    (b->rd32(b->ctx, base + LGA_PAD_TXDATA) & LGA_PAD_TX_OE)) {
		return false;
	}
	b->wr32(b->ctx, base + LGA_PAD_IMR, 0);
	b->wr32(b->ctx, base + LGA_PAD_RXDATA, (b->rd32(b->ctx, base + LGA_PAD_RXDATA) & ~LGA_PAD_RX_TRIGGER_MASK) | LGA_PAD_RX_WHILE_LOW);
	b->wr32(b->ctx, base + LGA_PAD_ISR, 1);
	b->wr32(b->ctx, base + LGA_PAD_ISR_OVF, 1);
	b->wr32(b->ctx, base + LGA_PAD_IER, 1);
	b->wr32(b->ctx, base + LGA_PAD_IMR, 1);
	return true;
}

/* what was caught cleared, after the chip behind the pad was served: a pad that is still low is caught again at once */
static inline bool
lga_pad_irq_done(const struct lga_pads *b, uint32_t pad)
{
	if (!lga_pad_ok(b, pad)) {
		return false;
	}
	b->wr32(b->ctx, pad * LGA_PAD_STRIDE + LGA_PAD_ISR, 1);
	b->wr32(b->ctx, pad * LGA_PAD_STRIDE + LGA_PAD_ISR_OVF, 1);
	return true;
}

static inline bool
lga_pad_no_irq(const struct lga_pads *b, uint32_t pad)
{
	if (!lga_pad_ok(b, pad)) {
		return false;
	}
	b->wr32(b->ctx, pad * LGA_PAD_STRIDE + LGA_PAD_IMR, 0);
	b->wr32(b->ctx, pad * LGA_PAD_STRIDE + LGA_PAD_IER, 0);
	return true;
}

/*
 * Where a register of the AoC's controller is: false, in the first block, at the offset asked for; true, in the second
 * block, at *second. The second block's pages are in the order of the list (the device tree's "shared-pads").
 */
static inline bool
lga_pad_aoc_second(uint32_t off, uint32_t *second)
{
	static const uint8_t shared[LGA_PAD_AOC_SHARED] = {
		12, 13, 14, 15, 16, 17, 22, 23, 24, 25, 41, 42, 55, 56, 57, 58, 65, 66
	};
	if (off % LGA_PAD_STRIDE <= LGA_PAD_DMUXSEL) {
		return false;
	}
	for (uint32_t i = 0; i < LGA_PAD_AOC_SHARED; i++) {
		if (shared[i] == off / LGA_PAD_STRIDE) {
			*second = i * LGA_PAD_STRIDE + off % LGA_PAD_STRIDE;
			return true;
		}
	}
	return false;
}

/* reading only */
static inline bool
lga_pad_read(const struct lga_pads *b, uint32_t pad, struct lga_pad_state *s)
{
	if (!lga_pad_ok(b, pad)) {
		return false;
	}
	uint32_t base = pad * LGA_PAD_STRIDE, tx = b->rd32(b->ctx, base + LGA_PAD_TXDATA);
	s->function = b->rd32(b->ctx, base + LGA_PAD_DMUXSEL);
	s->pull = (uint8_t)(tx & LGA_PAD_TX_PULL_MASK);
	s->driven = (tx & LGA_PAD_TX_OE) != 0;
	s->out_level = (tx & LGA_PAD_TX_DOUT) != 0;
	s->level = (b->rd32(b->ctx, base + LGA_PAD_RXDATA) & LGA_PAD_RX_LEVEL) != 0;
	return true;
}

/* the pad driven to a level: one write, the pull kept */
static inline bool
lga_pad_drive(const struct lga_pads *b, uint32_t pad, bool high)
{
	if (!lga_pad_ok(b, pad)) {
		return false;
	}
	uint32_t off = pad * LGA_PAD_STRIDE + LGA_PAD_TXDATA;
	uint32_t tx = b->rd32(b->ctx, off) & LGA_PAD_TX_PULL_MASK;
	b->wr32(b->ctx, off, tx | LGA_PAD_TX_OE | (high ? LGA_PAD_TX_DOUT : 0));
	return true;
}

/* the pad let go: no longer driven, the pull and the level last written kept */
static inline bool
lga_pad_release(const struct lga_pads *b, uint32_t pad)
{
	if (!lga_pad_ok(b, pad)) {
		return false;
	}
	uint32_t off = pad * LGA_PAD_STRIDE + LGA_PAD_TXDATA;
	b->wr32(b->ctx, off, b->rd32(b->ctx, off) & (LGA_PAD_TX_PULL_MASK | LGA_PAD_TX_DOUT));
	return true;
}

/*
 * A wire that several chips share and nobody drives high (I2C's two): low is driven, high is letting go, and the pull
 * brings it up. One write, the pull kept, and the level to drive is always low, so that no chip is ever driven against
 */
static inline bool
lga_pad_open_drain(const struct lga_pads *b, uint32_t pad, bool high)
{
	if (!lga_pad_ok(b, pad)) {
		return false;
	}
	uint32_t off = pad * LGA_PAD_STRIDE + LGA_PAD_TXDATA;
	b->wr32(b->ctx, off, (b->rd32(b->ctx, off) & LGA_PAD_TX_PULL_MASK) | (high ? 0 : LGA_PAD_TX_OE));
	return true;
}

/* the pad's own pull: LGA_PAD_PULL_*; nothing else of the pad changes */
static inline bool
lga_pad_pull(const struct lga_pads *b, uint32_t pad, uint8_t pull)
{
	if (!lga_pad_ok(b, pad) || pull > LGA_PAD_TX_PULL_MASK) {
		return false;
	}
	uint32_t off = pad * LGA_PAD_STRIDE + LGA_PAD_TXDATA, tx = b->rd32(b->ctx, off);
	b->wr32(b->ctx, off, (tx & (LGA_PAD_TX_DOUT | LGA_PAD_TX_OE)) | pull);
	return true;
}

/* a pad of the standard kind lets the level at the pad in, for the block that has it: nothing else of PARAM changes */
static inline bool
lga_pad_input(const struct lga_pads *b, uint32_t pad)
{
	if (!lga_pad_ok(b, pad)) {
		return false;
	}
	uint32_t off = pad * LGA_PAD_STRIDE + LGA_PAD_PARAM, param = b->rd32(b->ctx, off);
	if (!(param & LGA_PAD_PARAM_INPUT)) {
		b->wr32(b->ctx, off, param | LGA_PAD_PARAM_INPUT);
	}
	return true;
}

/* which of its functions the pad is on, from DMUXSEL as read; LGA_PAD_FUNCTIONS if that is not one bit of the nine */
static inline uint32_t
lga_pad_function_of(uint32_t dmuxsel)
{
	for (uint32_t n = 0; n < LGA_PAD_FUNCTIONS; n++) {
		if (dmuxsel == (1u << n)) {
			return n;
		}
	}
	return LGA_PAD_FUNCTIONS;
}

/* the pad put on its n-th function: refused while the pad is driven from here, or for a function no pad has */
static inline bool
lga_pad_function(const struct lga_pads *b, uint32_t pad, uint32_t n)
{
	if (!lga_pad_ok(b, pad) || n >= LGA_PAD_FUNCTIONS) {
		return false;
	}
	uint32_t base = pad * LGA_PAD_STRIDE;
	if (b->rd32(b->ctx, base + LGA_PAD_TXDATA) & LGA_PAD_TX_OE) {
		return false;
	}
	b->wr32(b->ctx, base + LGA_PAD_DMUXSEL, 1u << n);
	return true;
}

#endif /* _HAKIOS_LGA_PAD_H_ */
