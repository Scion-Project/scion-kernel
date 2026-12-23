/*
 * The Pixel 10's pads: the pin controllers of the Tensor G5 this kernel reaches, each mapped the first time a pad of
 * it is asked for. The pad itself is plain C beside this file (hakios.lga_pad.h), run on a computer against a made-up
 * controller (tools/lga-pcie-test.sh). This file is where the controllers are, and the policy.
 *
 * What is where (the phone's stock device tree, Google's factory image CP3A.261005.005):
 *   cpm_pinctrl    0x05280000  57 pads  always powered: the keys (0x30 power, 0x33 volume down, 0x34 volume up),
 *                                       the GNSS chip's line (0x14), the USB-C port controller's (0x27)
 *   hsion_pinctrl  0x0c580000  12 pads  in HSIO_N: PERST# of the modem's PCIe port (2)
 *   hsios_pinctrl  0x3c590000  15 pads  in HSIO_S: PERST# of the Wi-Fi port (0x0b), Wi-Fi's power (0x0d)
 *   lsion_pinctrl  0x0da00000   8 pads  in LSIO_N: the chip selects of its SPI buses (3: bus 15, the modem's boot bus),
 *                                       the speaker amplifiers' reset (6)
 *   lsioe_pinctrl  0x3a200000  32 pads  in LSIO_E: the camera flash's I2C bus (0 and 1: clock and data of bus 7), the
 *                                       phone's line to the GNSS chip (18)
 *   lsios_pinctrl  0x3be00000  55 pads  in LSIO_S: the camera flash's enable (22), the GNSS chip's SPI bus (50 to 52,
 *                                       select 53)
 *   aoc_pinctrl    0x0b400000  91 pads  in the AoC's subsystem, and the second page of its 18 shared pads at 0x052b9000,
 *                                       always powered: the speaker amplifiers' SPI bus (43 to 45, selects 41 and 42),
 *                                       the touch chip's (71 to 73, select 74) and its interrupt (65), the
 *                                       sensors' three I2C buses (33 to 36, 67 and 68)
 *
 *   lga_gpio=1   pads may be read; the three keys are read once and said
 *   lga_gpio=2   ... and the kernel's other drivers may drive pads and have their interrupts (hakios.lga_gpio.h)
 * Nothing is mapped without lga_gpio=. A pad's function (its mux) is as the boot loader left it unless a driver asks
 * for another (hakios_lga_gpio_function, also lga_gpio=2), which is said with what it was; it is also said when a pad
 * is first driven, so that a pad on another function shows in the log.
 *
 * Sources: hakios.lga_pad.h says where the registers are from; the device tree for the addresses and the pads.
 * Compiled against stand-ins of the kernel's headers only. Not run on a phone.
 */

#include <stdint.h>
#include <kern/locks.h>
#include <kern/startup.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.lga_gpio.h"

static struct bank {
	const char *name;
	uint64_t pa;
	uint32_t pads;
	vm_offset_t va;
	uint64_t second_pa;                     /* the shared pads' second pages: the AoC's controller alone */
	vm_offset_t second_va;
} banks[LGA_GPIO_BANKS] = {
	[LGA_GPIO_CPM] = { "cpm", 0x05280000ULL, 57, 0, 0, 0 },
	[LGA_GPIO_HSION] = { "hsion", 0x0c580000ULL, 12, 0, 0, 0 },
	[LGA_GPIO_HSIOS] = { "hsios", 0x3c590000ULL, 15, 0, 0, 0 },
	[LGA_GPIO_LSION] = { "lsion", 0x0da00000ULL, 8, 0, 0, 0 },
	[LGA_GPIO_LSIOE] = { "lsioe", 0x3a200000ULL, 32, 0, 0, 0 },
	[LGA_GPIO_LSIOS] = { "lsios", 0x3be00000ULL, 55, 0, 0, 0 },
	[LGA_GPIO_AOC] = { "aoc", 0x0b400000ULL, 91, 0, 0x052b9000ULL, 0 },
};

