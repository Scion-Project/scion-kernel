/* SPDX-License-Identifier: MIT-0 */
/*
 * Cirrus Logic's CS40L27 as a vibration motor's driver, in plain C with no kernel: the Pixel 10's haptic chip, played
 * from the waves in its own ROM. The kernel's side is hakios.lga_haptic.c; tools/cs40l27-test.sh runs this file against a
 * model of the chip. The registers and where they are from: hakios.cs40l27_regs.h. When the motor runs, and how hard, is
 * hakios.haptic_request.h's, with the limits below.
 *
 * Played with no firmware file: Google's kernel loads the chip's DSP with a program and a table of waves tuned to the
 * phone (cs40l26.wmfw, cs40l26.bin). They are Google's and Cirrus's and are not here. Without them the chip runs the
 * program in its ROM, which plays 39 waves by number and stops on command; that is what this file uses. What is lost: the
 * waves of any shape (iOS's own waveforms are not followed, only their loudness and length), the gain control, the closed
 * loop on the motor's resonance and the model of its temperature. So the limits here are kept well under Google's.
 *
 * Strength. The ROM's program has no known gain control, so a strength is a ceiling on the boost converter: the amplifier
 * cannot put more across the motor than the boost gives it. 4.5 V at strength 0 (the battery's own voltage: the
 * amplifier cannot be given less) to 8 V at 10000; the driver's cap is 6000, 6.6 V, unless it is asked for more. Google's
 * is 11 V. The boost coil's current is held to 1.5 A (Google's: 2.5 A). A ceiling cuts the top off a wave rather than
 * scaling it, so a weak wave may feel the same at every strength.
 *
 * Length. A wave is started for CS40L27_SLICE_MS at a time and stopped by command; a longer run starts it again. A run is
 * cut at 500 ms unless the driver is asked for another length, never later than 1000 ms, with as long a rest after it.
 *
 * Every write goes through cs40l27_put(), which refuses anything not on the list in cs40l27_may_write() before the bus is
 * touched. The chip's one-time memory, its test key, the DSP's program and core control, its calibration commands and
 * its power-up scripts are not on it. Nothing written here outlasts a reset or the chip's own hibernation, which is why
 * cs40l27_wake() sets everything anew each time.
 *
 * Every function returns NULL when done, else why not, as a sentence for the log.
 */
#ifndef HAKIOS_CS40L27_H
#define HAKIOS_CS40L27_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "hakios.cs40l27_regs.h"
#include "hakios.haptic_request.h"

/* ---- the limits ------------------------------------------------------------------------------------------------- */

#define CS40L27_BOOST_MV_LEAST  4500u           /* strength 0 */
#define CS40L27_BOOST_MV_MOST   8000u           /* strength 10000; the chip's and Google's most is 11000 */
#define CS40L27_COIL_MA         1500u           /* Google's 2500, the chip's most 4800 */
#define CS40L27_SLICE_MS        100u            /* a wave is stopped after this, or started again: the length the ROM's
	                                         * wave 0 was played for, and stopped at, on a Pixel 10 Pro (NOTICE) */

static const struct haptic_limits cs40l27_limits = {
	.floor = 2000, .cap_default = 6000, .active_us = 30000, .silent_below = 256,
	.run_ms_default = 500, .run_ms_hard = 1000, .run_ms_least = 20,
};

#define CS40L27_BOOST_CODE(mv)  (((mv) - 2500u) / 50u)
#define CS40L27_COIL_CODE       ((CS40L27_COIL_MA - 800u) / 50u)

/* the boost's ceiling for a strength, as VBST_CTL_1 takes it; anything over HAPTIC_FULL is HAPTIC_FULL */
static inline uint32_t
cs40l27_boost_code(uint32_t strength)
{
	uint32_t mv;

	strength = strength > HAPTIC_FULL ? HAPTIC_FULL : strength;
	mv = CS40L27_BOOST_MV_LEAST + (CS40L27_BOOST_MV_MOST - CS40L27_BOOST_MV_LEAST) * strength / HAPTIC_FULL;
	return CS40L27_BOOST_CODE(mv);
}

/* ... and in millivolts, for the log */
static inline uint32_t
cs40l27_boost_mv(uint32_t strength)
{
	return 2500u + cs40l27_boost_code(strength) * 50u;
}

/* ---- the chip, as the driver gives it --------------------------------------------------------------------------- */

