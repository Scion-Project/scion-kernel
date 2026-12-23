/* SPDX-License-Identifier: MIT-0 */
/*
 * Google's watchdog block, as this kernel uses it: armed once with a time, fed, and stopped if arming it went wrong.
 * Plain C over two calls that reach the registers, no kernel types: run on a computer against a model of the block
 * (tools/google-wdt-test.sh). Where the block is, and who feeds it, is the board's file (hakios.lga_wdt.c).
 *
 * The block counts a 32-bit VALUE down on the 38.4 MHz oscillator; a write to VALUE is the feed. At the end it does what
 * CONTROL's ACTION bit says: 0 an interrupt to the cores, 1 a signal to the chip that restarts the SoC. VALUE and CONTROL
 * take a write only between the unlock key and the lock key.
 *
 * The facts (offsets, bits, the ID, the keys, the clock) are from Google's kernel for the phone, read for them alone
 * (private/google-modules/soc/rdo/watchdog, GPL-2.0; the keys and the clock from lga-base.dtsi). No code is from there.
 */
#ifndef HAKIOS_GOOGLE_WDT_H
#define HAKIOS_GOOGLE_WDT_H

#include <stdint.h>

#define GWDT_ID                 0x00u
#define GWDT_CONTROL            0x08u
#define GWDT_VALUE              0x0cu
#define GWDT_KEY                0x10u

#define GWDT_ID_IS              0x574454u       /* "WDT" */
#define GWDT_ENABLE             (1u << 0)
#define GWDT_UNLOCKED           (1u << 2)       /* the block's answer to the key: writes are taken */
#define GWDT_ACTION_RESET       (1u << 3)
#define GWDT_UNLOCK             0x00c0ffeeu
#define GWDT_LOCK               0u
#define GWDT_HZ                 38400000u

#define GWDT_MIN_S              10u             /* shorter: a slow start of one driver could end a good run */
#define GWDT_MAX_S              100u            /* 32 bits of the clock are 111 s */

struct gwdt {
	uint32_t (*rd)(void *ctx, uint32_t off);
	void (*wr)(void *ctx, uint32_t off, uint32_t v);
	void *ctx;
	uint32_t reload;                        /* VALUE of a full time; 0 until it is armed */
};

static inline void
gwdt_feed(const struct gwdt *w)
{
	if (w->reload == 0) {
		return;
	}
	w->wr(w->ctx, GWDT_KEY, GWDT_UNLOCK);
	w->wr(w->ctx, GWDT_VALUE, w->reload);
	w->wr(w->ctx, GWDT_KEY, GWDT_LOCK);
}

/* 1 if it no longer counts */
static inline int
gwdt_stop(struct gwdt *w)
{
	w->reload = 0;
	w->wr(w->ctx, GWDT_KEY, GWDT_UNLOCK);
	w->wr(w->ctx, GWDT_CONTROL, w->rd(w->ctx, GWDT_CONTROL) & ~GWDT_ENABLE);
	w->wr(w->ctx, GWDT_KEY, GWDT_LOCK);
	return (w->rd(w->ctx, GWDT_CONTROL) & GWDT_ENABLE) == 0;
}

/* NULL: it counts, and restarts the SoC `secs` after the last feed. Otherwise why not; it is then left stopped if it can be. */
static inline const char *
gwdt_arm(struct gwdt *w, uint32_t secs)
{
	const uint32_t want = GWDT_ENABLE | GWDT_ACTION_RESET;

	w->reload = 0;
	if (secs < GWDT_MIN_S || secs > GWDT_MAX_S) {
		return "a time out of bounds";
	}
	if (w->rd(w->ctx, GWDT_ID) != GWDT_ID_IS) {
		return "no watchdog answers there";
	}
	w->wr(w->ctx, GWDT_KEY, GWDT_UNLOCK);
	if ((w->rd(w->ctx, GWDT_CONTROL) & GWDT_UNLOCKED) == 0) {
		w->wr(w->ctx, GWDT_KEY, GWDT_LOCK);
		return "the key is not taken";
	}
	/* the time before the enable: what the boot loader left in VALUE may be about to run out */
	w->reload = secs * GWDT_HZ;
	w->wr(w->ctx, GWDT_VALUE, w->reload);
	w->wr(w->ctx, GWDT_CONTROL, w->rd(w->ctx, GWDT_CONTROL) | want);
	w->wr(w->ctx, GWDT_KEY, GWDT_LOCK);
	if ((w->rd(w->ctx, GWDT_CONTROL) & (want | GWDT_UNLOCKED)) != want) {
		return gwdt_stop(w) ? "it did not start" : "it did not start as asked, nor stop";
	}
	return 0;
}

#endif /* HAKIOS_GOOGLE_WDT_H */
