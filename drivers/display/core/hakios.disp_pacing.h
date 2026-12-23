/* SPDX-License-Identifier: MIT-0 */
/*
 * When a frame is sent to a command-mode panel, apart from the kernel so that a host test can hold it
 * (tools/disp_pacing_test.c, tools/disp-pacing-test.sh). Such a panel keeps its own copy of the picture and shows a new
 * one only when the display controller sends it; on a controller whose frames software starts (the Pixel 10's DC9x00),
 * something has to decide, every refresh, whether to start one. This is that decision, and the clock it runs on. It
 * touches no hardware: the display core (hakios.disp_core.c) gives it what the controller reported and the time, and
 * starts a frame when it says so. Plain C, no kernel header (a codec: tools/arch-layers.conf).
 *
 * The refresh clock ("vsync"), best first:
 *   - the panel's tearing-effect pulse (DISP_EV_TE), where the controller reports it: the panel's own blanking, so a
 *     frame started on it is not shown half old, half new. Its spacing is measured and names the rate (60 or 120 Hz);
 *   - a timer at the rate asked for, while no pulse has been seen (the first refreshes, a controller that does not
 *     report it, a panel asleep). The pulse is looked for with quick polls for DISP_HUNT_VSYNCS refreshes, then given up
 *     until the rate is set or the display turned on again.
 * On the pulse the controller is looked at once a refresh, so a panel that went from 60 to 120 Hz unasked would not be
 * noticed (every look sees a pulse): whoever changes the panel's mode says so (disp_pacing_set_hz).
 * A frame is started on a refresh when there is something to show (every refresh until somebody presents: then only
 * presented frames) and the frame before has been reported done, or has had DISP_STALL_VSYNCS refreshes to be.
 */
#ifndef HAKIOS_DISP_PACING_H
#define HAKIOS_DISP_PACING_H

#include <stdbool.h>
#include <stdint.h>
#include "hakios.disp_timing.h"

/* what a controller reports, as its driver hands it over (each seen since last asked) */
#define DISP_EV_TE              (1u << 0)       /* the panel's tearing-effect pulse began */
#define DISP_EV_FRAME_START     (1u << 1)
#define DISP_EV_FRAME_DONE      (1u << 2)
#define DISP_EV_UNDERRUN        (1u << 3)

#define DISP_VSYNC_HUNT         0u              /* the timer, the pulse looked for with quick polls */
#define DISP_VSYNC_TE           1u              /* the panel's pulse */
#define DISP_VSYNC_TIMER        2u              /* the timer, the pulse given up */

#define DISP_STALL_VSYNCS       4u              /* refreshes a frame may stay unreported before the next is started anyway */
#define DISP_TE_LOST            4u              /* pulses missed in a row before the timer takes over again */
#define DISP_HUNT_VSYNCS        120u            /* refreshes the pulse is looked for before it is given up */
#define DISP_HUNT_POLL_NS       500000u         /* a poll every 0.5 ms while looking: tells 8.3 ms from 16.7 ms */
#define DISP_TICK_MIN_NS        250000u         /* never sooner than this after a tick */
#define DISP_SLEEP_PERIODS      8u              /* asleep: a look every so many periods */
#define DISP_TE_LOOK_DIV        16u             /* on the pulse: the first look this part of a period after it is due */
#define DISP_TE_RETRY_DIV       8u              /* and then every this part of a period until it is seen */
#define DISP_TE_CREEP_DIV       64u             /* a pulse seen at the first look: the next is due this part sooner */

static const uint32_t disp_pacing_rates[] = { 120, 60 };
#define DISP_PACING_RATES       (sizeof(disp_pacing_rates) / sizeof(disp_pacing_rates[0]))

