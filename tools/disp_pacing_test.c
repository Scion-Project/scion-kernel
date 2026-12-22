// SPDX-License-Identifier: MIT-0
/*
 * drivers/display/core/hakios.disp_pacing.h on a computer (tools/disp-pacing-test.sh, under the sanitizers): the pacer
 * run against a panel that pulses at its own rate on its own clock and a controller whose frames take time, with the
 * looks made exactly when the pacer asks for them. What is held: one frame started for every pulse and soon after it,
 * none while the one before is still being sent, the rate found by measuring, the timer when there is no pulse, and
 * nothing started while the display is off.
 */
#include <stdio.h>
#include <string.h>
#include "hakios.disp_pacing.h"

static int checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; printf("FAIL %s (line %d)\n", what, __LINE__); } } while (0)

#define MS 1000000ull

static struct sim {
	struct disp_pacing p;
	uint64_t now;
	/* the panel: a pulse every te_ns from next_te on; 0: none */
	uint64_t te_ns, next_te, te_at;
	/* the controller: a frame takes frame_ns (0: it never ends); says so by an event, by its counter, or both */
	uint64_t frame_ns, frame_end;
	bool open, by_event, by_count;
	uint32_t counter;
	uint32_t extra;                 /* events added to every look */
	uint64_t late_ns;               /* every look this much later than asked for */
	/* seen */
	uint64_t looks, starts, pulses, overlapped, lag_max, early, sooner, last_start, gap_max;
} S;

static void
sim_new(uint32_t hz, uint64_t te_ns, uint64_t frame_ns)
{
	memset(&S, 0, sizeof(S));
	disp_pacing_init(&S.p, hz);
	S.now = 1000 * MS;              /* not at zero: a clock that has been running */
	S.te_ns = te_ns;
	S.next_te = S.now + 3 * MS;
	S.frame_ns = frame_ns;
	S.by_event = S.by_count = true;
}

static void
sim_seen_reset(void)
{
	S.looks = S.starts = S.pulses = S.overlapped = S.lag_max = S.early = S.sooner = S.gap_max = 0;
}

static void
sim_run(uint64_t for_ns)
{
	uint64_t until = S.now + for_ns;

	while (S.now < until) {
		uint32_t events = S.extra;
		uint64_t next;

		while (S.te_ns != 0 && S.next_te <= S.now) {
			events |= DISP_EV_TE;
			S.te_at = S.next_te;
			S.next_te += S.te_ns;
			S.pulses++;
		}
		if (S.open && S.frame_ns != 0 && S.now >= S.frame_end) {
			S.open = false;
			events |= S.by_event ? DISP_EV_FRAME_DONE : 0;
			S.counter += S.by_count ? 1 : 0;
		}
		S.looks++;
		if (disp_pacing_tick(&S.p, events, S.counter, S.now)) {
			S.overlapped += S.open ? 1 : 0;
			S.starts++;
			if (S.last_start != 0 && S.now - S.last_start > S.gap_max) {
				S.gap_max = S.now - S.last_start;
			}
			S.last_start = S.now;
			S.open = true;
			S.frame_end = S.now + S.frame_ns;
			if (S.p.source == DISP_VSYNC_TE) {
				uint64_t lag = S.now - S.te_at;
				S.lag_max = lag > S.lag_max ? lag : S.lag_max;
				S.early += (events & DISP_EV_TE) ? 0 : 1;       /* started on a pulse that was not there */
			}
		}
		next = disp_pacing_next_ns(&S.p, S.now);
		S.sooner += next < S.now + 250000 ? 1 : 0;
		S.now = next + S.late_ns;
	}
}

