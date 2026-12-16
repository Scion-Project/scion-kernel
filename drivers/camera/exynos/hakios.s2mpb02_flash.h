/* SPDX-License-Identifier: MIT-0 */
/*
 * The Galaxy S9's flashlight on iOS 27: the rules of the S2MPB02's flash-LED block, as a torch only, in plain C with no
 * kernel. The iOS 27 fork's driver (bsd/dev/starlte_torch.c, boot-arg torch=1) asks these functions;
 * tools/s2mpb02_flash_test.c checks them on a computer (tools/s2mpb02-flash-test.sh). The facts are those of the iOS 16.5
 * driver (drivers/camera/exynos/hakios.s2mpb02_torch.c), from the phone's device tree and Samsung's leds-s2mpb02.c and
 * s2mpb02-private.h (GPL: read for the facts, not copied).
 *
 * The S2MPB02 (I2C 0x59 on hsi2c@10920000, USI10 of PERIC1) is the camera's PMIC: it makes the cameras' supplies, the
 * rear lens motor's, the grip sensor's and the proximity LED's, and drives the rear flash LED. Its flash block is four
 * registers; of them the torch needs these bits and nothing else:
 *     FLED_CTRL1 0x12  bits 7:6 (00: the LED on and off from the SoC's pins) and bit 3 (clear: not the low-voltage mode)
 *     FLED_CTRL2 0x13  the whole register, and only Android's value on the S9, 0x38
 *     FLED_CUR1  0x14  bits 3:0, the TORCH current, 20 mA a step: at least 1, never above S2MPB02_TORCH_CODE_CAP
 *     FLED_TIME1 0x15  bits 3:0, the torch's own timer (0xF, Android's)
 * The flash current (FLED_CUR1 bits 7:4) and the flash timer (FLED_TIME1 bits 7:4) are not on the list: this is never a
 * camera flash. s2mpb02_flash_set_bits() refuses, before the bus is touched, any other address, register, bit or value;
 * every change is read first, written with the other bits as read, and read back.
 *
 * The light itself is the SoC's pins (torch1 gpg2-4 high, flash1 gpg3-5 low; both low is dark): a restart puts it out.
 * The flash pin is never raised. On for at most torch_max_s at a time (default 30 s, never above 120), then dark until
 * asked anew; dark while the battery is at 45 C or more; with no battery temperature known (the charger driver off), on
 * for at most 30 s at a time whatever torch_max_s says.
 */
#ifndef HAKIOS_S2MPB02_FLASH_H
#define HAKIOS_S2MPB02_FLASH_H

#include <stdbool.h>
#include <stdint.h>

#define S2MPB02_CHIP                    0x59
#define S2MPB02_REG_ID                  0x00
#define S2MPB02_FLED_CTRL1              0x12
#define S2MPB02_FLED_CTRL2              0x13
#define S2MPB02_FLED_CUR1               0x14
#define S2MPB02_FLED_TIME1              0x15
#define S2MPB02_FLED_CTRL2_ANDROID      0x38    /* what Android leaves in FLED_CTRL2 on the S9 */
#define S2MPB02_TORCH_TIMER             0x0F    /* FLED_TIME1 [3:0], Android's */

#define S2MPB02_TORCH_MA_STEP           20u
#define S2MPB02_TORCH_CODE_DEFAULT      2u      /* 40 mA */
#define S2MPB02_TORCH_CODE_CAP          3u      /* 60 mA: Android's own flashlight on the S9; the LED takes 1.25 A flashes */

struct s2mpb02_flash_reg {
	uint8_t reg, mask;
};

static const struct s2mpb02_flash_reg s2mpb02_flash_allowed[] = {
	{ S2MPB02_FLED_CTRL1, 0xC8 },
	{ S2MPB02_FLED_CTRL2, 0xFF },
	{ S2MPB02_FLED_CUR1, 0x0F },
	{ S2MPB02_FLED_TIME1, 0x0F },
};
#define S2MPB02_FLASH_NALLOWED (sizeof(s2mpb02_flash_allowed) / sizeof(s2mpb02_flash_allowed[0]))

/*
 * true when the bits of `mask` of `reg` at `addr` may be set to those of `value`: the register and every bit of the mask
 * on the list, and the value one the torch uses (CTRL1's bits 0, CTRL2 only 0x38, a torch current of 1 to the cap, the
 * torch timer only 0xF). An empty mask changes nothing: false.
 */