struct disp_pacing {
	uint32_t period_ns;             /* the refresh period in use: asked for, then measured */
	uint8_t source;                 /* DISP_VSYNC_* */
	bool primed;                    /* the first tick has been */
	bool on_demand;                 /* somebody presents: only presented frames are started */
	bool dirty;                     /* presented, not yet started */
	bool busy;                      /* started, not yet reported done */
	bool asleep;                    /* the display is off: nothing is started */
	bool offered;                   /* a surface may be shown at this look (hakios.disp_flip.h): as good as presented */
	bool paused;                    /* refreshes are counted, nothing is started (the panel is being told another rate) */
	bool plain;                     /* the timer alone and a frame every refresh, whatever is seen or presented */
	uint32_t busy_vsyncs;           /* refreshes the started frame has stayed unreported */
	uint32_t te_missed;             /* pulses missed in a row */
	uint32_t te_looks;              /* looks since the pulse was due that did not see it */
	uint32_t hunted;                /* refreshes the pulse has been looked for */
	uint32_t count_at_start;        /* the controller's frame counter when the frame was started */
	uint64_t last_vsync_ns;
	uint64_t last_te_ns;            /* when the last pulse is taken to have begun: what the looks are timed from */
	uint64_t te_seen_ns;            /* when it was seen: what the rate is measured from */
	struct disp_rate_filter rate;
	uint64_t vsyncs, starts, dones, forced, underruns;
	uint64_t te_pulses;             /* looks that saw a pulse */
};

static inline void
disp_pacing_hunt(struct disp_pacing *p)
{
	p->source = p->plain ? DISP_VSYNC_TIMER : DISP_VSYNC_HUNT;
	p->hunted = 0;
	p->te_missed = 0;
	p->te_looks = 0;
	p->last_te_ns = 0;
	p->te_seen_ns = 0;
	p->rate.hz = 0;
	p->rate.candidate = 0;
	p->rate.run = 0;
}

/* start over at a rate (60 when the rate is one no panel has); a frame every refresh until somebody presents */
static inline void
disp_pacing_init(struct disp_pacing *p, uint32_t hz)
{
	uint32_t period = disp_period_ns(hz);

	*p = (struct disp_pacing){ 0 };
	p->period_ns = period != 0 ? period : disp_period_ns(60);
	disp_pacing_hunt(p);
}

/* the rate was changed (the panel was told another mode): measured again from nothing */
static inline void
disp_pacing_set_hz(struct disp_pacing *p, uint32_t hz)
{
	uint32_t period = disp_period_ns(hz);

	if (period != 0) {
		p->period_ns = period;
	}
	disp_pacing_hunt(p);
}

/* a frame was drawn: it is started at the next refresh, and from now on only such frames are */
static inline void
disp_pacing_present(struct disp_pacing *p)
{
	p->on_demand = !p->plain;
	p->dirty = true;
}

/* the plain way, for a controller or a panel that turns out not to do as expected: the timer at the rate asked for, the
 * pulse never looked for, and a frame every refresh whoever presents */
static inline void
disp_pacing_plain(struct disp_pacing *p)
{
	p->plain = true;
	p->on_demand = false;
	disp_pacing_hunt(p);
}

/* the display turned off or on. Off: nothing is started. On: the picture is sent again whoever presents, and the pulse
 * looked for again */
static inline void
disp_pacing_power(struct disp_pacing *p, bool on)
{
	if (on && p->asleep) {
		p->dirty = true;
		p->busy = false;
		p->busy_vsyncs = 0;
		p->primed = false;
		disp_pacing_hunt(p);
	}
	p->asleep = !on;
}

/*
 * Is this look a refresh? Updates the clock.
 *
 * On the pulse there is no interrupt's time to go by, only "a pulse began since the last look", so the looks are what
 * keeps step: one a sixteenth of a period after a pulse is due, and, while it has not come, one every eighth. A pulse
 * seen at the first look moves the next due time a period on less a sixty-fourth (the looks creep earlier, faster than
 * any panel's clock differs from this one's); one seen at a later look came in the eighth before it, and the due time is
 * put in the middle of that. So a frame is started within an eighth of a period of its pulse (and what the two clocks
 * differ by in one), however long it runs.
 */
