// SPDX-License-Identifier: MIT-0
/*
 * The flashlight's pin watch (the iOS 27 fork's bsd/sys/hakios.torch_watch.h, used by its bsd/dev/starlte_torch.c) on this
 * machine: the pins are two bits of a pretended register, and a "foreign writer" (a driver that does not take the bank's
 * lock, or a register saved early and put back late) raises them behind the driver's back. tools/torch-watch-test.sh
 * builds this against the header and against the header with one line changed, each of which must fail.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include WATCH_HEADER

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); \
	printf("\n"); } } while (0)

struct sim {
	unsigned level;                 /* bit per pin: what the data register holds */
	unsigned lows[TORCH_WATCH_PINS];        /* writes of "low", per pin */
	unsigned reads[TORCH_WATCH_PINS];
	unsigned relight_at_low;        /* a foreign writer puts `relight_mask` back right after this many low-writes (0: never) */
	unsigned relight_mask;
	unsigned stuck;                 /* pins that will not go low */
	unsigned unread;                /* pins whose level cannot be read */
	unsigned total_lows;
};

static void
sim_low(void *ctx, unsigned which)
{
	struct sim *s = ctx;

	s->lows[which]++;
	s->total_lows++;
	s->level &= ~(1u << which);
	s->level |= s->stuck;
	if (s->relight_at_low != 0 && s->total_lows == s->relight_at_low) {
		s->level |= s->relight_mask;
	}
}

static int
sim_read(void *ctx, unsigned which)
{
	struct sim *s = ctx;

	s->reads[which]++;
	if (s->unread & (1u << which)) {
		return -1;
	}
	return (s->level >> which) & 1u;
}

#define TORCH (1u << TORCH_WATCH_TORCH)
#define FLASH (1u << TORCH_WATCH_FLASH)

static struct torch_watch_pins
pins_of(struct sim *s)
{
	struct torch_watch_pins p = { .ctx = s, .low = sim_low, .read = sim_read };

	return p;
}

/* ---- the off-write ---------------------------------------------------------------------------------------------- */

static void
test_dark(void)
{
	/* lit, nothing foreign: one write of each pin, both read back, true */
	{
		struct sim s = { .level = TORCH };
		struct torch_watch_pins p = pins_of(&s);

		CHECK(torch_watch_dark(&p), "a plain off-write is not confirmed");
		CHECK(s.level == 0, "after the off-write the pins are %#x", s.level);
		CHECK(s.lows[TORCH_WATCH_TORCH] == 1 && s.lows[TORCH_WATCH_FLASH] == 1, "a plain off-write wrote torch %u, flash %u times",
		    s.lows[TORCH_WATCH_TORCH], s.lows[TORCH_WATCH_FLASH]);
		CHECK(s.reads[TORCH_WATCH_TORCH] >= 1 && s.reads[TORCH_WATCH_FLASH] >= 1, "the off-write did not read both pins back");
	}
	/* a foreign writer puts the torch's bit back right after the off-write (each of the first two): written again, seen low */
	for (unsigned at = 1; at <= 2; at++) {
		for (unsigned mask = TORCH; mask <= (TORCH | FLASH); mask++) {
			struct sim s = { .level = TORCH, .relight_at_low = at, .relight_mask = mask };
			struct torch_watch_pins p = pins_of(&s);
			bool ok = torch_watch_dark(&p);

			CHECK(s.level == 0, "pins %#x put back after low-write %u are left at %#x by the off-write", mask, at, s.level);
			CHECK(ok, "pins %#x put back after low-write %u: the off-write says it failed though they are low", mask, at);
		}
	}
	/* a pin that will not go low: false, after TORCH_WATCH_TRIES writes and no more */
	for (unsigned stuck = TORCH; stuck <= (TORCH | FLASH); stuck++) {
		struct sim s = { .level = TORCH, .stuck = stuck };
		struct torch_watch_pins p = pins_of(&s);

		CHECK(!torch_watch_dark(&p), "pins %#x stuck high and the off-write says they are low", stuck);
		CHECK(s.lows[TORCH_WATCH_TORCH] == TORCH_WATCH_TRIES, "a stuck pin (%#x) was written %u times, not %u", stuck,
		    s.lows[TORCH_WATCH_TORCH], TORCH_WATCH_TRIES);
	}
	/* a pin that cannot be read is not "low" */
	for (unsigned unread = TORCH; unread <= (TORCH | FLASH); unread++) {
		struct sim s = { .level = TORCH, .unread = unread };
		struct torch_watch_pins p = pins_of(&s);

		CHECK(!torch_watch_dark(&p), "pins %#x cannot be read and the off-write says they are low", unread);
	}
}

/* ---- the look at a wake ----------------------------------------------------------------------------------------- */

