// SPDX-License-Identifier: MIT-0
/*
 * drivers/display/core/hakios.disp_flip.h and hakios.disp_idle.h on a computer (tools/disp-flip-test.sh, under the
 * sanitizers). The display core's look (hakios.disp_core.c, pace()) is played here over the real pacer
 * (hakios.disp_pacing.h), against a controller that takes a layer's address when a frame begins, reads it while the frame
 * is sent, and a drawer with two surfaces that draws into one only once it was given back. What is held: no surface is
 * drawn into or let go while it is read or may be; every one handed in is given back exactly once; a new one is shown at
 * every refresh when the drawer keeps up, and none twice; and when the controller does not report, copying takes over.
 */
#include <stdio.h>
#include <string.h>
#include "hakios.disp_flip.h"
#include "hakios.disp_idle.h"
#include "hakios.disp_pacing.h"

static int checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; printf("FAIL %s (line %d)\n", what, __LINE__); } } while (0)

#define MS      1000000ull
#define US      1000ull
#define PROOF   MS
#define NAMES   4096u
#define OWN     (1ull << 40)            /* the display service's own buffer, not one of the drawer's */

static struct sim {
	struct disp_pacing p;
	struct disp_flip f;
	uint64_t now, due, te_ns, next_te;
	uint32_t kept;
	/* the controller */
	uint64_t reg;                   /* the address written for the next frame */
	uint64_t reading;               /* the one being sent, 0: none */
	uint64_t glass;                 /* the last one sent whole */
	uint64_t begins, ends, begin_after, frame_ns;
	bool starting, say_began, say_done, count;
	uint32_t events, counter;
	/* the drawer: surfaces 1..n, each time one is handed in it gets a new number (number % surfaces is the surface) */
	uint32_t surfaces;
	uint64_t draw_ns, drawn_at;     /* the GPU takes so long; the one waiting is drawn then */
	uint64_t name, draw_from;
	uint8_t state[NAMES];           /* 0 never, 1 handed in, 2 shown, 3 back */
	bool stop;
	/* seen */
	uint64_t shown, gone, refused, wrong, torn, twice, order, unfinished, looks;
} S;

static void
sim_new(uint64_t te_ns, uint64_t draw_ns)
{
	memset(&S, 0, sizeof(S));
	disp_pacing_init(&S.p, 120);
	S.now = 1000 * MS;
	S.te_ns = te_ns;
	S.next_te = S.now + 3 * MS;
	S.begin_after = 200 * US;
	S.frame_ns = 6 * MS;
	S.say_began = S.say_done = S.count = true;
	S.surfaces = 2;
	S.draw_ns = draw_ns;
	S.name = 1;
	S.reg = OWN;
}

/* the controller, up to now */
static void
controller(void)
{
	while (S.te_ns != 0 && S.next_te <= S.now) {
		S.events |= DISP_EV_TE;
		S.next_te += S.te_ns;
	}
	if (S.starting && S.now >= S.begins) {
		S.starting = false;
		S.reading = S.reg;
		S.events |= S.say_began ? DISP_EV_FRAME_START : 0;
	}
	if (!S.starting && S.reading != 0 && S.now >= S.ends) {
		S.twice += S.reading == S.glass && S.reading != OWN ? 1 : 0;
		S.glass = S.reading;
		S.reading = 0;
		S.events |= S.say_done ? DISP_EV_FRAME_DONE : 0;
		S.counter += S.count ? 1 : 0;
	}
}

static bool
same_surface(uint64_t a, uint64_t b)
{
	return a != 0 && b != 0 && a != OWN && b != OWN && a % S.surfaces == b % S.surfaces;
}

static void
told(void)
{
	struct disp_flip_say said;

	while (disp_flip_take(&S.f, &said)) {
		uint8_t *state = &S.state[said.cookie % NAMES];

		if (said.what == DISP_FLIP_SHOWN) {
			S.order += *state != 1;
			*state = 2;
			S.shown++;
		} else {
			S.order += said.what == DISP_FLIP_REFUSED ? *state != 1 : *state != 1 && *state != 2;
			*state = 3;
			S.gone++;
			S.refused += said.what == DISP_FLIP_REFUSED;
			/* given back while the controller reads it, or has it for the frame that is about to begin */
			S.wrong += S.reading == said.cookie || (S.starting && S.reg == said.cookie);
		}
	}
}