static inline bool
disp_pacing_vsync(struct disp_pacing *p, uint32_t events, uint64_t now_ns)
{
	bool vsync = false;

	if (events & DISP_EV_TE) {
		p->te_pulses++;
	}
	if ((events & DISP_EV_TE) && p->source != DISP_VSYNC_TIMER) {
		/* not on the timer once the pulse is given up: looked at once a period, every look would see a pulse, and the
		 * timer's own rate would be measured */
		bool in_step = p->source == DISP_VSYNC_TE;
		uint32_t period = p->period_ns;
		uint64_t due = p->last_te_ns + (uint64_t)period * (p->te_missed + 1u);

		if (p->te_seen_ns != 0) {
			uint32_t hz = disp_rate_filter_add(&p->rate, now_ns - p->te_seen_ns, disp_pacing_rates, DISP_PACING_RATES);
			if (hz != 0) {
				p->period_ns = disp_period_ns(hz);
				p->source = DISP_VSYNC_TE;
			}
		}
		if (!in_step || p->period_ns != period) {
			p->last_te_ns = now_ns;
		} else if (p->te_looks == 0) {
			p->last_te_ns = due - period / DISP_TE_CREEP_DIV;
		} else {
			p->last_te_ns = now_ns - period / DISP_TE_LOOK_DIV;
		}
		p->te_seen_ns = now_ns;
		p->te_missed = 0;
		p->te_looks = 0;
		if (p->source == DISP_VSYNC_TE) {
			return true;
		}
	} else if (p->source == DISP_VSYNC_TE) {
		p->te_looks++;
		if (now_ns >= p->last_te_ns + (uint64_t)p->period_ns * (p->te_missed + 1u) + p->period_ns / 4u) {
			p->te_looks = 0;
			if (++p->te_missed >= DISP_TE_LOST) {
				disp_pacing_hunt(p);
				p->last_vsync_ns = now_ns;
				return true;    /* the timer takes over at once: the picture is not left waiting */
			}
		}
	}
	if (p->source == DISP_VSYNC_TE) {
		return false;
	}
	if (!p->primed || now_ns - p->last_vsync_ns >= p->period_ns) {
		/* the timer: in step unless a whole period was lost */
		p->last_vsync_ns = (!p->primed || now_ns - p->last_vsync_ns >= 2ull * p->period_ns) ? now_ns :
		    p->last_vsync_ns + p->period_ns;
		vsync = true;
		if (p->source == DISP_VSYNC_HUNT && ++p->hunted >= DISP_HUNT_VSYNCS) {
			p->source = DISP_VSYNC_TIMER;
		}
	}
	return vsync;
}

/*
 * One look at the controller: what it reported since the last (DISP_EV_*), its frame counter (a controller without one
 * gives a constant), and the time. True: start a frame now.
 */
static inline bool
disp_pacing_tick(struct disp_pacing *p, uint32_t events, uint32_t frame_count, uint64_t now_ns)
{
	bool vsync;

	if (events & DISP_EV_UNDERRUN) {
		p->underruns++;
	}
	if (p->busy && ((events & DISP_EV_FRAME_DONE) || frame_count != p->count_at_start)) {
		p->busy = false;
		p->dones++;
	}
	if (p->asleep) {
		return false;
	}
	vsync = disp_pacing_vsync(p, events, now_ns);
	p->primed = true;
	if (!vsync) {
		return false;
	}
	if (p->source == DISP_VSYNC_TE) {
		p->last_vsync_ns = now_ns;
	}
	p->vsyncs++;
	if (p->busy) {
		p->busy_vsyncs++;
	}
	if (p->paused || (p->on_demand && !p->dirty && !p->offered)) {
		return false;
	}
	if (p->busy) {
		if (p->busy_vsyncs < DISP_STALL_VSYNCS) {
			return false;
		}
		p->forced++;
	}
	p->busy = true;
	p->busy_vsyncs = 0;
	p->dirty = false;
	p->offered = false;
	p->count_at_start = frame_count;
	p->starts++;
	return true;
}

/* when to look next (absolute, the same clock as the ticks') */
static inline uint64_t
disp_pacing_next_ns(const struct disp_pacing *p, uint64_t now_ns)
{
	uint64_t next;

	if (p->asleep) {
		return now_ns + (uint64_t)p->period_ns * DISP_SLEEP_PERIODS;
	}
	if (p->source == DISP_VSYNC_HUNT) {
		next = now_ns + DISP_HUNT_POLL_NS;
	} else if (p->source == DISP_VSYNC_TE) {
		/* just after the next pulse is due; if that has passed, an eighth of a period on */
		next = p->last_te_ns + (uint64_t)p->period_ns * (p->te_missed + 1u) + p->period_ns / DISP_TE_LOOK_DIV;
		if (next <= now_ns) {
			next = now_ns + p->period_ns / DISP_TE_RETRY_DIV;
		}
	} else {
		next = p->last_vsync_ns + p->period_ns;
	}
	return next < now_ns + DISP_TICK_MIN_NS ? now_ns + DISP_TICK_MIN_NS : next;
}

#endif /* HAKIOS_DISP_PACING_H */