static void
test_look(void)
{
	for (unsigned lit = 0; lit <= 1; lit++) {
		for (unsigned level = 0; level <= (TORCH | FLASH); level++) {
			struct sim s = { .level = level };
			struct torch_watch_pins p = pins_of(&s);
			unsigned found = 99, must = lit ? FLASH : (TORCH | FLASH), want_found = level & must;
			int r = torch_watch_look(&p, lit != 0, &found);

			CHECK(found == want_found, "%s, pins %#x: found %#x, should be %#x", lit ? "lit" : "dark", level, found, want_found);
			CHECK(r == (want_found ? TORCH_WATCH_FIXED : TORCH_WATCH_OK), "%s, pins %#x: the look gives %d", lit ? "lit" : "dark",
			    level, r);
			CHECK((s.level & must) == 0, "%s, pins %#x: left at %#x", lit ? "lit" : "dark", level, s.level);
			if (lit) {
				/* the torch's own pin is never touched by a look while the driver holds it lit: not lowered, not raised */
				CHECK(s.lows[TORCH_WATCH_TORCH] == 0, "lit, pins %#x: the look wrote the torch's pin low", level);
				CHECK((s.level & TORCH) == (level & TORCH), "lit, pins %#x: the look changed the torch's pin", level);
			}
			if (want_found == 0) {
				CHECK(s.total_lows == 0, "%s, pins %#x: nothing wrong and the look wrote %u times", lit ? "lit" : "dark", level,
				    s.total_lows);
			}
		}
	}
	/* a pin that will not go low, or cannot be read: stuck, and said so */
	{
		struct sim s = { .level = TORCH, .stuck = TORCH };
		struct torch_watch_pins p = pins_of(&s);
		unsigned found = 0;

		CHECK(torch_watch_look(&p, false, &found) == TORCH_WATCH_STUCK && found == TORCH, "a stuck torch pin: not STUCK (found %#x)",
		    found);
	}
	{
		struct sim s = { .unread = FLASH };
		struct torch_watch_pins p = pins_of(&s);
		unsigned found = 0;

		CHECK(torch_watch_look(&p, true, &found) == TORCH_WATCH_STUCK && found == FLASH, "an unreadable flash pin: not STUCK (found %#x)",
		    found);
	}
}

/* ---- the sleep, and the whole: how long can a light that this driver did not make stay on? ---------------------- */

/*
 * The driver's thread as starlte_torch.c runs it while dark, in seconds of a pretended clock: at every wake a look, then a
 * sleep of torch_watch_sleep_s(). A foreign writer raises the torch's pin `at` seconds after the off-write. Returns how long
 * the LED was then lit, or -1 if it still is after `horizon` seconds.
 */
static long
foreign_light(uint32_t limit_s, uint32_t at, uint32_t horizon)
{
	struct sim s = { .level = TORCH };
	struct torch_watch_pins p = pins_of(&s);
	uint32_t looks = 0, now = 0, wake = 0;
	bool raised = false;
	unsigned found;

	(void)torch_watch_dark(&p);                     /* the off-write, at second 0 */
	wake = torch_watch_sleep_s(false, looks, limit_s);
	for (now = 1; now <= horizon; now++) {
		if (now == at && !raised) {
			s.level |= TORCH;                       /* (a wake in the same second comes after it: the worse order) */
			raised = true;
		}
		if (now == wake) {
			uint32_t sleep;

			looks = torch_watch_look(&p, false, &found) == TORCH_WATCH_OK ? looks + 1 : 0;
			sleep = torch_watch_sleep_s(false, looks, limit_s);
			if (sleep == 0) {
				return -2;
			}
			wake = now + sleep;
			if (raised && (s.level & TORCH) == 0) {
				return (long)(now - at);
			}
		}
	}
	return raised ? -1 : 0;
}

static void
test_sleep(void)
{
	for (uint32_t limit = 0; limit <= 120; limit++) {
		for (uint32_t looks = 0; looks <= 10; looks++) {
			uint32_t lit = torch_watch_sleep_s(true, looks, limit), dark = torch_watch_sleep_s(false, looks, limit);

			CHECK(lit == 1, "lit, %u looks, limit %u: a sleep of %u s", looks, limit, lit);
			CHECK(dark >= 1 && dark <= (limit ? limit : 1), "dark, %u looks, limit %u: a sleep of %u s", looks, limit, dark);
			if (looks < TORCH_WATCH_SETTLE) {
				CHECK(dark == 1, "dark, %u looks after the off-write, limit %u: a sleep of %u s", looks, limit, dark);
			}
		}
	}
	/* (the driver's limit is 5-30 s: the shorter of torch_max_s and the limit with no battery temperature) */
	for (uint32_t limit = 5; limit <= 30; limit++) {
		long worst = 0;

		for (uint32_t at = 1; at <= 4000; at++) {
			long lit = foreign_light(limit, at, at + 4000);

			CHECK(lit >= 0, "limit %u s: a pin raised %u s after the off-write is %s", limit, at,
			    lit == -1 ? "never put low again" : "met with a sleep of 0");
			CHECK(lit <= (long)limit, "limit %u s: a pin raised %u s after the off-write stays lit %ld s, longer than the torch may be",
			    limit, at, lit);
			if (at < TORCH_WATCH_SETTLE) {
				/* a writer caught between its read and its write at the off-write lands at once: out within a second */
				CHECK(lit <= 1, "limit %u s: a pin raised %u s after the off-write stays lit %ld s (the settle looks)", limit, at, lit);
			}
			if (lit > worst) {
				worst = lit;
			}
		}
		CHECK(worst <= (long)limit, "limit %u s: the worst foreign light is %ld s", limit, worst);
	}
}

int
main(void)
{
	test_dark();
	test_look();
	test_sleep();
	if (failures != 0) {
		printf("torch-watch-test: %d failure(s)\n", failures);
		return 1;
	}
	printf("torch-watch-test: ok (the off-write read back and repeated; a foreign light found at a wake and put out; none outlasts the torch's limit)\n");
	return 0;
}