static inline bool
s2mpb02_flash_may_write(uint8_t addr, uint8_t reg, uint8_t mask, uint8_t value)
{
	bool listed = false;

	if (addr != S2MPB02_CHIP || mask == 0) {
		return false;
	}
	for (unsigned i = 0; i < S2MPB02_FLASH_NALLOWED; i++) {
		if (s2mpb02_flash_allowed[i].reg == reg && (mask & (uint8_t)~s2mpb02_flash_allowed[i].mask) == 0) {
			listed = true;
		}
	}
	if (!listed) {
		return false;
	}
	switch (reg) {
	case S2MPB02_FLED_CTRL1:
		return (value & mask) == 0;
	case S2MPB02_FLED_CTRL2:
		return mask == 0xFF && value == S2MPB02_FLED_CTRL2_ANDROID;
	case S2MPB02_FLED_CUR1:
		return mask == 0x0F && (value & 0x0F) >= 1 && (value & 0x0F) <= S2MPB02_TORCH_CODE_CAP;
	case S2MPB02_FLED_TIME1:
		return mask == 0x0F && (value & 0x0F) == S2MPB02_TORCH_TIMER;
	}
	return false;
}

/* the bus as the driver gives it: one-byte reads and writes of a register, 0 on success */
struct s2mpb02_flash_bus {
	void *ctx;
	int (*read)(void *ctx, uint8_t addr, uint8_t reg, uint8_t *value);
	int (*write)(void *ctx, uint8_t addr, uint8_t reg, uint8_t value);
};

enum {
	S2MPB02_FLASH_OK = 0,
	S2MPB02_FLASH_REFUSED,          /* not on the list, or not a value the torch uses: the bus was not touched */
	S2MPB02_FLASH_BUS,
	S2MPB02_FLASH_READBACK,
};

/* the bits of `mask` of `reg` set to those of `value`, the other bits as read; read back. Refused unless may_write(). */
static inline int
s2mpb02_flash_set_bits(const struct s2mpb02_flash_bus *bus, uint8_t addr, uint8_t reg, uint8_t mask, uint8_t value,
    uint8_t *was, uint8_t *now)
{
	uint8_t before = 0, want, back = 0;

	if (!s2mpb02_flash_may_write(addr, reg, mask, value)) {
		return S2MPB02_FLASH_REFUSED;
	}
	if (bus->read(bus->ctx, addr, reg, &before) != 0) {
		return S2MPB02_FLASH_BUS;
	}
	if (was != NULL) {
		*was = before;
	}
	want = (uint8_t)((before & (uint8_t)~mask) | (value & mask));
	if (want != before && bus->write(bus->ctx, addr, reg, want) != 0) {
		return S2MPB02_FLASH_BUS;
	}
	if (bus->read(bus->ctx, addr, reg, &back) != 0) {
		return S2MPB02_FLASH_BUS;
	}
	if (now != NULL) {
		*now = back;
	}
	return back == want ? S2MPB02_FLASH_OK : S2MPB02_FLASH_READBACK;
}

/*
 * The set-up, once, at start, in this order (Android's way of lighting it from the pins): not the low-voltage mode, the
 * torch current, the torch timer, on and off from the pins, FLED_CTRL2. S2MPB02_FLASH_OK or the first failure (*step
 * the index of the step that failed).
 */
static inline int
s2mpb02_flash_setup(const struct s2mpb02_flash_bus *bus, uint32_t code, unsigned *step)
{
	const struct {
		uint8_t reg, mask, value;
	} steps[] = {
		{ S2MPB02_FLED_CTRL1, 0x08, 0x00 },
		{ S2MPB02_FLED_CUR1, 0x0F, (uint8_t)code },
		{ S2MPB02_FLED_TIME1, 0x0F, S2MPB02_TORCH_TIMER },
		{ S2MPB02_FLED_CTRL1, 0xC0, 0x00 },
		{ S2MPB02_FLED_CTRL2, 0xFF, S2MPB02_FLED_CTRL2_ANDROID },
	};

	for (unsigned i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
		int r = s2mpb02_flash_set_bits(bus, S2MPB02_CHIP, steps[i].reg, steps[i].mask, steps[i].value, NULL, NULL);

		if (r != S2MPB02_FLASH_OK) {
			if (step != NULL) {
				*step = i;
			}
			return r;
		}
	}
	return S2MPB02_FLASH_OK;
}