struct cs40l27 {
	/* one I2C message to the chip: ntx bytes out, then nrx in; NULL when all were taken */
	const char *(*transfer)(void *ctx, const uint8_t *tx, size_t ntx, uint8_t *rx, size_t nrx);
	void (*sleep_ms)(void *ctx, uint32_t ms);
	void *ctx;
	/* from here on kept by this file */
	const struct cs40l27_rom *rom;          /* set by cs40l27_identify() */
	uint32_t device, revision;              /* as read, whatever they are */
	bool awake;                             /* set up since it last could have hibernated */
	bool playing;                           /* a wave may be playing */
	uint32_t faults;                        /* the last faults read */
};

#define CS40L27_TRIES           3u              /* a hibernating chip does not answer the message that wakes it */
#define CS40L27_WAKE_TRIES      5u
#define CS40L27_WAKE_STEP_MS    5u

/* true when `value` may be written to `reg`, which held `was` */
static inline bool
cs40l27_may_write(const struct cs40l27_rom *rom, uint32_t reg, uint32_t was, uint32_t value)
{
	uint32_t changed = was ^ value;

	switch (reg) {
	case CS40L27_MBOX:
		return value == CS40L27_CMD_STAY || value == CS40L27_CMD_SLEEP || value == CS40L27_CMD_STOP ||
		       (value >= CS40L27_CMD_ROM_WAVE && value < CS40L27_CMD_ROM_WAVE + CS40L27_ROM_WAVES);
	case CS40L27_REFCLK_INPUT:
		return (changed & ~CS40L27_PLL_OPEN) == 0 && (value & CS40L27_PLL_OPEN) != 0;
	case CS40L27_VBST_CTL_1:
		return value >= CS40L27_BOOST_CODE(CS40L27_BOOST_MV_LEAST) && value <= CS40L27_BOOST_CODE(CS40L27_BOOST_MV_MOST);
	case CS40L27_VBST_CTL_2:
		return (changed & ~CS40L27_VBST_LIMIT) == 0 && (value & CS40L27_VBST_LIMIT) != 0;
	case CS40L27_BST_IPK:
		return value == CS40L27_COIL_CODE;
	case CS40L27_BST_DCM:
		return (changed & ~CS40L27_BST_DCM_ON) == 0 && (value & CS40L27_BST_DCM_ON) == 0;
	case CS40L27_DAC_MSM:
		return (changed & ~CS40L27_OFF_IS_HIZ) == 0 && (value & CS40L27_OFF_IS_HIZ) != 0;
	case CS40L27_EINT_1:
		return value == CS40L27_FAULTS;         /* a 1 clears: only what this file watches */
	default:
		return rom != NULL && (reg == rom->pin_press || reg == rom->pin_release) && value == CS40L27_NO_WAVE;
	}
}

static inline void
cs40l27_be32(uint8_t *out, uint32_t v)
{
	out[0] = (uint8_t)(v >> 24);
	out[1] = (uint8_t)(v >> 16);
	out[2] = (uint8_t)(v >> 8);
	out[3] = (uint8_t)v;
}

static inline const char *
cs40l27_get(struct cs40l27 *c, uint32_t reg, uint32_t *value)
{
	uint8_t tx[4], rx[4] = { 0 };
	const char *why = NULL;

	cs40l27_be32(tx, reg);
	for (unsigned i = 0; i < CS40L27_TRIES; i++) {
		why = c->transfer(c->ctx, tx, sizeof(tx), rx, sizeof(rx));
		if (why == NULL) {
			*value = (uint32_t)rx[0] << 24 | (uint32_t)rx[1] << 16 | (uint32_t)rx[2] << 8 | rx[3];
			return NULL;
		}
		c->sleep_ms(c->ctx, 1);
	}
	return why;
}

/* the one way this file writes the chip; `was` is what the register held, for the registers with bits left alone */
static inline const char *
cs40l27_put(struct cs40l27 *c, uint32_t reg, uint32_t was, uint32_t value)
{
	uint8_t tx[8];
	const char *why = NULL;

	if (!cs40l27_may_write(c->rom, reg, was, value)) {
		return "a write that is not on the haptic chip's list: refused";
	}
	cs40l27_be32(tx, reg);
	cs40l27_be32(tx + 4, value);
	for (unsigned i = 0; i < CS40L27_TRIES; i++) {
		why = c->transfer(c->ctx, tx, sizeof(tx), NULL, 0);
		if (why == NULL) {
			return NULL;
		}
		c->sleep_ms(c->ctx, 1);
	}
	return why;
}