/* the drawer: hands in what it has when it may, then draws the next */
static void
drawer(void)
{
	struct disp_flip_frame frame = { S.name * 0x100000, S.name, 4352 };

	if (S.stop || S.f.off || !disp_flip_settled(&S.f)) {
		return;
	}
	/* settled: the one shown is the only one held, so any other surface may be drawn into. Is it so? */
	S.torn += same_surface(S.reading, S.name) || (S.starting && same_surface(S.reg, S.name));
	if (disp_flip_queue(&S.f, &frame) == DISP_FLIP_OK) {
		S.state[S.name % NAMES] = 1;
		S.drawn_at = S.now + S.draw_ns;
		S.name++;
		S.p.on_demand = true;
	}
}

/* hakios.disp_core.c's pace(), one look */
static void
look(void)
{
	uint32_t events = S.events;
	uint64_t refreshes = S.p.vsyncs, forced = S.p.forced, next;

	S.events = 0;
	S.looks++;
	disp_flip_look(&S.f, (events & DISP_EV_FRAME_START) != 0, !S.p.busy || ((S.kept | events) & DISP_EV_FRAME_DONE) != 0, S.now,
	    S.p.period_ns);
	S.kept |= events;
	if (S.now >= S.due || (events & DISP_EV_TE)) {
		bool drawn = S.f.next.cookie != 0 && S.now >= S.drawn_at, ready = disp_flip_ready(&S.f, drawn);

		S.p.offered = ready;
		if (disp_pacing_tick(&S.p, S.kept, S.counter, S.now)) {
			if (ready && S.p.forced != forced) {
				disp_flip_give_up(&S.f);
				ready = false;
			}
			if (ready) {
				S.reg = S.f.next.cookie;
				S.unfinished += !drawn;
			}
			disp_flip_started(&S.f, ready, drawn, S.now);
			S.starting = true;
			S.begins = S.now + S.begin_after;
			S.ends = S.frame_ns == 0 ? ~0ull : S.begins + S.frame_ns;
		}
		S.p.offered = false;
		S.kept = 0;
		if (S.p.vsyncs != refreshes) {
			(void)disp_flip_refresh(&S.f);
		}
		S.due = disp_pacing_next_ns(&S.p, S.now);
	}
	told();
	next = S.due;
	if (disp_flip_proving(&S.f) && S.now + PROOF < next) {
		next = S.now + PROOF;
	}
	S.draw_from = next;
}

static void
run(uint64_t for_ns)
{
	uint64_t until = S.now + for_ns, next = S.now;

	while (S.now < until) {
		controller();
		if (S.now >= next) {
			look();
			next = S.draw_from;
		}
		drawer();
		S.now += 50 * US;
	}
}

static void
seen_reset(void)
{
	S.shown = S.gone = S.refused = S.twice = S.looks = 0;
}

static void
right(const char *what)
{
	CHECK(S.wrong == 0, what);
	CHECK(S.torn == 0, "nothing drawn into while it is read");
	CHECK(S.order == 0, "handed in, shown, given back: in that order, once each");
}

static void
rates(void)
{
	/* a GPU that is done in time: every refresh a new one */
	sim_new(8333333, 4 * MS);
	run(300 * MS);
	seen_reset();
	run(1000 * MS);
	right("fast: none given back while it is read");
	CHECK(S.shown >= 118 && S.shown <= 121, "120 surfaces a second when the drawer keeps up");
	CHECK(S.twice == 0, "and none sent twice");
	CHECK(S.gone >= S.shown - 1 && S.gone <= S.shown + 1, "each given back");
	CHECK(S.looks <= 121 * 3, "no more than three looks a refresh");
	CHECK(S.p.source == DISP_VSYNC_TE, "on the pulse");

	/* one that takes a refresh and a half: every other refresh, and still none twice */
	sim_new(8333333, 12 * MS);
	run(300 * MS);
	seen_reset();
	run(1000 * MS);
	right("slow: none given back while it is read");
	CHECK(S.shown >= 58 && S.shown <= 61, "60 a second when drawing takes longer than a refresh");
	CHECK(S.twice == 0 && S.unfinished == 0, "none sent twice, none unfinished");

	/* the drawer stops: nothing is sent */
	S.stop = true;
	run(100 * MS);
	seen_reset();
	run(1000 * MS);
	CHECK(S.shown == 0 && S.twice == 0 && S.gone == 0, "nothing new: nothing sent, and the one shown kept");

	/* no pulse: the timer */
	sim_new(0, 4 * MS);
	run(2000 * MS);
	seen_reset();
	run(1000 * MS);
	right("timer: none given back while it is read");
	CHECK(S.shown >= 118 && S.shown <= 121, "120 a second on the timer");
}