static void
timer(void)
{
	/* no pulse at all: the timer, at the rate asked for */
	sim_new(60, 0, 5 * MS);
	CHECK(S.p.period_ns == 16666667u && S.p.source == DISP_VSYNC_HUNT, "starts at the rate asked for, looking for the pulse");
	sim_run(1000 * MS);
	CHECK(S.starts >= 60 && S.starts <= 61, "sixty frames in the first second with no pulse");
	CHECK(S.overlapped == 0 && S.sooner == 0, "none over another, no look too soon");
	CHECK(S.looks >= 1900 && S.looks <= 2100, "the pulse is looked for every half millisecond");
	sim_run(1100 * MS);
	CHECK(S.p.source == DISP_VSYNC_TIMER, "the pulse is given up after 120 refreshes");
	sim_seen_reset();
	sim_run(1000 * MS);
	CHECK(S.starts == 60 && S.looks == 60, "then one look and one frame a refresh");
	CHECK(S.p.forced == 0 && S.p.dones + 1 >= S.p.starts, "every frame was reported done");

	sim_new(120, 0, 5 * MS);
	sim_run(3000 * MS);
	CHECK(S.starts >= 359 && S.starts <= 361 && S.overlapped == 0, "a hundred and twenty a second when that is asked for");

	sim_new(0, 0, 5 * MS);
	CHECK(S.p.period_ns == 16666667u, "no rate asked for is 60 Hz");
	sim_new(1000, 0, 5 * MS);
	CHECK(S.p.period_ns == 16666667u, "a rate no panel has is 60 Hz");

	/* looks that come late (a busy processor): the timer does not fall behind for good */
	sim_new(60, 0, 5 * MS);
	S.late_ns = 3 * MS;
	sim_run(3000 * MS);
	CHECK(S.starts >= 178 && S.starts <= 181, "looks 3 ms late still make sixty frames a second");
	/* looks that come almost a whole period late: the next is still never asked for sooner than a quarter millisecond on */
	sim_new(60, 0, 5 * MS);
	sim_run(2500 * MS);
	S.late_ns = 16500000;
	sim_seen_reset();
	sim_run(1000 * MS);
	CHECK(S.sooner == 0 && S.starts >= 28, "a look is never asked for at once");
	/* a whole second lost: one frame after, not sixty at once */
	sim_new(60, 0, 5 * MS);
	sim_run(2500 * MS);
	sim_seen_reset();
	S.now += 1000 * MS;
	sim_run(100 * MS);
	CHECK(S.starts >= 6 && S.starts <= 7, "time lost is not made up with a burst of frames");
}

static void
pulse(uint32_t asked, uint64_t te_ns, uint32_t is_hz, const char *what)
{
	uint64_t nominal = 1000000000ull / is_hz, starts, pulses;

	sim_new(asked, te_ns, nominal / 2);
	sim_run(200 * MS);
	CHECK(S.p.source == DISP_VSYNC_TE, what);
	CHECK(S.p.rate.hz == is_hz && S.p.period_ns == disp_period_ns(is_hz), "the rate is the one measured, not the one asked for");
	sim_seen_reset();
	sim_run(5000 * MS);
	starts = S.starts;
	pulses = S.pulses;
	CHECK(starts + 1 >= pulses && starts <= pulses + 1, "one frame for every pulse");
	CHECK(S.early == 0, "none on a pulse that was not there");
	CHECK(S.overlapped == 0 && S.p.forced == 0, "none over another");
	/* an eighth of a period, and what the two clocks can differ by in one */
	CHECK(S.lag_max <= nominal / 8 + nominal / 64, "each within an eighth of a period of its pulse");
	CHECK(S.looks <= pulses * 3 / 2, "with fewer than three looks for two pulses");
	CHECK(S.sooner == 0, "no look too soon");
	CHECK(S.p.te_pulses >= pulses, "every pulse counted");
}

