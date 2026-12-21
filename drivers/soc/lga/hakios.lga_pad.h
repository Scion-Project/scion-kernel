/*
 * One pad of the Tensor G5's pin controllers, in plain C with no kernel headers so that tools/lga_pcie_test.c runs it
 * against a made-up controller on a computer (tools/lga-pcie-test.sh). Every pin controller of the SoC is the same
 * block: one page of registers per pad, the pads in the order of the device tree's pin numbers.
 *
 *   +0x00 PARAM    drive strength and the input enable; their bits differ between kinds of pad, so not touched here
 *   +0x04 DMUXSEL  which function has the pad: one bit set, bit n the pad's n-th function of at most nine. Function 0
 *                  is the pad as a plain pad on every controller; the others are per controller and per pad
 *   +0x08 TXDATA   1:0 the pull (0 none, 1 down, 2 up, 3 strong up), bit 2 the level driven, bit 3 output enable
 *   +0x10 RXDATA   bit 0 the level at the pad
 *
 * A pad is driven by one write that sets the level and the output enable together and leaves the pull as it was, so
 * that it never drives the old level for a moment. A pad is handed to a block (its second, third ... function) or
 * taken back (function 0) only while this kernel is not driving it, so that a pad driven as a plain pad never fights
 * the block it is handed to. A controller's registers are only there while its subsystem has power; that is the
 * caller's to know.
 *
 * Sources: the register offsets, the fields of TXDATA and RXDATA and DMUXSEL's one bit per function are facts read
 * from Google's GPL-2.0 pin controller driver for the SoC (drivers/pinctrl/google); none of its code is here. Not yet run on a phone.
 */
#ifndef _HAKIOS_LGA_PAD_H_
#define _HAKIOS_LGA_PAD_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LGA_PAD_STRIDE          0x1000u
#define LGA_PAD_DMUXSEL         0x04
#define LGA_PAD_TXDATA          0x08
#define LGA_PAD_RXDATA          0x10
#define LGA_PAD_TX_PULL_MASK    0x3u
#define LGA_PAD_TX_DOUT         (1u << 2)
#define LGA_PAD_TX_OE           (1u << 3)
#define LGA_PAD_RX_LEVEL        (1u << 0)
#define LGA_PAD_FUNCTIONS       9u              /* at most, on any pad */
#define LGA_PAD_PLAIN           0u              /* the function that makes it a plain pad */

/* the pin controllers this kernel reaches; hakios.lga_gpio.c says where each is */
enum lga_gpio_bank { LGA_GPIO_CPM, LGA_GPIO_HSION, LGA_GPIO_HSIOS, LGA_GPIO_LSION, LGA_GPIO_LSIOE, LGA_GPIO_LSIOS, LGA_GPIO_BANKS };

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