static LCK_GRP_DECLARE(gpio_group, "hakios.lga_gpio");
static LCK_MTX_DECLARE(gpio_lock, &gpio_group);          /* the mappings, and a pad's read-then-write */
static uint32_t mode;

static volatile uint32_t *
bank_reg(const struct bank *b, uint32_t off)
{
	uint32_t second;
	if (b->second_va != 0 && lga_pad_aoc_second(off, &second)) {
		return (volatile uint32_t *)(b->second_va + second);
	}
	return (volatile uint32_t *)(b->va + off);
}

static uint32_t
bank_rd(void *ctx, uint32_t off)
{
	return *bank_reg(ctx, off);
}

static void
bank_wr(void *ctx, uint32_t off, uint32_t v)
{
	*bank_reg(ctx, off) = v;
}

/* with the lock held */
static const char *
reach(enum lga_gpio_bank bank, uint32_t pad, uint32_t need, struct lga_pads *b)
{
	if (mode < need) {
		return need == 2 ? "lga_gpio=2 is not on the command line" : "lga_gpio= is not on the command line";
	}
	if ((unsigned)bank >= LGA_GPIO_BANKS || pad >= banks[bank].pads) {
		return "no such pad";
	}
	if (banks[bank].second_pa != 0 && banks[bank].second_va == 0) {
		banks[bank].second_va = ml_io_map((vm_offset_t)banks[bank].second_pa, LGA_PAD_AOC_SHARED * LGA_PAD_STRIDE);
		if (banks[bank].second_va == 0) {
			return "the pin controller's shared pads could not be mapped";
		}
	}
	if (banks[bank].va == 0) {
		banks[bank].va = ml_io_map((vm_offset_t)banks[bank].pa, banks[bank].pads * LGA_PAD_STRIDE);
		if (banks[bank].va == 0) {
			return "the pin controller could not be mapped";
		}
	}
	*b = (struct lga_pads){ bank_rd, bank_wr, &banks[bank], banks[bank].pads };
	return NULL;
}

const char *
hakios_lga_gpio_read(enum lga_gpio_bank bank, uint32_t pad, struct lga_pad_state *state)
{
	struct lga_pads b;
	lck_mtx_lock(&gpio_lock);
	const char *why = reach(bank, pad, 1, &b);
	if (why == NULL && !lga_pad_read(&b, pad, state)) {
		why = "no such pad";
	}
	lck_mtx_unlock(&gpio_lock);
	return why;
}

const char *
hakios_lga_gpio_drive(enum lga_gpio_bank bank, uint32_t pad, bool high)
{
	struct lga_pads b;
	struct lga_pad_state was;
	lck_mtx_lock(&gpio_lock);
	const char *why = reach(bank, pad, 2, &b);
	if (why == NULL) {
		if (lga_pad_read(&b, pad, &was) && !was.driven) {
			say("lga_gpio: %s pad %u driven for the first time: function %x, pull %u, at the pad %u\n",
			    banks[bank].name, pad, was.function, was.pull, was.level);
		}
		if (!lga_pad_drive(&b, pad, high)) {
			why = "no such pad";
		}
	}
	lck_mtx_unlock(&gpio_lock);
	return why;
}

const char *
hakios_lga_gpio_function(enum lga_gpio_bank bank, uint32_t pad, uint32_t function)
{
	struct lga_pads b;
	struct lga_pad_state was;
	lck_mtx_lock(&gpio_lock);
	const char *why = reach(bank, pad, 2, &b);
	if (why == NULL && lga_pad_read(&b, pad, &was) && lga_pad_function_of(was.function) != function) {
		say("lga_gpio: %s pad %u from function word %x to function %u\n", banks[bank].name, pad, was.function, function);
		if (!lga_pad_function(&b, pad, function)) {
			why = was.driven ? "the pad is driven from here: not handed to another function" : "no such function";
		}
	}
	lck_mtx_unlock(&gpio_lock);
	return why;
}