/* `mask`'s bits of a register made `bits`, the others as read; read back */
static inline const char *
cs40l27_set(struct cs40l27 *c, uint32_t reg, uint32_t mask, uint32_t bits)
{
	uint32_t was, now;
	const char *why = cs40l27_get(c, reg, &was);

	if (why != NULL) {
		return why;
	}
	if ((why = cs40l27_put(c, reg, was, (was & ~mask) | bits)) != NULL || (why = cs40l27_get(c, reg, &now)) != NULL) {
		return why;
	}
	return (now & mask) == bits ? NULL : "a register of the haptic chip did not keep what was written";
}

/* a register that is one number in its low byte, written whole and read back */
static inline const char *
cs40l27_fill(struct cs40l27 *c, uint32_t reg, uint32_t value)
{
	uint32_t now = 0;
	const char *why = cs40l27_put(c, reg, 0, value);

	if (why == NULL) {
		why = cs40l27_get(c, reg, &now);
	}
	return why != NULL ? why : (now & 0xFFu) == value ? NULL : "a limit of the haptic chip did not keep what was written";
}

/* a command to the DSP, taken when the mailbox reads 0 */
static inline const char *
cs40l27_command(struct cs40l27 *c, uint32_t command)
{
	uint32_t left = 0;
	const char *why = cs40l27_put(c, CS40L27_MBOX, 0, command);

	for (unsigned i = 0; why == NULL && i < CS40L27_TRIES; i++) {
		why = cs40l27_get(c, CS40L27_MBOX, &left);
		if (why == NULL && left == 0) {
			return NULL;
		}
		c->sleep_ms(c->ctx, 1);
	}
	return why != NULL ? why : "the haptic chip's DSP did not take a command";
}

/* ---- what the driver calls -------------------------------------------------------------------------------------- */

/* after a reset: which chip it is. Reads only. Nothing else here works before it has said yes. */
static inline const char *
cs40l27_identify(struct cs40l27 *c)
{
	const char *why;

	c->rom = NULL;
	c->awake = c->playing = false;
	if ((why = cs40l27_get(c, CS40L27_DEVID, &c->device)) != NULL ||
	    (why = cs40l27_get(c, CS40L27_REVID, &c->revision)) != NULL) {
		return why;
	}
	c->device &= 0xFFFFFFu;
	c->revision &= 0xFFu;
	if (c->device != CS40L27_DEVID_L27A) {
		return "not a CS40L27: left alone";
	}
	for (unsigned i = 0; i < CS40L27_NROMS; i++) {
		if (cs40l27_roms[i].revision == c->revision) {
			c->rom = &cs40l27_roms[i];
			return NULL;
		}
	}
	return "a CS40L27 of a revision whose ROM is not known: left alone";
}

/* the faults since they were last cleared: NULL with none, else the first as a sentence, all of them in c->faults */
static inline const char *
cs40l27_check(struct cs40l27 *c)
{
	static const struct { uint32_t bit; const char *why; } names[] = {
		{ CS40L27_AMP_ERR, "the haptic chip says its output is shorted" },
		{ CS40L27_TEMP_ERR, "the haptic chip says it is too hot" },
		{ CS40L27_DC_WD, "the haptic chip says there is a steady voltage across the motor" },
		{ CS40L27_BST_SHORT, "the haptic chip says its boost is shorted" },
		{ CS40L27_BST_OVP, "the haptic chip says its boost is over its voltage" },
		{ CS40L27_BST_UVP, "the haptic chip says its boost is under its voltage" },
	};
	uint32_t events = 0;
	const char *why = cs40l27_get(c, CS40L27_EINT_1, &events);

	c->faults = events & CS40L27_FAULTS;
	for (unsigned i = 0; why == NULL && i < sizeof(names) / sizeof(names[0]); i++) {
		if ((c->faults & names[i].bit) != 0) {
			why = names[i].why;
		}
	}
	return why;
}