static void
pulses(void)
{
	pulse(120, 8333333, 120, "the pulse is found at 120 Hz");
	pulse(60, 16666667, 60, "the pulse is found at 60 Hz");
	pulse(120, 16666667, 60, "a panel at 60 Hz when 120 was asked for is found");
	pulse(60, 8333333, 120, "a panel at 120 Hz when 60 was asked for is found");
	/* a panel whose clock is not this one's: a little slow, a little fast */
	pulse(120, 8366667, 120, "a panel 0.4% slow is followed");
	pulse(120, 8300000, 120, "a panel 0.4% fast is followed");
	pulse(60, 16733333, 60, "a 60 Hz panel 0.4% slow is followed");
	pulse(60, 16600000, 60, "a 60 Hz panel 0.4% fast is followed");
	pulse(120, 8250000, 120, "a panel 1% fast is followed");

	/* a panel at neither rate: the timer stays */
	sim_new(60, 11111111, 5 * MS);
	sim_run(3000 * MS);
	CHECK(S.p.source == DISP_VSYNC_TIMER && S.p.rate.hz == 0, "a 90 Hz pulse is no rate: the timer stays");
	CHECK(S.p.period_ns == 16666667u && S.starts >= 179 && S.starts <= 181, "at the rate asked for");
	CHECK(S.p.te_pulses >= 230, "its pulses are still counted");
	/* once given up, the pulse is not measured from one look a period */
	sim_new(60, 0, 5 * MS);
	sim_run(2500 * MS);
	S.te_ns = 8333333;
	S.next_te = S.now;
	sim_run(1000 * MS);
	CHECK(S.p.source == DISP_VSYNC_TIMER && S.p.rate.hz == 0, "a pulse that appears after it was given up is not measured by the timer");
	disp_pacing_set_hz(&S.p, 120);
	sim_run(200 * MS);
	CHECK(S.p.source == DISP_VSYNC_TE && S.p.rate.hz == 120, "until the rate is set: then it is looked for again, and found");

	/* the panel changes from 120 to 60 unasked: followed */
	sim_new(120, 8333333, 4 * MS);
	sim_run(500 * MS);
	S.te_ns = 16666667;
	sim_run(500 * MS);
	CHECK(S.p.source == DISP_VSYNC_TE && S.p.rate.hz == 60 && S.p.period_ns == 16666667u, "a panel that drops to 60 Hz is followed");
	sim_seen_reset();
	sim_run(2000 * MS);
	CHECK(S.starts + 1 >= S.pulses && S.starts <= S.pulses + 1 && S.lag_max <= 16666667 / 8 + 16666667 / 64, "a frame for every pulse after");

	/* the same with every look 2.5 ms late: the rate is measured from pulse seen to pulse seen, which the lateness leaves */
	sim_new(120, 8333333, 4 * MS);
	S.late_ns = 2500000;
	sim_run(500 * MS);
	CHECK(S.p.source == DISP_VSYNC_TE && S.p.rate.hz == 120, "late looks still find 120 Hz");
	S.te_ns = 16666667;
	sim_run(500 * MS);
	CHECK(S.p.source == DISP_VSYNC_TE && S.p.rate.hz == 60, "and still follow the panel down to 60 Hz");

	/* a panel that drops to a rate nobody listed (40 Hz: a pulse every third refresh of 120): a frame for each pulse it
	 * does give, and the missed ones not looked for more than three times each */
	sim_new(120, 8333333, 4 * MS);
	sim_run(500 * MS);
	S.te_ns = 25000000;
	sim_run(200 * MS);
	sim_seen_reset();
	sim_run(2000 * MS);
	CHECK(S.p.source == DISP_VSYNC_TE && S.p.rate.hz == 120, "a pulse every third refresh is still the pulse");
	CHECK(S.starts + 1 >= S.pulses && S.starts <= S.pulses + 1 && S.early == 0, "a frame for each pulse there is");
	CHECK(S.looks <= S.pulses * 10, "and no more than ten looks for each");

	/* the pulse stops (the panel went to sleep on its own): the timer takes over, the frames go on */
	sim_new(120, 8333333, 4 * MS);
	sim_run(500 * MS);
	S.te_ns = 0;
	sim_seen_reset();
	sim_run(100 * MS);
	CHECK(S.p.source == DISP_VSYNC_HUNT, "four pulses missed: the timer again, the pulse looked for");
	CHECK(S.starts >= 7 && S.starts <= 9, "the frames went on meanwhile");
	CHECK(S.gap_max <= 5 * 8333333, "with the first no more than five refreshes after the last pulse's");
	sim_run(1500 * MS);
	CHECK(S.p.source == DISP_VSYNC_TIMER && S.p.period_ns == 8333333u, "then given up, at the rate last measured");
	/* one pulse missed is not the pulse lost */
	sim_new(120, 8333333, 4 * MS);
	sim_run(500 * MS);
	S.next_te += 8333333;
	sim_run(500 * MS);
	CHECK(S.p.source == DISP_VSYNC_TE && S.p.rate.hz == 120, "one pulse missed changes nothing");
	S.next_te += 3 * 8333333;
	sim_run(500 * MS);
	CHECK(S.p.source == DISP_VSYNC_TE && S.p.rate.hz == 120, "nor three");
}