const char *
hakios_lga_gpio_release(enum lga_gpio_bank bank, uint32_t pad)
{
	struct lga_pads b;
	lck_mtx_lock(&gpio_lock);
	const char *why = reach(bank, pad, 2, &b);
	if (why == NULL && !lga_pad_release(&b, pad)) {
		why = "no such pad";
	}
	lck_mtx_unlock(&gpio_lock);
	return why;
}

const char *
hakios_lga_gpio_open_drain(enum lga_gpio_bank bank, uint32_t pad, bool high)
{
	struct lga_pads b;
	lck_mtx_lock(&gpio_lock);
	const char *why = reach(bank, pad, 2, &b);
	if (why == NULL && !lga_pad_open_drain(&b, pad, high)) {
		why = "no such pad";
	}
	lck_mtx_unlock(&gpio_lock);
	return why;
}

const char *
hakios_lga_gpio_pull(enum lga_gpio_bank bank, uint32_t pad, uint8_t pull)
{
	struct lga_pads b;
	lck_mtx_lock(&gpio_lock);
	const char *why = reach(bank, pad, 2, &b);
	if (why == NULL && !lga_pad_pull(&b, pad, pull)) {
		why = "no such pad or pull";
	}
	lck_mtx_unlock(&gpio_lock);
	return why;
}

const char *
hakios_lga_gpio_input(enum lga_gpio_bank bank, uint32_t pad)
{
	struct lga_pads b;
	lck_mtx_lock(&gpio_lock);
	const char *why = reach(bank, pad, 2, &b);
	if (why == NULL && !lga_pad_input(&b, pad)) {
		why = "no such pad";
	}
	lck_mtx_unlock(&gpio_lock);
	return why;
}

const char *
hakios_lga_gpio_low_irq(enum lga_gpio_bank bank, uint32_t pad)
{
	struct lga_pads b;
	lck_mtx_lock(&gpio_lock);
	const char *why = reach(bank, pad, 2, &b);
	if (why == NULL && !lga_pad_low_irq(&b, pad)) {
		why = "not a plain pad, or one that is driven from here";
	}
	lck_mtx_unlock(&gpio_lock);
	return why;
}

const char *
hakios_lga_gpio_irq_done(enum lga_gpio_bank bank, uint32_t pad)
{
	struct lga_pads b;
	lck_mtx_lock(&gpio_lock);
	const char *why = reach(bank, pad, 2, &b);
	if (why == NULL && !lga_pad_irq_done(&b, pad)) {
		why = "no such pad";
	}
	lck_mtx_unlock(&gpio_lock);
	return why;
}

const char *
hakios_lga_gpio_no_irq(enum lga_gpio_bank bank, uint32_t pad)
{
	struct lga_pads b;
	lck_mtx_lock(&gpio_lock);
	const char *why = reach(bank, pad, 2, &b);
	if (why == NULL && !lga_pad_no_irq(&b, pad)) {
		why = "no such pad";
	}
	lck_mtx_unlock(&gpio_lock);
	return why;
}

__startup_func
static void
lga_gpio_init(void)
{
	static const struct { uint32_t pad; const char *name; } keys[] = { { 0x30, "power" }, { 0x33, "volume down" }, { 0x34, "volume up" } };
	if (!PE_parse_boot_argn("lga_gpio", &mode, sizeof(mode)) || mode == 0) {
		return;
	}
	for (unsigned i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		struct lga_pad_state s;
		const char *why = hakios_lga_gpio_read(LGA_GPIO_CPM, keys[i].pad, &s);
		if (why != NULL) {
			say("lga_gpio: %s\n", why);
			mode = 0;
			return;
		}
		say("lga_gpio: the %s key (cpm pad %x): function %x, pull %u, %s\n", keys[i].name, keys[i].pad, s.function, s.pull,
		    s.level ? "not pressed" : "pressed");
	}
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, lga_gpio_init);