/* the DSP awake and kept so */
static inline const char *
cs40l27_stay(struct cs40l27 *c)
{
	for (unsigned i = 0; i < CS40L27_WAKE_TRIES; i++) {
		uint32_t state = 0, lock = 0;
		const char *why = cs40l27_command(c, CS40L27_CMD_STAY);

		if (why == NULL) {
			why = cs40l27_get(c, c->rom->power_state, &state);
		}
		if (why == NULL && (state & 0xFFu) == CS40L27_PS_STANDBY) {
			why = cs40l27_get(c, c->rom->stay_lock, &lock);
		}
		if (why != NULL) {
			return why;
		}
		if ((state & 0xFFu) == CS40L27_PS_ACTIVE || (lock & CS40L27_STAY_LOCKED) != 0) {
			return NULL;
		}
		c->sleep_ms(c->ctx, CS40L27_WAKE_STEP_MS);
	}
	return "the haptic chip did not stay awake";
}

/*
 * Awake, and everything set that hibernation loses: needed after cs40l27_identify() and after every cs40l27_sleep().
 * Nothing moves. The order matters: the PLL opened and the trigger pin's waves taken away before any wave can start.
 */
static inline const char *
cs40l27_wake(struct cs40l27 *c)
{
	uint32_t program = 0;
	const char *why;

	if (c->rom == NULL) {
		return "the haptic chip is not known yet";
	}
	if (c->awake) {
		return NULL;
	}
	if ((why = cs40l27_stay(c)) != NULL ||
	    (why = cs40l27_set(c, CS40L27_REFCLK_INPUT, CS40L27_PLL_OPEN, CS40L27_PLL_OPEN)) != NULL ||
	    (why = cs40l27_get(c, c->rom->program_state, &program)) != NULL) {
		return why;
	}
	if (program != CS40L27_RUNNING) {
		return "the haptic chip's own program does not run";
	}
	if ((why = cs40l27_put(c, c->rom->pin_press, 0, CS40L27_NO_WAVE)) != NULL ||
	    (why = cs40l27_put(c, c->rom->pin_release, 0, CS40L27_NO_WAVE)) != NULL ||
	    (why = cs40l27_set(c, CS40L27_DAC_MSM, CS40L27_OFF_IS_HIZ, CS40L27_OFF_IS_HIZ)) != NULL ||
	    (why = cs40l27_set(c, CS40L27_BST_DCM, CS40L27_BST_DCM_ON, 0)) != NULL ||
	    (why = cs40l27_fill(c, CS40L27_BST_IPK, CS40L27_COIL_CODE)) != NULL ||
	    (why = cs40l27_fill(c, CS40L27_VBST_CTL_1, cs40l27_boost_code(0))) != NULL ||
	    (why = cs40l27_set(c, CS40L27_VBST_CTL_2, CS40L27_VBST_LIMIT, CS40L27_VBST_LIMIT)) != NULL ||
	    (why = cs40l27_put(c, CS40L27_EINT_1, 0, CS40L27_FAULTS)) != NULL ||
	    (why = cs40l27_check(c)) != NULL) {     /* a fault that comes straight back */
		return why;
	}
	c->awake = true;
	return NULL;
}

static inline const char *
cs40l27_stop(struct cs40l27 *c)
{
	const char *why = c->playing ? cs40l27_command(c, CS40L27_CMD_STOP) : NULL;

	if (why == NULL) {
		c->playing = false;
	}
	return why;
}

/*
 * ROM wave `wave` at `strength` (0 to HAPTIC_FULL), from its start; whatever played is stopped first, since the boost's
 * ceiling is only changed while nothing plays. The caller stops it within CS40L27_SLICE_MS or starts it again.
 */
static inline const char *
cs40l27_play(struct cs40l27 *c, uint32_t wave, uint32_t strength)
{
	const char *why;

	if (!c->awake) {
		return "the haptic chip has not been woken";
	}
	if (wave >= CS40L27_ROM_WAVES) {
		return "no such wave in the haptic chip's ROM";
	}
	if ((why = cs40l27_stop(c)) != NULL ||
	    (why = cs40l27_fill(c, CS40L27_VBST_CTL_1, cs40l27_boost_code(strength))) != NULL) {
		return why;
	}
	c->playing = true;                      /* even if the command then seems lost: it is stopped all the same */
	return cs40l27_command(c, CS40L27_CMD_ROM_WAVE + wave);
}

/* still, and free to hibernate; the mailbox is not read back, which would wake it */
static inline const char *
cs40l27_sleep(struct cs40l27 *c)
{
	const char *why = cs40l27_stop(c);

	if (why != NULL || !c->awake) {
		return why;
	}
	c->awake = false;
	return cs40l27_put(c, CS40L27_MBOX, 0, CS40L27_CMD_SLEEP);
}

#endif /* HAKIOS_CS40L27_H */
