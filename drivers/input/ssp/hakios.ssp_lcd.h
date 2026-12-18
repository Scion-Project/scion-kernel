/* SPDX-License-Identifier: MIT-0 */
/*
 * The Galaxy S9's sensor hub told whether the screen is on (iOS 27; docs/ios27/SLEEP.md, the screen-off notice), as plain C tested on
 * the host (tools/ssp-lcd-test.sh). hakios.ssp.c goes through it; copied into the fork as bsd/dev/hakios.ssp_lcd.h.
 *
 * The hub has its own word for it: the AP's status messages, which its log answers with "[SSP_MCU] LCD On_Off n,
 * AP_Status n". The values are facts of the hub's protocol (Samsung's public ssp.h names them MSG2SSP_AP_STATUS_*):
 * 0xD1 WAKEUP is sent when the display comes on, 0xD2 SLEEP when it goes off; 0xD3/0xD4 are for the whole system's
 * resume and suspend and are not used here. Today the driver sends WAKEUP once at setup and nothing afterwards, so the
 * hub streams every sensor to a dark phone.
 *
 *   shub_lcd=1      the hub told: SLEEP once the screen has been off for 2 s (a lock that is undone at once tells it
 *                   nothing), WAKEUP at the hub thread's next turn after the screen is on.
 *   shub_lcd=2      the same, and while the hub is told SLEEP every enabled sensor outside shub_off_keep= is read every
 *                   shub_off_ms= (1000; 200 to 1000) instead of its own period, never faster than it was; its own
 *                   period again with WAKEUP.
 *   shub_off_keep=  a mask of sensor numbers left alone by shub_lcd=2 (0x80: proximity, which a call needs with the
 *                   screen off).
 *   0, or none:     nothing changes.
 *
 * A message the hub does not take is tried again at most once a second; SLEEP is given up after three tries (the hub
 * stays as today), WAKEUP never is (the hub is not left asleep under a lit screen). Only 0xD1 and 0xD2 are ever asked for.
 *
 * Nothing here talks to hardware, takes a lock or allocates; the caller owns the state.
 */
#ifndef HAKIOS_SSP_LCD_H
#define HAKIOS_SSP_LCD_H

#include <stdbool.h>
#include <stdint.h>

#define SLCD_MSG_WAKEUP         0xD1u           /* the display is on */
#define SLCD_MSG_SLEEP          0xD2u           /* the display is off */
#define SLCD_SETTLE_MS          2000u           /* off this long before the hub hears of it */
#define SLCD_RETRY_MS           1000u           /* between two tries of a message not taken */
#define SLCD_SLEEP_TRIES        3u              /* SLEEP not taken this often: given up until the screen has been on again */
#define SLCD_OFF_MS_DEFAULT     1000u           /* shub_off_ms= when not given */
#define SLCD_OFF_MS_LEAST       200u
#define SLCD_OFF_MS_MOST        1000u           /* the longest period the driver asks the hub for (its RATE_MS_MOST) */
#define SLCD_KEEP_DEFAULT       0x80u           /* shub_off_keep= when not given: sensor 7, proximity */

/* what the hub thread remembers between turns (zeroed at start: the hub was told WAKEUP at setup) */
struct slcd {
	bool            told_off;       /* the last message the hub took was SLEEP */
	bool            want_off;       /* what the last turn wanted */
	uint32_t        tries;          /* tries of the message now wanted that the hub did not take */
	uint64_t        tried_ms;       /* when the last of them was */
};

/* the message to send at this turn: SLCD_MSG_WAKEUP, SLCD_MSG_SLEEP, or 0 for none */
static inline uint8_t
slcd_step(struct slcd *s, uint32_t mode, bool screen_off, uint64_t off_for_ms, uint64_t now_ms)
{
	bool want_off;

	if (mode == 0) {
		return 0;
	}
	if (screen_off && off_for_ms < SLCD_SETTLE_MS) {
		return 0;               /* just gone off: not yet (a hub still asleep from before stays so: the screen is off) */
	}
	want_off = screen_off;
	if (want_off != s->want_off) {
		s->want_off = want_off;
		s->tries = 0;
	}
	if (want_off == s->told_off) {
		return 0;
	}
	if (want_off && s->tries >= SLCD_SLEEP_TRIES) {
		return 0;
	}
	if (s->tries != 0 && now_ms - s->tried_ms < SLCD_RETRY_MS) {
		return 0;
	}
	return want_off ? SLCD_MSG_SLEEP : SLCD_MSG_WAKEUP;
}

/* what became of the message slcd_step() asked for */
static inline void
slcd_result(struct slcd *s, uint8_t msg, bool taken, uint64_t now_ms)
{
	if (taken) {
		s->told_off = msg == SLCD_MSG_SLEEP;
		s->tries = 0;
	} else {
		s->tries++;
		s->tried_ms = now_ms;
	}
}

/* shub_lcd=2: the period in ms sensor `id` is read at while the hub is told SLEEP; `cur_ms` is its own (0: off) */
static inline uint32_t
slcd_off_period(uint32_t mode, uint32_t id, uint32_t keep_mask, uint32_t cur_ms, uint32_t off_ms)
{
	if (mode < 2 || cur_ms == 0 || id >= 32 || (keep_mask & (1u << id)) != 0) {
		return cur_ms;
	}
	if (off_ms < SLCD_OFF_MS_LEAST) {
		off_ms = SLCD_OFF_MS_LEAST;
	}
	if (off_ms > SLCD_OFF_MS_MOST) {
		off_ms = SLCD_OFF_MS_MOST;
	}
	return off_ms > cur_ms ? off_ms : cur_ms;
}

#endif /* HAKIOS_SSP_LCD_H */
