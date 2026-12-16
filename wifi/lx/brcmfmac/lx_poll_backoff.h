/*
 * How long lx_pci.c's thread waits before it looks at the chip's interrupt again, when the chip is polled
 * (brcmfmac_poll=1, the default on the Galaxy S9: INTx has no GIC attach on this tree). Plain arithmetic, compiled on
 * the host by tools/lx-poll-backoff-test.sh.
 *
 * Today the thread looks every brcmfmac_poll_ms (2 ms): 500 looks a second, each a read of BAR0 that keeps the PCIe link
 * awake, and on a phone at rest 0.4 % of them find anything (the log of 12 December: 4444978 looks, 18050 with
 * something, in 10016 s). With an idle ceiling given (the boot-arg brcmfmac_poll_idle_ms, 0 or none: off, as today),
 * a run of LX_BACKOFF_EMPTY empty looks doubles the wait, up to that ceiling (at most LX_BACKOFF_MAX_MS); the first
 * look that finds something puts it back to brcmfmac_poll_ms at once. So a busy link is polled as today, and a quiet
 * one as seldom as the ceiling after about LX_BACKOFF_EMPTY * (ceiling - base) * 2 ms of nothing. What a longer wait
 * costs is latency: a frame for the phone after a quiet spell waits up to the ceiling before the host sees it.
 */
#ifndef _LX_POLL_BACKOFF_H_
#define _LX_POLL_BACKOFF_H_

#define LX_BACKOFF_EMPTY	64u		/* empty looks before the wait doubles */
#define LX_BACKOFF_MAX_MS	50u		/* the most the idle ceiling may be */

struct lx_backoff {
	unsigned ms;				/* the wait now (0: not started) */
	unsigned empty;				/* empty looks since the wait last changed or something was found */
};

/* the idle ceiling as given: 0 (off) stays 0, otherwise at least base_ms and at most LX_BACKOFF_MAX_MS */
static inline unsigned
lx_backoff_ceiling(unsigned base_ms, unsigned given_ms)
{
	if (given_ms == 0) {
		return (0);
	}
	if (given_ms > LX_BACKOFF_MAX_MS) {
		given_ms = LX_BACKOFF_MAX_MS;
	}
	return (given_ms < base_ms ? base_ms : given_ms);
}

/* the wait after a look that found something (found) or not; ceiling_ms from lx_backoff_ceiling() */
static inline unsigned
lx_backoff_next(struct lx_backoff *b, unsigned base_ms, unsigned ceiling_ms, int found)
{
	if (ceiling_ms <= base_ms || found || b->ms < base_ms) {
		b->ms = base_ms;
		b->empty = 0;
		if (ceiling_ms <= base_ms || found) {
			return (b->ms);
		}
	}
	if (++b->empty >= LX_BACKOFF_EMPTY && b->ms < ceiling_ms) {
		b->empty = 0;
		b->ms = b->ms > ceiling_ms / 2 ? ceiling_ms : b->ms * 2;
	}
	return (b->ms);
}

#endif /* _LX_POLL_BACKOFF_H_ */
