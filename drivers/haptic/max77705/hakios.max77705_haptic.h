/* SPDX-License-Identifier: MIT-0 */
/*
 * The Galaxy S9's vibration motor on iOS 27: the rules of the MAX77705's haptic block, in plain C with no kernel. The iOS 27
 * fork's driver (bsd/dev/starlte_haptic.c, boot-arg haptics=1) asks these functions; tools/max77705_haptic_test.c checks them
 * on a computer (tools/max77705-haptic-test.sh). The facts are those of the iOS 16.5 driver's motor block
 * (drivers/power/max77705/hakios.max77705.c, max77705_haptic=1, felt on a phone on 1 November 2026), which came from the
 * phone's device tree (/haptic, its PWM and pins) and the S9 kernel's max77705_haptic.c, sec_haptic.c and pwm-samsung.c
 * (GPL: read for the facts, not copied).
 *
 * The motor is an LRA driven by the haptic block of the MAX77705 (the chip's "top", I2C 0x66), its strength the duty of a
 * PWM of the SoC: channel 1 of pwm@10510000 at 20.48 kHz (a period of 48828 ns), which the block divides by 128 to drive
 * the motor at 160 Hz. 50 % duty does not drive it; the further from 50 %, the stronger; 70 % (34179 ns) is as far as
 * Samsung goes.
 *
 * THE MAX77705 IS ALSO THE PHONE'S CHARGER (0x69), FUEL GAUGE (0x36) AND USB-C SWITCH (MUIC, 0x25). This file names the
 * only register bits the motor's driver may change, and max77705_haptic_set_bits() is the only way it changes any:
 *     top 0x66, MAINCTRL1 0x02, bit 7        the haptic block's bias
 *     top 0x66, MCONFIG   0x10, bits 7, 6, 1 the motor an LRA, the block enabled, the PWM divided by 128
 * A change of any other address, register or bit is refused before the bus is touched (no read, no write). Every change
 * is read first, written with the other bits as read, and read back; one that does not read back is reported, and the
 * driver stops using the motor for the run.
 *
 * The limits, whatever iOS plays:
 *   - strength 0 to 10000 is 50 % to 70 % duty; the driver's cap is MAX77705_HAPTIC_CAP_DEFAULT unless haptics_max= gives a
 *     lower or higher one, never above 10000 (Samsung's own maximum);
 *   - a run of the motor (iOS playing without a pause of 30 ms) is cut at MAX77705_HAPTIC_RUN_MS_DEFAULT unless haptics_ms=
 *     gives another, never above MAX77705_HAPTIC_RUN_MS_HARD; after a cut the motor stays still for as long again, whatever
 *     iOS plays, so the motor is never driven for more than half of any stretch of time once a run is cut.
 */
#ifndef HAKIOS_MAX77705_HAPTIC_H
#define HAKIOS_MAX77705_HAPTIC_H

#include <stdbool.h>
#include <stdint.h>

/* ---- the chip: the only bits the motor's driver may change ------------------------------------------------------ */

#define MAX77705_HAPTIC_TOP             0x66    /* the chip's top (PMIC) block */
#define MAX77705_HAPTIC_MAINCTRL1       0x02    /* bit 7: the haptic block's bias */
#define MAX77705_HAPTIC_MCONFIG         0x10    /* bit 7 LRA, bit 6 enabled, bit 5 internal PWM (kept clear), bit 1 /128 */
#define MAX77705_HAPTIC_BIAS            0x80
#define MAX77705_HAPTIC_LRA             0x80
#define MAX77705_HAPTIC_ENABLE          0x40
#define MAX77705_HAPTIC_DIV128          0x02

/* the other blocks of the chip, named only so that the test can show they are refused */
#define MAX77705_CHARGER                0x69
#define MAX77705_GAUGE                  0x36
#define MAX77705_MUIC                   0x25

struct max77705_haptic_reg {
	uint8_t addr, reg, mask;
};

static const struct max77705_haptic_reg max77705_haptic_allowed[] = {
	{ MAX77705_HAPTIC_TOP, MAX77705_HAPTIC_MAINCTRL1, MAX77705_HAPTIC_BIAS },
	{ MAX77705_HAPTIC_TOP, MAX77705_HAPTIC_MCONFIG, MAX77705_HAPTIC_LRA | MAX77705_HAPTIC_ENABLE | MAX77705_HAPTIC_DIV128 },
};
#define MAX77705_HAPTIC_NALLOWED (sizeof(max77705_haptic_allowed) / sizeof(max77705_haptic_allowed[0]))