static void
reports(void)
{
	/* the beginning of a frame is not reported, its end is */
	sim_new(8333333, 2 * MS);
	S.say_began = false;
	run(1500 * MS);
	right("no beginnings: none given back while it is read");
	CHECK(!S.f.off && S.shown > 60, "the end of a frame does as proof");
	/* its end comes late, after half a refresh, and the frame begins late */
	sim_new(8333333, 2 * MS);
	S.begin_after = 3 * MS;
	S.frame_ns = 4500 * US;
	run(1500 * MS);
	right("late beginnings: none given back while it is read");
	CHECK(!S.f.off && S.shown > 100, "and shown all the same");
	/* nothing is reported: copies take over, and everything comes back */
	sim_new(8333333, 2 * MS);
	S.say_began = S.say_done = S.count = false;
	run(200 * MS);
	CHECK(S.f.off, "without a report it is given up");
	CHECK(S.order == 0 && S.shown <= 2, "at once");
	CHECK(S.refused <= 1, "at most one refused");
	disp_flip_leave(&S.f);
	disp_pacing_present(&S.p);
	S.reg = OWN;
	run(3000 * MS);
	CHECK(S.gone == S.name - 1, "and every one given back in the end");
	/* the controller stops in the middle of a frame */
	sim_new(8333333, 2 * MS);
	run(500 * MS);
	S.frame_ns = 0;
	S.say_began = false;
	S.ends = ~0ull;
	run(500 * MS);
	CHECK(S.f.off && S.wrong == 0, "a controller that stops: given up, and what it was reading not given back");
	/* a frame that never ends although it began */
	sim_new(8333333, 2 * MS);
	S.frame_ns = 0;
	run(200 * MS);
	CHECK(S.p.forced > 0 && S.shown < 30, "a frame that does not end is not followed by one at every refresh");
}

static struct disp_flip F;

static void
says(uint64_t cookie, uint32_t what, const char *why)
{
	struct disp_flip_say said = { 0, 0 };

	CHECK(disp_flip_take(&F, &said) && said.cookie == cookie && said.what == what, why);
}

static void
silent(const char *why)
{
	struct disp_flip_say said;

	CHECK(!disp_flip_take(&F, &said), why);
}

