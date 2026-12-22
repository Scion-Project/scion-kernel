/*
 * SPDX-License-Identifier: MIT-0
 * receiver_kepler.c: the Pixel 10's receiver, Samsung's S5540 behind /dev/hakios-kepler (drivers/gnss/kepler): the pipe
 * between the device and the protocol (kepler/session.h). The chip works the position out itself.
 *
 * It does not start the chip: its firmware is handed over by the modem (docs/pixel10-gnss.md). Until something does that,
 * the first write is not answered, start() fails and there is no position, which is what locationd is told.
 */
#include "kepler/session.h"
#include "provider.h"
#include "receiver.h"

#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

#define NODE            "/dev/hakios-kepler"
#define LOOK_MS         50
#define READY_S         20.0            /* the resets and questions of a session that fails take less */
#define STOP_S          2.0

static int fd = -1;
static bool broken;                     /* a write failed: reported by the next poll */
static int broken_errno;
static struct kepler chip;

static void
to_chip(void *ctx, const uint8_t *b, size_t n)
{
	(void)ctx;
	if (broken) return;
	if (write(fd, b, n) != (ssize_t)n) { broken = true; broken_errno = errno; }
}

static void on_fix(void *ctx, const struct gw_fix *f) { (void)ctx; provider_fix(f); }
static void on_log(void *ctx, const char *line) { (void)ctx; provider_say("chip: %s", line); }
static uint64_t on_now(void *ctx) { (void)ctx; return provider_now_ns(); }

static bool kepler_opened(void) { return fd >= 0; }

static void
kepler_close(void)
{
	if (fd >= 0) close(fd);
	fd = -1;
}

/* everything the device has at the moment */
static bool
take(void)
{
	uint8_t b[2048];
	ssize_t n;

	while ((n = read(fd, b, sizeof(b))) > 0) kepler_bytes(&chip, b, (size_t)n);
	return (n == 0 || errno == EAGAIN || errno == EINTR) && !broken;
}

static int
kepler_poll(double seconds)
{
	uint64_t end = provider_now_ns() + (uint64_t)(seconds * 1e9);

	do {
		if (!take()) return -1;
		kepler_tick(&chip);
		if (broken || chip.state == KEPLER_FAILED) return -1;
		provider_sleep(LOOK_MS);
	} while (provider_now_ns() < end);
	return 0;
}

static const char *
kepler_start(void)
{
	static const struct kepler_ops ops = { to_chip, on_fix, on_log, on_now };
	uint64_t end = provider_now_ns() + (uint64_t)(READY_S * 1e9);

	if (fd < 0) {
		fd = open(NODE, O_RDWR | O_NONBLOCK);
		if (fd < 0) return "open " NODE;
		broken = false;
		kepler_begin(&chip, &ops, NULL);
	}
	while (chip.state != KEPLER_READY) {
		if (kepler_poll(0) < 0)
			return broken && broken_errno == ETIMEDOUT ? "waking the chip (its firmware comes through the modem)" :
			    broken ? "writing to the chip" : "talking to the chip";
		if (provider_now_ns() >= end) return kepler_state_name(chip.state);
	}
	kepler_search(&chip, true);
	return NULL;
}

static void
kepler_stop(void)
{
	kepler_search(&chip, false);
	(void)kepler_poll(STOP_S);
}

static void
kepler_report(const char *state)
{
	const struct kepler_counts *n = &chip.n;

	provider_say("receiver %s: session %s, messages %u (broken %u), epochs %u, fixes %u, not measured %u, nonsense %u, "
	    "used %u of %u in view, best C/N0 %.0f; packets %u, bad sums %u, sent again %u, restarts %u", state,
	    kepler_state_name(chip.state), n->messages, n->broken, n->nav, n->fixes, n->not_measured, n->nonsense, n->used,
	    n->in_view, n->best_cn0, chip.chpp.seen.packets, chip.chpp.seen.bad_sum, chip.chpp.seen.resent,
	    chip.chpp.seen.resets_seen);
}

static void
kepler_tally(unsigned *epochs, unsigned *fixes)
{
	*epochs = chip.n.nav;
	*fixes = chip.n.fixes;
}

const struct receiver receiver_kepler = {
	NODE, NULL, kepler_start, kepler_stop, kepler_poll, kepler_close, kepler_opened, NULL, kepler_report, kepler_tally,
};