/* true when every bit of `mask` is one the motor's driver may change at `addr`/`reg` (an empty mask changes nothing: false) */
static inline bool
max77705_haptic_may_write(uint8_t addr, uint8_t reg, uint8_t mask)
{
	if (mask == 0) {
		return false;
	}
	for (unsigned i = 0; i < MAX77705_HAPTIC_NALLOWED; i++) {
		const struct max77705_haptic_reg *a = &max77705_haptic_allowed[i];

		if (a->addr == addr && a->reg == reg && (mask & (uint8_t)~a->mask) == 0) {
			return true;
		}
	}
	return false;
}

/*
 * The bus, as the driver gives it: one-byte reads and writes of a register, 0 on success. The driver holds the bus's
 * lock (the charger's and the switch's: starlte_muic_bus_take()) around a call of max77705_haptic_set_bits().
 */
struct max77705_haptic_bus {
	void *ctx;
	int (*read)(void *ctx, uint8_t addr, uint8_t reg, uint8_t *value);
	int (*write)(void *ctx, uint8_t addr, uint8_t reg, uint8_t value);
};

enum {
	MAX77705_HAPTIC_OK = 0,
	MAX77705_HAPTIC_REFUSED,        /* not on the list: the bus was not touched */
	MAX77705_HAPTIC_BUS,            /* a read or the write failed */
	MAX77705_HAPTIC_READBACK,       /* written, but read back as something else */
};

/*
 * The bits of `mask` in `reg` at `addr` set to those of `value`, the other bits as read; read back. *was and *now (either
 * may be NULL) get what was read before and after. Refused, with no bus access at all, unless max77705_haptic_may_write().
 * A register that already reads as wanted is not written.
 */
static inline int
max77705_haptic_set_bits(const struct max77705_haptic_bus *bus, uint8_t addr, uint8_t reg, uint8_t mask, uint8_t value,
    uint8_t *was, uint8_t *now)
{
	uint8_t before = 0, want, back = 0;

	if (!max77705_haptic_may_write(addr, reg, mask)) {
		return MAX77705_HAPTIC_REFUSED;
	}
	if (bus->read(bus->ctx, addr, reg, &before) != 0) {
		return MAX77705_HAPTIC_BUS;
	}
	if (was != NULL) {
		*was = before;
	}
	want = (uint8_t)((before & (uint8_t)~mask) | (value & mask));
	if (want != before && bus->write(bus->ctx, addr, reg, want) != 0) {
		return MAX77705_HAPTIC_BUS;
	}
	if (bus->read(bus->ctx, addr, reg, &back) != 0) {
		return MAX77705_HAPTIC_BUS;
	}
	if (now != NULL) {
		*now = back;
	}
	return back == want ? MAX77705_HAPTIC_OK : MAX77705_HAPTIC_READBACK;
}

/* ---- strength, the PWM ------------------------------------------------------------------------------------------ */

#define MAX77705_HAPTIC_FULL            10000u  /* 70 % duty: Samsung's maximum; never more */
#define MAX77705_HAPTIC_CAP_DEFAULT     6000u   /* 62 % duty, below the 16.5 driver's (which went to FULL) */
#define MAX77705_HAPTIC_FLOOR           3000u   /* the 16.5 driver's: the least a tap is felt at (never above the cap) */
#define MAX77705_HAPTIC_PERIOD_NS       48828u  /* 20.48 kHz */
#define MAX77705_HAPTIC_MAX_DUTY_NS     34179u  /* 70 % of the period */
#define MAX77705_HAPTIC_MIN_COUNT       16u     /* a period of fewer PWM ticks is too coarse: no motor */

/* haptics_max=N as the driver keeps it: 0 (not given) the default, else at most FULL */
static inline uint32_t
max77705_haptic_cap(uint32_t asked)
{
	return asked == 0 ? MAX77705_HAPTIC_CAP_DEFAULT : asked > MAX77705_HAPTIC_FULL ? MAX77705_HAPTIC_FULL : asked;
}

/* the strength for a waveform whose loudest sample is `peak` (of 32768): in proportion, at least the floor, at most the cap */
static inline uint32_t
max77705_haptic_strength(uint32_t peak, uint32_t cap)
{
	uint32_t s, floor;

	cap = cap > MAX77705_HAPTIC_FULL ? MAX77705_HAPTIC_FULL : cap;
	floor = MAX77705_HAPTIC_FLOOR < cap ? MAX77705_HAPTIC_FLOOR : cap;
	peak = peak > 32768u ? 32768u : peak;
	s = (uint32_t)((uint64_t)peak * MAX77705_HAPTIC_FULL / 32768u);
	return s < floor ? floor : s > cap ? cap : s;
}

/*
 * The PWM's two counters for a strength, with a period of `count` ticks (the timer counts down from TCNTB and the output
 * changes at TCMPB; the channel is inverted): 0 is 50 % duty, FULL 70 %, anything above FULL taken as FULL. False when the
 * period is too coarse to use (the counters are then left alone).
 */
