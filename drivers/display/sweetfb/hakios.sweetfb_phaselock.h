/* SPDX-License-Identifier: MIT-0 */
/*
 * The vsync tick locked to the panel's refresh (boot-arg sweetfb_lock, on by default; sweetfb_lock=0 or
 * kern.hakios.sweetfb_lock=0 leaves the tick on its free 60 Hz grid). Plain C over times in nanoseconds, no kernel: the
 * xnu fork's iokit/Kernel/arm/SweetFramebuffer.cpp calls it from its vsync tick and from an edge probe,
 * tools/sweetfb_phaselock_test.c checks it on a host.
 *
 * Why (phone 2, 18 December 2026, notes/scion/solid60-1218.md). The framebuffer's tick, which tells backboardd a vsync
 * happened and puts the newest frame on the panel, runs on a timer grid of exactly 16.666667 ms. The panel runs on its
 * own clock (command mode, its TE line): measured 16.6590 to 16.6675 ms from the DECON's frame counter, so the tick's
 * place inside the refresh drifts by ~0.06 ms a second and sweeps the whole refresh every few minutes. Where it sits
 * near the moment the DECON takes a flip, timer jitter (up to ~1 ms) and the present's own time (copy 1-2 ms) put two
 * flips into one refresh (the first is never shown) and none into the next: in the app switcher 20 frames of 518 were
 * flipped over and 18 refreshes repeated a frame in 9 s; three of ten traces that day sat on the edge.
 *
 * What it does. A probe reads the DECON's frame counter around the moment it is expected to change (a short spin, about
 * once a second; the first one, and after the counter was not where it should be, over a whole refresh) and keeps the
 * time of the latest change (an edge) and the refresh period (from edges far apart: drift-free to well under a
 * microsecond a refresh). The probe also measures, a few times, how far the moment a flip is taken (the shadow request
 * cleared) is from the counter's change, since the counter may count at the end of a frame rather than at its start.
 * The tick's next deadline is then moved toward `target` after the moment a flip is taken, at most `max_step` a tick
 * (so backboardd's display link sees only small changes), and the grid's interval becomes the panel's period, so it
 * stays there. Late GPU work then has most of a refresh before it misses one, and no two flips share a refresh.
 */
#ifndef HAKIOS_SWEETFB_PHASELOCK_H
#define HAKIOS_SWEETFB_PHASELOCK_H

#include <stdint.h>

#define SPL_NOMINAL_NS     16666667ULL  /* 60 Hz, until measured */
#define SPL_PERIOD_MIN_NS  16000000ULL  /* a period outside this is not believed (55..62.5 Hz) */
#define SPL_PERIOD_MAX_NS  18200000ULL
#define SPL_RELOCK_NS      2000000ULL   /* an edge this far from where the period says: the DECON restarted, lock again */
#define SPL_BASE_REFRESHES 8            /* edges at least this many refreshes apart give the period */
#define SPL_SETTLE_REFRESHES 120        /* until the anchor is this far back, probes come every SPL_BASE_REFRESHES */
#define SPL_LEAD_NS        3000000ULL   /* a probe is planned for an edge at least this far ahead */
#define SPL_WIN_NS         300000ULL    /* a probe reads from this long before the expected edge to as long after */
#define SPL_WIN_MAX_NS     2000000ULL   /* and widens with each probe that found no edge, up to this */
#define SPL_EVERY_NS       1000000000ULL        /* a probe a second once locked */
#define SPL_LATCH_SAMPLES  5            /* latch offsets measured before the median is used */
#define SPL_TARGET_NS      1500000LL    /* the tick this long after a flip is taken (kern.hakios.sweetfb_lock, in us) */
#define SPL_STEP_NS        250000LL     /* the tick moved at most this much a tick */

struct spl_state {
	uint64_t period_ns;             /* the refresh period, measured (SPL_NOMINAL_NS until then) */
	uint64_t anchor_ns;             /* an edge: when the counter became anchor_count */
	uint32_t anchor_count;
	uint64_t edge_ns;               /* the latest edge seen */
	uint32_t edge_count;
	int locked;                     /* an edge is known */
	int misses;                     /* probes in a row that found no edge where expected */
	int64_t latch_ns;               /* a flip is taken this long after the counter's change, in (-period/2, period/2] */
	int latch_known;
	int64_t latch_s[SPL_LATCH_SAMPLES];
	unsigned latch_n;
	uint32_t probes, relocks, steps;
};

static inline void
spl_init(struct spl_state *s)
{
	*s = (struct spl_state){ .period_ns = SPL_NOMINAL_NS };
}

/* x wrapped into (-p/2, p/2] */
static inline int64_t
spl_wrap(int64_t x, uint64_t p)
{
	int64_t h = (int64_t)(p / 2), r = x % (int64_t)p;
	if (r > h) {
		r -= (int64_t)p;
	} else if (r <= -h) {
		r += (int64_t)p;
	}
	return r;
}

/* where the counter's edge for `count` should be, by the anchor and the period */
static inline uint64_t
spl_predict(const struct spl_state *s, uint32_t count)
{
	return s->anchor_ns + (uint64_t)(uint32_t)(count - s->anchor_count) * s->period_ns;
}