/* torch_ma=N as the driver keeps it: the code of the nearest step not above N, 1 at least, the cap at most; 0: default */
static inline uint32_t
s2mpb02_torch_code(uint32_t ma)
{
	uint32_t code;

	if (ma == 0) {
		return S2MPB02_TORCH_CODE_DEFAULT;
	}
	code = ma / S2MPB02_TORCH_MA_STEP;
	return code < 1 ? 1 : code > S2MPB02_TORCH_CODE_CAP ? S2MPB02_TORCH_CODE_CAP : code;
}

/* ---- when it is lit ------------------------------------------------------------------------------------------- */

#define S2MPB02_TORCH_SECS_DEFAULT      30u
#define S2MPB02_TORCH_SECS_HARD         120u
#define S2MPB02_TORCH_SECS_LEAST        5u
#define S2MPB02_TORCH_SECS_NO_TEMP      30u     /* no battery temperature known: at most this, whatever torch_max_s says */
#define S2MPB02_TORCH_HOT_DC            450     /* tenths of a degree: dark at 45 C and above */
#define S2MPB02_TORCH_NO_TEMP_DC        (-2730) /* the charger driver's "not read" */

/* torch_max_s=N as the driver keeps it */
static inline uint32_t
s2mpb02_torch_secs(uint32_t asked)
{
	if (asked == 0) {
		return S2MPB02_TORCH_SECS_DEFAULT;
	}
	return asked > S2MPB02_TORCH_SECS_HARD ? S2MPB02_TORCH_SECS_HARD :
	       asked < S2MPB02_TORCH_SECS_LEAST ? S2MPB02_TORCH_SECS_LEAST : asked;
}

struct s2mpb02_torch_state {
	uint32_t max_s;                 /* from s2mpb02_torch_secs() */
	bool on;
	uint64_t on_since_us;
	uint32_t seq_done;              /* the request that timed out or was refused hot: dark until another */
	uint32_t timeouts, hot;         /* for the log */
};

enum {
	S2MPB02_TORCH_DARK = 0,
	S2MPB02_TORCH_LIT,
};

enum {
	S2MPB02_WHY_ASKED = 0,          /* as asked (on or off) */
	S2MPB02_WHY_TIMEOUT,            /* on too long: dark until asked anew */
	S2MPB02_WHY_HOT,                /* the battery at 45 C or more: dark until asked anew */
};

/*
 * Lit or dark at `now_us`, given the last request (`level` 0 to 1000, any level above 0 is on at the fixed current; `seq`
 * counts requests, from 1) and the battery's temperature in tenths of a degree (S2MPB02_TORCH_NO_TEMP_DC if not known). *why
 * (may be NULL) says why it is dark when it was asked to be lit.
 */
static inline int
s2mpb02_torch_step(struct s2mpb02_torch_state *s, uint64_t now_us, uint32_t level, uint32_t seq, int32_t batt_dc, int *why)
{
	uint64_t limit_us = (uint64_t)s2mpb02_torch_secs(s->max_s) * 1000000u;
	bool known = batt_dc > S2MPB02_TORCH_NO_TEMP_DC;

	if (why != NULL) {
		*why = S2MPB02_WHY_ASKED;
	}
	if (!known && limit_us > (uint64_t)S2MPB02_TORCH_SECS_NO_TEMP * 1000000u) {
		limit_us = (uint64_t)S2MPB02_TORCH_SECS_NO_TEMP * 1000000u;
	}
	if (level == 0 || seq == s->seq_done) {
		s->on = false;
		return S2MPB02_TORCH_DARK;
	}
	if (known && batt_dc >= S2MPB02_TORCH_HOT_DC) {
		s->on = false;
		s->seq_done = seq;
		s->hot++;
		if (why != NULL) {
			*why = S2MPB02_WHY_HOT;
		}
		return S2MPB02_TORCH_DARK;
	}
	if (!s->on) {
		s->on = true;
		s->on_since_us = now_us;
	}
	if (now_us < s->on_since_us || now_us - s->on_since_us >= limit_us) {
		s->on = false;
		s->seq_done = seq;
		s->timeouts++;
		if (why != NULL) {
			*why = S2MPB02_WHY_TIMEOUT;
		}
		return S2MPB02_TORCH_DARK;
	}
	return S2MPB02_TORCH_LIT;
}

#endif /* HAKIOS_S2MPB02_FLASH_H */