static void
steps(void)
{
	const uint32_t period = 8333333;
	struct disp_flip_frame a = { 0x1000, 1, 4352 }, b = { 0x2000, 2, 4352 }, none = { 0, 3, 4352 }, unnamed = { 0x3000, 0, 4352 };
	uint64_t t = 1000 * MS;

	memset(&F, 0, sizeof(F));
	CHECK(disp_flip_queue(&F, &none) == DISP_FLIP_BAD && disp_flip_queue(&F, &unnamed) == DISP_FLIP_BAD, "no address or no name");
	CHECK(!disp_flip_ready(&F, true) && disp_flip_settled(&F) && !disp_flip_proving(&F), "nothing there");
	CHECK(disp_flip_queue(&F, &a) == DISP_FLIP_OK && disp_flip_queue(&F, &b) == DISP_FLIP_FULL, "one waits, not two");
	CHECK(!disp_flip_settled(&F), "one that waits is held");
	CHECK(!disp_flip_ready(&F, false) && disp_flip_ready(&F, true), "shown when it is drawn");
	disp_flip_started(&F, false, false, t);
	silent("a frame without it says nothing");
	disp_flip_started(&F, true, true, t);
	says(1, DISP_FLIP_SHOWN, "shown");
	CHECK(disp_flip_settled(&F) && F.shown == 1, "the first has nothing to give back");
	disp_flip_started(&F, false, false, t);
	CHECK(F.shown == 1 && F.held_n == 0, "sent again as it is: still shown");
	(void)disp_flip_refresh(&F);
	/* the second: the first is held until the second's frame began */
	CHECK(disp_flip_queue(&F, &b) == DISP_FLIP_OK, "the next");
	disp_flip_started(&F, true, true, t += period);
	says(2, DISP_FLIP_SHOWN, "shown");
	(void)disp_flip_refresh(&F);
	CHECK(!disp_flip_settled(&F) && disp_flip_proving(&F), "the one before is held, and an early look is worth it");
	disp_flip_look(&F, false, false, t + MS, period);
	silent("no proof");
	disp_flip_look(&F, false, true, t + MS, period);
	silent("an end so soon is the frame before's");
	CHECK(disp_flip_queue(&F, &a) == DISP_FLIP_OK && !disp_flip_ready(&F, true), "no third while the first is held");
	disp_flip_look(&F, true, false, t + MS, period);
	says(1, DISP_FLIP_GONE, "given back when the next began");
	silent("once");
	CHECK(disp_flip_ready(&F, true), "and now the third");
	/* the display service copies something newer instead */
	disp_flip_leave(&F);
	says(1, DISP_FLIP_GONE, "the one that waited is not shown any more, and nothing has to be drawn for it");
	CHECK(F.shown == 2 && F.leaving, "the one shown stays until the copy is sent");
	silent("not given back yet");
	disp_flip_started(&F, false, false, t += period);
	disp_flip_look(&F, false, true, t + period, period);
	says(2, DISP_FLIP_GONE, "given back once the copy was");
	CHECK(disp_flip_settled(&F) && F.shown == 0, "nothing held");
	/* a surface newer than the copy, before the copy was sent */
	CHECK(disp_flip_queue(&F, &a) == DISP_FLIP_OK, "again");
	disp_flip_started(&F, true, true, t += period);
	says(1, DISP_FLIP_SHOWN, "shown");
	disp_flip_leave(&F);
	CHECK(disp_flip_queue(&F, &b) == DISP_FLIP_OK, "one after the copy");
	disp_flip_started(&F, true, true, t += period);
	says(2, DISP_FLIP_SHOWN, "shown instead of the copy");
	CHECK(!F.leaving && F.shown == 2, "and the copy forgotten");
	disp_flip_look(&F, true, true, t, period);
	says(1, DISP_FLIP_GONE, "the first back");
	/* the same surface again while it is shown: counted twice */
	CHECK(disp_flip_queue(&F, &b) == DISP_FLIP_OK, "the one shown again");
	disp_flip_started(&F, true, true, t += period);
	says(2, DISP_FLIP_SHOWN, "shown again");
	disp_flip_look(&F, true, true, t, period);
	says(2, DISP_FLIP_GONE, "given back for the first time");
	CHECK(F.shown == 2, "and still shown");
	/* one that is never drawn */
	CHECK(disp_flip_queue(&F, &a) == DISP_FLIP_OK, "one that is never drawn");
	for (uint32_t i = 0; i < DISP_FLIP_UNDRAWN; i++) {
		CHECK(!disp_flip_ready(&F, false), "waited for");
		CHECK(!disp_flip_refresh(&F), "without giving up");
	}
	CHECK(disp_flip_ready(&F, false), "a second, then shown as it is");
	disp_flip_started(&F, true, false, t += period);
	CHECK(F.unfinished == 1, "and counted");
	says(1, DISP_FLIP_SHOWN, "shown");
	/* no proof ever */
	CHECK(!disp_flip_refresh(&F), "the refresh it was started at does not count");
	CHECK(disp_flip_queue(&F, &b) == DISP_FLIP_OK && F.undrawn == 0, "one more waits, from nothing");
	for (uint32_t i = 1; i < DISP_FLIP_STALL; i++) {
		CHECK(!disp_flip_refresh(&F), "patience");
	}
	CHECK(disp_flip_refresh(&F) && F.off, "given up, and said once");
	says(2, DISP_FLIP_REFUSED, "the one that waited is to be drawn another way");
	silent("the held one is not given back yet");
	CHECK(disp_flip_queue(&F, &b) == DISP_FLIP_OFF && !disp_flip_ready(&F, true), "nothing more this way");
	disp_flip_leave(&F);
	disp_flip_started(&F, false, false, t += period);
	for (uint32_t i = 0; i < DISP_FLIP_LET_GO; i++) {
		silent("held on to");
		CHECK(!disp_flip_refresh(&F), "not given up twice");
	}
	(void)disp_flip_refresh(&F);
	says(2, DISP_FLIP_GONE, "in the end everything comes back");
	says(1, DISP_FLIP_GONE, "in order");
	silent("and that was all");
	/* a caller that does not listen is not sent more than there is room for */
	memset(&F, 0, sizeof(F));
	for (uint32_t i = 1; i < 100; i++) {
		struct disp_flip_frame f = { i * 0x1000ull, i, 4352 };

		if (disp_flip_queue(&F, &f) == DISP_FLIP_OK) {
			disp_flip_started(&F, true, true, t += period);
			disp_flip_look(&F, true, true, t, period);
		}
	}
	CHECK(F.says_n >= DISP_FLIP_SAYS - DISP_FLIP_SAYS_EACH && F.says_n + 4 <= DISP_FLIP_SAYS, "none lost for want of room");
}