/* a probe saw the counter change to `count` at `t` (ns) */
static inline void
spl_edge(struct spl_state *s, uint64_t t, uint32_t count)
{
	s->probes++;
	s->misses = 0;
	if (s->locked) {
		int64_t off = (int64_t)(t - spl_predict(s, count));
		uint32_t n = count - s->anchor_count;
		if (n == 0 || n > 0x7fffffffu || off > (int64_t)SPL_RELOCK_NS || off < -(int64_t)SPL_RELOCK_NS) {
			s->locked = 0;          /* not where it should be: the DECON stopped or restarted */
			s->relocks++;
		}
	}
	if (!s->locked) {
		s->anchor_ns = s->edge_ns = t;
		s->anchor_count = s->edge_count = count;
		s->locked = 1;
		return;
	}
	s->edge_ns = t;
	s->edge_count = count;
	uint32_t n = count - s->anchor_count;
	if (n >= SPL_BASE_REFRESHES) {
		uint64_t p = (t - s->anchor_ns + n / 2) / n;
		if (p >= SPL_PERIOD_MIN_NS && p <= SPL_PERIOD_MAX_NS) {
			s->period_ns = p;
		}
	}
}

/* a probe found no edge in its window (it was not late itself): wider next time, a whole refresh after three */
static inline void
spl_miss(struct spl_state *s)
{
	s->probes++;
	if (++s->misses >= 3) {
		s->locked = 0;
		s->misses = 0;
		s->relocks++;
	}
}

/* a flip asked for before `t_count` (the counter's change) was taken (the shadow request cleared) at `t_latch` */
static inline void
spl_latch(struct spl_state *s, uint64_t t_latch, uint64_t t_count)
{
	int64_t d = spl_wrap((int64_t)(t_latch - t_count), s->period_ns);
	if (s->latch_n < SPL_LATCH_SAMPLES) {
		s->latch_s[s->latch_n++] = d;
	} else {
		/* (later samples replace the oldest: the offset is a property of the panel mode, it does not drift) */
		for (unsigned i = 1; i < SPL_LATCH_SAMPLES; i++) {
			s->latch_s[i - 1] = s->latch_s[i];
		}
		s->latch_s[SPL_LATCH_SAMPLES - 1] = d;
	}
	if (s->latch_n == SPL_LATCH_SAMPLES) {
		int64_t v[SPL_LATCH_SAMPLES];
		for (unsigned i = 0; i < SPL_LATCH_SAMPLES; i++) {
			v[i] = s->latch_s[i];
		}
		for (unsigned i = 1; i < SPL_LATCH_SAMPLES; i++) {
			for (unsigned j = i; j > 0 && v[j - 1] > v[j]; j--) {
				int64_t x = v[j]; v[j] = v[j - 1]; v[j - 1] = x;
			}
		}
		s->latch_ns = v[SPL_LATCH_SAMPLES / 2];
		s->latch_known = 1;
	}
}

/*
 * The next probe: from `*start` (ns), read the counter for `*spin` ns. Not locked: now, over a whole refresh and a bit.
 * Locked: around the first edge at least SPL_LEAD_NS after `now` (when `pace`, also SPL_BASE_REFRESHES refreshes on while the
 * lock is young, then SPL_EVERY_NS; at once after a miss), the window wider
 * after misses.
 */
static inline void
spl_plan(const struct spl_state *s, uint64_t now, int pace, uint64_t *start, uint64_t *spin)
{
	if (!s->locked) {
		*start = now;
		*spin = s->period_ns + 1000000ULL;
		return;
	}
	uint64_t win = SPL_WIN_NS << s->misses;
	if (win > SPL_WIN_MAX_NS) {
		win = SPL_WIN_MAX_NS;
	}
	/* (soon after a lock the period is known only from a few refreshes: the next probes come close, then a second apart) */
	int young = (uint32_t)(s->edge_count - s->anchor_count) < SPL_SETTLE_REFRESHES;
	uint64_t want = now + SPL_LEAD_NS + (!pace || s->misses ? 0 : young ? SPL_BASE_REFRESHES * s->period_ns : SPL_EVERY_NS);
	uint64_t k = want > s->edge_ns ? (want - s->edge_ns + s->period_ns - 1) / s->period_ns : 0;
	uint64_t e = spl_predict(s, s->edge_count + (uint32_t)k);
	*start = e - win;
	*spin = 2 * win;
}

/*
 * The tick: `next` (ns) is where the grid would fire next. Returns it moved toward `target` after the moment a flip is
 * taken (the counter's edge plus the latch offset once measured), by at most `step`; `*interval` is the period to keep.
 * Not locked: `next` unchanged, the nominal interval.
 */
static inline uint64_t
spl_tick(struct spl_state *s, uint64_t next, int64_t target, int64_t step, uint64_t *interval)
{
	*interval = s->period_ns;
	if (!s->locked) {
		return next;
	}
	uint64_t ref = s->edge_ns + (uint64_t)(s->latch_known ? s->latch_ns : 0);
	int64_t err = spl_wrap((int64_t)(next - ref) - target, s->period_ns);
	if (err > step) {
		err = step;
	} else if (err < -step) {
		err = -step;
	}
	if (err != 0) {
		s->steps++;
	}
	return next - (uint64_t)err;
}

#endif /* HAKIOS_SWEETFB_PHASELOCK_H */
