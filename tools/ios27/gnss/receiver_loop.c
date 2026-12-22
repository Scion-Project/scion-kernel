/* SPDX-License-Identifier: MIT-0 */
/* receiver_loop.c: receiver.h says what this is. */
#include "provider.h"
#include "receiver.h"

#define TURN_S          0.5
#define IDLE_MS         200
#define RETRY_START_S   30
#define RETRY_DEVICE_S  5
#define REPORT_S        60

static void
say_end(const struct receiver *r, const char *what)
{
	unsigned epochs, fixes;

	r->tally(&epochs, &fixes);
	provider_say("%s (%u epochs, %u with a fix)", what, epochs, fixes);
}

static void
start(struct receiver_loop *l)
{
	const char *failed;

	provider_set_rx(RX_STARTING);
	failed = l->r->start();
	if (failed != NULL) {
		provider_say("receiver: %s failed; again in %d s", failed, RETRY_START_S);
		l->r->close();
		l->retry_s = RETRY_START_S;
		provider_note_rx(RX_FAILED);
		return;
	}
	provider_say("receiver: searching");
	provider_set_rx(RX_SEARCHING);
}

bool
receiver_step(struct receiver_loop *l)
{
	bool wanted = provider_wants(), searching = provider_rx() == RX_SEARCHING;

	/* never in the middle of the bring-up (it runs to its end in this thread): a chip left half-way stops answering */
	if (provider_leaving()) {
		if (searching) l->r->stop();
		l->r->close();
		say_end(l->r, "exit");
		return false;
	}
	if (wanted && !searching && l->retry_s <= 0) { start(l); return true; }
	if (!wanted && searching) {
		l->r->stop();
		say_end(l->r, "receiver: stopped");
		provider_set_rx(RX_OFF);
		return true;
	}
	if (!wanted && provider_rx() == RX_FAILED) { provider_note_rx(RX_OFF); l->retry_s = 0; }
	if (!l->r->opened()) { provider_sleep(IDLE_MS); l->retry_s -= IDLE_MS / 1000.0; return true; }
	if (l->r->poll(TURN_S) < 0) {
		provider_say("receiver: the device failed");
		l->r->close();
		if (searching) provider_note_rx(RX_FAILED);
		l->retry_s = RETRY_DEVICE_S;
		return true;
	}
	l->retry_s -= TURN_S;
	l->since_report_s += TURN_S;
	if (searching && l->r->searching != NULL) l->r->searching(TURN_S);
	if (l->since_report_s >= REPORT_S) { l->since_report_s = 0; l->r->report(provider_rx_name()); }
	return true;
}