static inline bool
max77705_haptic_pwm(uint32_t strength, uint32_t count, uint32_t *tcntb, uint32_t *tcmpb)
{
	uint32_t duty_ns, duty;

	if (count < MAX77705_HAPTIC_MIN_COUNT) {
		return false;
	}
	strength = strength > MAX77705_HAPTIC_FULL ? MAX77705_HAPTIC_FULL : strength;
	duty_ns = MAX77705_HAPTIC_PERIOD_NS / 2 +
	    (MAX77705_HAPTIC_MAX_DUTY_NS - MAX77705_HAPTIC_PERIOD_NS / 2) * strength / MAX77705_HAPTIC_FULL;
	duty = (uint32_t)(((uint64_t)duty_ns * count + MAX77705_HAPTIC_PERIOD_NS / 2) / MAX77705_HAPTIC_PERIOD_NS);
	*tcntb = count - 1;
	*tcmpb = count - duty - 1;
	return true;
}

/* the PWM's period in ticks of a timer running at `tick_hz` (0 when it cannot be worked out) */
static inline uint32_t
max77705_haptic_count(uint32_t tick_hz)
{
	return (uint32_t)(((uint64_t)MAX77705_HAPTIC_PERIOD_NS * tick_hz + 500000000ull) / 1000000000ull);
}

/* ---- when the motor runs ---------------------------------------------------------------------------------------- */

#define MAX77705_HAPTIC_ACTIVE_US       30000u  /* a write that is not silence keeps the motor going this long */
#define MAX77705_HAPTIC_SILENT_BELOW    256u    /* a waveform whose loudest sample is no louder is silence */
#define MAX77705_HAPTIC_RUN_MS_DEFAULT  500u    /* a run is cut here (the 16.5 driver's was 1000) */
#define MAX77705_HAPTIC_RUN_MS_HARD     1000u   /* ... and never later, whatever haptics_ms= says */
#define MAX77705_HAPTIC_RUN_MS_LEAST    20u

/* haptics_ms=N as the driver keeps it */
static inline uint32_t
max77705_haptic_run_ms(uint32_t asked)
{
	if (asked == 0) {
		return MAX77705_HAPTIC_RUN_MS_DEFAULT;
	}
	return asked > MAX77705_HAPTIC_RUN_MS_HARD ? MAX77705_HAPTIC_RUN_MS_HARD :
	       asked < MAX77705_HAPTIC_RUN_MS_LEAST ? MAX77705_HAPTIC_RUN_MS_LEAST : asked;
}

/* the loudest sample of a waveform of one channel, 16-bit (the audio plug-in's actuator writes these) */
static inline uint32_t
max77705_haptic_peak(const int16_t *samples, uint32_t n)
{
	uint32_t peak = 0;

	for (uint32_t i = 0; i < n; i++) {
		uint32_t v = samples[i] < 0 ? (uint32_t)(-(int32_t)samples[i]) : (uint32_t)samples[i];

		peak = v > peak ? v : peak;
	}
	return peak;
}

struct max77705_haptic_state {
	uint32_t cap, run_ms;           /* from max77705_haptic_cap() and _run_ms() */
	bool on;
	uint64_t on_since_us;           /* when this run started */
	uint64_t rest_until_us;         /* after a cut: still until then */
	uint32_t runs, cuts;            /* for the log */
};

enum {
	MAX77705_HAPTIC_STILL = 0,
	MAX77705_HAPTIC_GO,
};

/*
 * What the motor does at `now_us`, given the last time iOS played something that was not silence (`heard_us`, 0 for never)
 * and how loud (`peak`): GO with *strength, or STILL. Called by the driver on every change and every few milliseconds while
 * the motor runs. A time that goes backwards is taken as silence.
 */
static inline int
max77705_haptic_step(struct max77705_haptic_state *s, uint64_t now_us, uint64_t heard_us, uint32_t peak, uint32_t *strength)
{
	bool wanted = heard_us != 0 && heard_us <= now_us && now_us - heard_us < MAX77705_HAPTIC_ACTIVE_US &&
	    now_us >= s->rest_until_us && peak > MAX77705_HAPTIC_SILENT_BELOW;
	uint64_t run_us = (uint64_t)max77705_haptic_run_ms(s->run_ms) * 1000u;

	if (s->on && now_us >= s->on_since_us && now_us - s->on_since_us >= run_us) {
		s->on = false;
		s->cuts++;
		s->rest_until_us = now_us + run_us;
		return MAX77705_HAPTIC_STILL;
	}
	if (!wanted) {
		s->on = false;
		return MAX77705_HAPTIC_STILL;
	}
	if (!s->on) {
		s->on = true;
		s->on_since_us = now_us;
		s->runs++;
	}
	*strength = max77705_haptic_strength(peak, max77705_haptic_cap(s->cap));
	return MAX77705_HAPTIC_GO;
}

#endif /* HAKIOS_MAX77705_HAPTIC_H */