static void
frames(void)
{
	/* done told by the counter alone, and by the event alone */
	sim_new(60, 0, 5 * MS);
	S.by_event = false;
	sim_run(1000 * MS);
	CHECK(S.starts >= 60 && S.p.forced == 0 && S.overlapped == 0 && S.p.dones + 1 >= S.p.starts, "a frame counted is a frame done");
	sim_new(60, 0, 5 * MS);
	S.by_count = false;
	sim_run(1000 * MS);
	CHECK(S.starts >= 60 && S.p.forced == 0 && S.overlapped == 0 && S.p.dones + 1 >= S.p.starts, "a frame reported is a frame done");

	/* a frame that takes longer than a refresh: the next waits for it */
	sim_new(60, 0, 40 * MS);
	sim_run(3000 * MS);
	CHECK(S.overlapped == 0 && S.p.forced == 0, "a slow frame is waited for");
	CHECK(S.starts >= 59 && S.starts <= 61, "40 ms a frame is a frame every third refresh");

	/* a controller that never says done: a frame every fourth refresh all the same */
	sim_new(60, 0, 0);
	sim_run(3000 * MS);
	CHECK(S.starts >= 44 && S.starts <= 46, "a frame never reported done is given four refreshes");
	CHECK(S.p.forced + 1 == S.p.starts && S.p.dones == 0, "and every one after the first is counted as forced");

	/* nobody presents: every refresh. Somebody does: only those */
	sim_new(60, 16666667, 5 * MS);
	sim_run(500 * MS);
	CHECK(!S.p.on_demand && S.starts >= 28, "a frame every refresh until somebody presents");
	disp_pacing_present(&S.p);
	sim_seen_reset();
	sim_run(500 * MS);
	CHECK(S.starts == 1, "one present, one frame");
	CHECK(S.p.vsyncs > 50, "the refreshes go on being counted");
	sim_seen_reset();
	for (int i = 0; i < 10; i++) {
		disp_pacing_present(&S.p);
		sim_run(50 * MS);
	}
	CHECK(S.starts == 10, "ten presents, ten frames");
	sim_seen_reset();
	disp_pacing_present(&S.p);
	disp_pacing_present(&S.p);
	disp_pacing_present(&S.p);
	sim_run(200 * MS);
	CHECK(S.starts == 1, "three presents inside one refresh are one frame");
	/* presented while the frame before is still being sent: kept for the refresh after it is done */
	sim_new(60, 16666667, 30 * MS);
	sim_run(300 * MS);
	disp_pacing_present(&S.p);
	sim_run(100 * MS);
	sim_seen_reset();
	disp_pacing_present(&S.p);
	sim_run(20 * MS);
	disp_pacing_present(&S.p);
	sim_run(200 * MS);
	CHECK(S.starts == 2 && S.overlapped == 0, "a present during a frame is shown after it, not lost and not over it");

	/* underruns counted, and nothing else made of them */
	sim_new(60, 0, 5 * MS);
	S.extra = DISP_EV_UNDERRUN | DISP_EV_FRAME_START;
	sim_run(100 * MS);
	CHECK(S.p.underruns == S.looks && S.starts >= 6, "underruns are counted");
}