static void
idles(void)
{
	struct disp_idle i = { .idle_hz = 60, .after_ns = 1000 * MS };
	uint64_t t = 5000 * MS;

	disp_idle_full(&i, 120, t);
	CHECK(disp_idle_look(&i, false, false, t + 999 * MS) == 0, "not yet");
	CHECK(disp_idle_look(&i, true, false, t += 999 * MS) == 0, "a frame: counted anew");
	CHECK(disp_idle_look(&i, false, false, t + 999 * MS) == 0, "not yet either");
	CHECK(disp_idle_look(&i, false, true, t += 1000 * MS) == 0, "not while a frame is sent");
	CHECK(disp_idle_look(&i, false, false, t + 999 * MS) == 0, "and a second from then");
	CHECK(disp_idle_look(&i, false, false, t += 1000 * MS) == 60, "a second of nothing");
	CHECK(disp_idle_look(&i, false, false, t) == 0, "told once");
	CHECK(disp_idle_look(&i, true, false, t) == 0, "nothing more while the panel is told");
	disp_idle_told(&i, 60, true, t);
	CHECK(i.low && disp_idle_look(&i, false, false, t + 5000 * MS) == 0, "low, and stays so");
	CHECK(disp_idle_look(&i, true, true, t) == 0, "not while a frame is sent");
	CHECK(disp_idle_look(&i, true, false, t) == 120, "a frame: back at once");
	disp_idle_told(&i, 120, true, t);
	CHECK(!i.low && disp_idle_look(&i, false, false, t + MS) == 0, "full");
	CHECK(disp_idle_look(&i, false, false, t += 1000 * MS) == 60, "and low again after a second");
	disp_idle_told(&i, 60, true, t);
	disp_idle_full(&i, 120, t);
	CHECK(!i.low && disp_idle_look(&i, true, false, t) == 0, "somebody set the rate: that is the full one");
	CHECK(disp_idle_look(&i, false, false, t += 1000 * MS) == 60, "low");
	disp_idle_told(&i, 60, false, t);
	CHECK(!i.low && disp_idle_look(&i, false, false, t + 9000 * MS) == 0, "a panel that refuses is left alone");
	i = (struct disp_idle){ .idle_hz = 60, .after_ns = 1000 * MS };
	disp_idle_full(&i, 60, t);
	CHECK(disp_idle_look(&i, false, false, t + 9000 * MS) == 0, "already as low");
	i = (struct disp_idle){ .after_ns = 1000 * MS };
	disp_idle_full(&i, 120, t);
	CHECK(disp_idle_look(&i, false, false, t + 9000 * MS) == 0 && !i.changing, "not asked for");
}

/* the pacer's two new words */
static void
pacer(void)
{
	struct disp_pacing p;
	uint64_t t = 1000 * MS;

	disp_pacing_init(&p, 120);
	p.on_demand = true;
	CHECK(!disp_pacing_tick(&p, 0, 0, t), "nothing to show");
	p.offered = true;
	CHECK(disp_pacing_tick(&p, 0, 0, t += 9 * MS), "a surface offered is started");
	CHECK(!p.offered && !p.dirty, "once");
	CHECK(!disp_pacing_tick(&p, DISP_EV_FRAME_DONE, 1, t += 9 * MS), "and not again");
	p.paused = true;
	disp_pacing_present(&p);
	CHECK(!disp_pacing_tick(&p, 0, 1, t += 9 * MS) && p.dirty && p.vsyncs == 4, "nothing while the panel is told its rate");
	p.paused = false;
	CHECK(disp_pacing_tick(&p, 0, 1, t += 9 * MS), "then what waited");
}

int
main(void)
{
	steps();
	idles();
	pacer();
	rates();
	reports();
	printf("disp-flip-test: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