static void
power(void)
{
	sim_new(120, 8333333, 4 * MS);
	sim_run(500 * MS);
	disp_pacing_present(&S.p);
	sim_run(100 * MS);
	disp_pacing_power(&S.p, false);
	sim_seen_reset();
	disp_pacing_present(&S.p);
	sim_run(1000 * MS);
	CHECK(S.starts == 0, "nothing is started while the display is off");
	CHECK(S.looks >= 14 && S.looks <= 16 && S.sooner == 0, "and it is looked at every eighth period");
	S.te_ns = 16666667;             /* it comes back at 60 Hz */
	disp_pacing_power(&S.p, true);
	CHECK(S.p.source == DISP_VSYNC_HUNT && S.p.rate.hz == 0, "on again: the pulse is looked for from nothing");
	sim_seen_reset();
	sim_run(300 * MS);
	CHECK(S.starts == 1, "and the picture is sent once, whoever presents");
	CHECK(S.p.source == DISP_VSYNC_TE && S.p.rate.hz == 60, "the rate it came back at is found");
	/* nothing presented while it was off: the picture is sent all the same (the panel may have lost it) */
	sim_new(60, 16666667, 5 * MS);
	sim_run(300 * MS);
	disp_pacing_present(&S.p);
	sim_run(100 * MS);
	disp_pacing_power(&S.p, false);
	sim_run(100 * MS);
	disp_pacing_power(&S.p, true);
	sim_seen_reset();
	sim_run(300 * MS);
	CHECK(S.starts == 1, "the picture is sent on waking though nobody presented");
	/* a frame that was being sent when the display went off does not hold the first one after */
	sim_new(60, 0, 0);
	sim_run(20 * MS);
	CHECK(S.p.busy, "a frame is out");
	disp_pacing_power(&S.p, false);
	sim_run(100 * MS);
	disp_pacing_power(&S.p, true);
	sim_seen_reset();
	sim_run(10 * MS);
	CHECK(S.starts == 1 && S.p.forced == 0, "the first frame after waking does not wait for one lost in the sleep");
	/* on while on, off while off: nothing */
	sim_new(60, 16666667, 5 * MS);
	sim_run(300 * MS);
	disp_pacing_present(&S.p);
	sim_run(100 * MS);
	disp_pacing_power(&S.p, true);
	CHECK(S.p.source == DISP_VSYNC_TE && !S.p.dirty, "told on while on changes nothing");
	/* the rate set: the pulse measured again */
	disp_pacing_set_hz(&S.p, 120);
	CHECK(S.p.period_ns == 8333333u && S.p.source == DISP_VSYNC_HUNT, "a rate set is the period until it is measured");
	disp_pacing_set_hz(&S.p, 0);
	CHECK(S.p.period_ns == 8333333u, "a rate no panel has leaves the period");
	sim_run(200 * MS);
	CHECK(S.p.source == DISP_VSYNC_TE && S.p.rate.hz == 60, "and what the panel does is what is found");
}

static void
plain(void)
{
	/* the plain way: a pulse is there and is not followed, somebody presents and every refresh is still a frame */
	sim_new(60, 8333333, 5 * MS);
	disp_pacing_plain(&S.p);
	CHECK(S.p.source == DISP_VSYNC_TIMER, "the plain way is the timer from the start");
	sim_run(1000 * MS);
	CHECK(S.p.source == DISP_VSYNC_TIMER && S.p.rate.hz == 0 && S.p.period_ns == 16666667u, "a pulse is not followed");
	CHECK(S.starts >= 60 && S.starts <= 61 && S.looks <= 62, "sixty frames and sixty looks a second");
	disp_pacing_present(&S.p);
	sim_seen_reset();
	sim_run(1000 * MS);
	CHECK(S.starts == 60 && !S.p.on_demand, "and a present does not make it wait for the next one");
	disp_pacing_set_hz(&S.p, 120);
	sim_run(1000 * MS);
	CHECK(S.p.source == DISP_VSYNC_TIMER && S.p.period_ns == 8333333u, "a rate set is the timer's new rate, the pulse still not looked for");
	disp_pacing_power(&S.p, false);
	disp_pacing_power(&S.p, true);
	sim_run(100 * MS);
	CHECK(S.p.source == DISP_VSYNC_TIMER && !S.p.on_demand, "nor after the display was off");
}

int
main(void)
{
	plain();
	timer();
	pulses();
	frames();
	power();
	printf("disp-pacing-test: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
