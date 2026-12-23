/* SPDX-License-Identifier: MIT-0 */
/*
 * The display core's kernel side (hakios.disp_core.h says what it is for): the one controller and the one panel that
 * registered, the calls of the display service passed on to them, and, for a controller whose frames software starts,
 * the thread call that looks at it and starts them when hakios.disp_pacing.h says so. Nothing here knows a SoC: no
 * register, no address. Every five seconds in which frames were started, one line says how many and on what clock.
 *
 * Boot arguments (both off by default; docs/pixel10-scanout.md):
 *   disp_scanout=1  surfaces the display service offers to have shown as they are are looked at and logged, and copied
 *   disp_scanout=2  they are shown (hakios.disp_flip.h), where the controller's driver can; copied when anything is wrong
 *   disp_idle_hz=N  the panel at N Hz while no new picture comes (hakios.disp_idle.h), disp_idle_ms=N after so long (1000)
 *
 * Nothing in this file has run on a phone. The pacing is held by tools/disp-pacing-test.sh on a computer, who holds which
 * surface and the idle rate by tools/disp-flip-test.sh.
 */

#include <stdint.h>
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/thread_call.h>
#include <mach/mach_time.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/proc.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.disp_core.h"
#include "hakios.disp_flip.h"
#include "hakios.disp_idle.h"
#include "hakios.disp_pacing.h"

#define REPORT_NS       (5ull * NSEC_PER_SEC)
#define SETTLE_LOOK_MS  5
#define PROOF_LOOK_NS   (1ull * NSEC_PER_MSEC)          /* after a new surface's frame: has it begun, is the one before free */
#define IDLE_MS         1000u

static LCK_GRP_DECLARE(disp_group, "hakios.disp");
static LCK_MTX_DECLARE(disp_lock, &disp_group);         /* everything below, and every call into the two drivers' tables */

static const struct hakios_disp_ops *ctl;
static void *ctl_ctx;
static const struct hakios_disp_panel_ops *panel;
static void *panel_ctx;
static uint32_t asked_hz;
static bool paced;                                      /* the controller's frames are started here */
static struct disp_pacing pacing;
static thread_call_t pace_call;
static uint64_t reported_ns, reported_starts;
static bool panel_coming;                               /* a panel's driver is still asking its panel */
static void (*refresh_fn)(void *arg);                   /* the display service's, after every refresh */
static void *refresh_arg;

static bool scan_asked_done;                            /* disp_scanout= was read */
static uint32_t scan_mode;                              /* HAKIOS_DISP_SCAN_* */
static const struct hakios_disp_scan_ops *scan_client;
static struct disp_flip flip;
static thread_call_t tell_call;
static bool telling;
static bool scan_said;                                  /* why a surface was not taken, or the first that was: said once */
static uint64_t reported_shows;
static uint32_t kept_events;                            /* read (and so cleared) at a look between two refreshes */
static uint64_t due_ns;                                 /* when the next look that may be a refresh is */

static struct disp_idle idle;
static thread_call_t rate_call;
static uint32_t rate_hz;                                /* what rate_call is to tell the panel */

static uint64_t
now_ns(void)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns;
}

static const char *
source_name(uint32_t source)
{
	return source == DISP_VSYNC_TE ? "the panel's pulse" : source == DISP_VSYNC_HUNT ? "a timer (looking for the pulse)" : "a timer";
}

/* held: disp_lock */
static void
report(uint64_t now)
{
	if (now - reported_ns < REPORT_NS) {
		return;
	}
	if (pacing.starts != reported_starts) {
		say("disp: %s: %u Hz by %s; %llu refreshes, %llu frames started (+%llu), %llu done, %llu not reported done in time, "
		    "%llu underruns, %llu pulses seen\n", ctl->name, (uint32_t)((NSEC_PER_SEC + pacing.period_ns / 2) / pacing.period_ns),
		    source_name(pacing.source), pacing.vsyncs, pacing.starts, pacing.starts - reported_starts, pacing.dones,
		    pacing.forced, pacing.underruns, pacing.te_pulses);
	}
	if (flip.shows != reported_shows) {
		say("disp: %s: %llu surfaces shown as they are (+%llu), nothing copied; %llu refreshes spent waiting for one to be drawn, "
		    "%llu shown unfinished%s\n", ctl->name, flip.shows, flip.shows - reported_shows, flip.waits, flip.unfinished,
		    flip.off ? "; given up: copied from now on" : "");
	}
	reported_shows = flip.shows;
	reported_ns = now;
	reported_starts = pacing.starts;
}

/* held: disp_lock. Whoever has to be told or waits for the surfaces */
static void
flip_moved(void)
{
	if (flip.says_n != 0 && tell_call != NULL) {
		thread_call_enter(tell_call);
	}
	wakeup(&flip);
}

/* what became of the surfaces, to the display service: in order, and by one thread at a time */
static void
tell(thread_call_param_t a __unused, thread_call_param_t b __unused)
{
	struct disp_flip_say said;

	lck_mtx_lock(&disp_lock);
	if (!telling) {
		telling = true;
		while (disp_flip_take(&flip, &said)) {
			lck_mtx_unlock(&disp_lock);
			scan_client->told(said.cookie, said.what);
			lck_mtx_lock(&disp_lock);
		}
		telling = false;
	}
	lck_mtx_unlock(&disp_lock);
}

/* held: disp_lock. No surface is shown as it is from now on */
static void
scan_give_up(const char *why)
{
	if (!flip.off) {
		disp_flip_give_up(&flip);
	}
	say("disp: %s: surfaces are copied from now on: %s\n", ctl->name, why);
}

/* held: disp_lock. A frame is due at this look: the next surface into it if one was ready, then sent */
static void
start_frame(bool ready, bool drawn, bool forced, uint64_t now)
{
	bool next = false;

	if (ready && forced) {
		/* the frame before was never reported done: it may still be read, and nothing would say when it is not */
		scan_give_up("the controller did not report a frame done");
	} else if (ready && ctl->show(ctl_ctx, flip.next.phys, flip.next.rowbytes) != 0) {
		scan_give_up("the controller did not take the surface");
	} else {
		next = ready;
	}
	disp_flip_started(&flip, next, drawn, now);
	ctl->frame_start(ctl_ctx);
}

/* held: disp_lock. The panel's rate, when nothing has moved for a while or something does again */
static void
look_idle(uint64_t now)
{
	uint32_t hz;

	if (rate_call == NULL || pacing.asleep || !pacing.on_demand || (pacing.source == DISP_VSYNC_HUNT && !idle.low)) {
		return;
	}
	hz = disp_idle_look(&idle, pacing.dirty || flip.next.cookie != 0, pacing.busy, now);
	if (hz != 0) {
		pacing.paused = true;           /* the link is the panel's commands' for the moment */
		rate_hz = hz;
		thread_call_enter(rate_call);
	}
}

/* one look at the controller, and the next one asked for */
static void
pace(thread_call_param_t a __unused, thread_call_param_t b __unused)
{
	uint64_t now, deadline, refreshes, forced, next;
	void (*fn)(void *arg) = NULL;
	uint32_t events, says;
	void *arg;

	lck_mtx_lock(&disp_lock);
	now = now_ns();
	refreshes = pacing.vsyncs;
	forced = pacing.forced;
	says = flip.says_n;
	events = ctl->events != NULL ? ctl->events(ctl_ctx) : 0;
	disp_flip_look(&flip, (events & DISP_EV_FRAME_START) != 0, !pacing.busy || ((kept_events | events) & DISP_EV_FRAME_DONE) != 0,
	    now, pacing.period_ns);
	kept_events |= events;
	if (now >= due_ns || (events & DISP_EV_TE) != 0) {
		bool drawn = flip.next.cookie != 0 && scan_client->drawn(flip.next.cookie);
		bool ready = disp_flip_ready(&flip, drawn);

		look_idle(now);
		pacing.offered = ready;
		if (disp_pacing_tick(&pacing, kept_events, ctl->frames(ctl_ctx), now)) {
			start_frame(ready, drawn, pacing.forced != forced, now);
		}
		pacing.offered = false;
		kept_events = 0;
		if (pacing.vsyncs != refreshes) {
			fn = refresh_fn;
			if (disp_flip_refresh(&flip)) {
				say("disp: %s: surfaces are copied from now on: the controller did not report that the next frame began\n", ctl->name);
			}
		}
		report(now);
		due_ns = disp_pacing_next_ns(&pacing, now);
	}
	next = due_ns;
	if (disp_flip_proving(&flip) && now + PROOF_LOOK_NS < next) {
		next = now + PROOF_LOOK_NS;
	}
	nanoseconds_to_absolutetime(next, &deadline);
	if (flip.says_n != says) {
		flip_moved();
	}
	arg = refresh_arg;
	lck_mtx_unlock(&disp_lock);
	thread_call_enter_delayed(pace_call, deadline);
	if (fn != NULL) {
		fn(arg);
	}
}

/* held: disp_lock. The pacer looks again now, not when it had meant to */
static void
pace_now(void)
{
	if (paced) {
		due_ns = 0;
		thread_call_enter(pace_call);
	}
}

/* the panel told another rate, because nothing moves or because something does again. Its commands wait: no lock is held */
static void
set_rate(thread_call_param_t a __unused, thread_call_param_t b __unused)
{
	const struct hakios_disp_panel_ops *p = panel;
	uint32_t hz = rate_hz;
	int err = p != NULL && p->set_hz != NULL ? p->set_hz(panel_ctx, hz) : ENODEV;

	lck_mtx_lock(&disp_lock);
	disp_idle_told(&idle, hz, err == 0, now_ns());
	if (err == 0) {
		disp_pacing_set_hz(&pacing, hz);
	} else {
		say("disp: the panel did not go to %u Hz (%d): its rate is left alone from now on\n", hz, err);
	}
	pacing.paused = false;
	pace_now();
	lck_mtx_unlock(&disp_lock);
}

/* held: disp_lock. The controller has registered and its frames are started here */
static void
idle_start(uint32_t hz)
{
	uint32_t ms = IDLE_MS;

	PE_parse_boot_argn("disp_idle_hz", &idle.idle_hz, sizeof(idle.idle_hz));
	PE_parse_boot_argn("disp_idle_ms", &ms, sizeof(ms));
	if (disp_period_ns(idle.idle_hz) == 0) {
		idle.idle_hz = 0;
	}
	idle.after_ns = (uint64_t)ms * NSEC_PER_MSEC;
	disp_idle_full(&idle, hz, now_ns());
	if (idle.idle_hz != 0) {
		rate_call = thread_call_allocate(set_rate, NULL);
	}
}

int
hakios_disp_register(const struct hakios_disp_ops *ops, void *ctx, uint32_t hz, uint32_t flags)
{
	if (ops == NULL || ops->name == NULL || ops->frames == NULL || ops->show == NULL ||
	    (ops->frame_start == NULL && ops->latched == NULL)) {
		return EINVAL;
	}
	lck_mtx_lock(&disp_lock);
	if (ctl != NULL) {
		lck_mtx_unlock(&disp_lock);
		say("disp: %s is the display controller: %s is not taken\n", ctl->name, ops->name);
		return EBUSY;
	}
	if (ops->frame_start != NULL) {
		pace_call = thread_call_allocate(pace, NULL);
		if (pace_call == NULL) {
			lck_mtx_unlock(&disp_lock);
			say("disp: %s: no thread call to start its frames with: not taken\n", ops->name);
			return ENOMEM;
		}
		disp_pacing_init(&pacing, asked_hz != 0 ? asked_hz : hz);
		if (flags & HAKIOS_DISP_PLAIN) {
			disp_pacing_plain(&pacing);
		}
		reported_ns = now_ns();
		idle_start(asked_hz != 0 ? asked_hz : hz);
		paced = true;
	}
	if (asked_hz == 0) {
		asked_hz = hz;
	}
	ctl_ctx = ctx;
	ctl = ops;
	lck_mtx_unlock(&disp_lock);
	if (paced) {
		say("disp: %s: its frames are started here, one a refresh, at %u Hz until the panel's pulse is measured%s\n", ops->name,
		    (uint32_t)((NSEC_PER_SEC + pacing.period_ns / 2) / pacing.period_ns),
		    (flags & HAKIOS_DISP_PLAIN) ? " (asked not to look for it: a timer alone)" : "");
		/* the first look, like every other, from the thread call: a driver registers from its startup function */
		thread_call_enter(pace_call);
	} else {
		say("disp: %s: it sends its frames by itself\n", ops->name);
	}
	return 0;
}

int
hakios_disp_panel_register(const struct hakios_disp_panel_ops *ops, void *ctx)
{
	int err = 0;

	if (ops == NULL || ops->name == NULL) {
		return EINVAL;
	}
	lck_mtx_lock(&disp_lock);
	if (panel != NULL) {
		err = EBUSY;
	} else {
		panel_ctx = ctx;
		panel = ops;
	}
	lck_mtx_unlock(&disp_lock);
	return err;
}

void
hakios_disp_panel_coming(void)
{
	lck_mtx_lock(&disp_lock);
	panel_coming = true;
	lck_mtx_unlock(&disp_lock);
}

void
hakios_disp_panel_settled(void)
{
	lck_mtx_lock(&disp_lock);
	panel_coming = false;
	lck_mtx_unlock(&disp_lock);
}

bool
hakios_disp_wait_settled(uint32_t ms)
{
	uint64_t until = now_ns() + (uint64_t)ms * NSEC_PER_MSEC;
	bool settled;

	for (;;) {
		lck_mtx_lock(&disp_lock);
		settled = !panel_coming && !(paced && pacing.source == DISP_VSYNC_HUNT);
		lck_mtx_unlock(&disp_lock);
		if (settled || now_ns() >= until) {
			return settled;
		}
		delay_for_interval(SETTLE_LOOK_MS, NSEC_PER_MSEC);
	}
}

int
hakios_disp_on_refresh(void (*fn)(void *arg), void *arg)
{
	int err = 0;

	lck_mtx_lock(&disp_lock);
	if (!paced) {
		err = ctl == NULL ? ENODEV : ENOTSUP;
	} else {
		refresh_arg = arg;
		refresh_fn = fn;
	}
	lck_mtx_unlock(&disp_lock);
	return err;
}

void
hakios_disp_mode_changed(uint32_t hz)
{
	if (disp_period_ns(hz) == 0) {
		return;
	}
	lck_mtx_lock(&disp_lock);
	asked_hz = hz;
	if (paced) {
		disp_idle_full(&idle, hz, now_ns());
		disp_pacing_set_hz(&pacing, hz);
		pace_now();
	}
	lck_mtx_unlock(&disp_lock);
}

const char *
hakios_disp_name(void)
{
	return ctl != NULL ? ctl->name : NULL;
}

int
hakios_disp_present(uint64_t phys, uint32_t rowbytes)
{
	int err = 0;

	lck_mtx_lock(&disp_lock);
	if (ctl == NULL) {
		err = ENODEV;
	} else if (phys != 0 && ctl->show(ctl_ctx, phys, rowbytes) != 0) {
		err = EIO;
	} else if (paced) {
		disp_pacing_present(&pacing);
		if (phys != 0) {
			disp_flip_leave(&flip);
			flip_moved();
		}
		if (idle.low) {
			pace_now();             /* back to the full rate at once, not at the next slow refresh */
		}
	}
	lck_mtx_unlock(&disp_lock);
	return err;
}

uint32_t
hakios_disp_scan_mode(void)
{
	uint32_t mode;

	lck_mtx_lock(&disp_lock);
	if (!scan_asked_done && ctl != NULL) {
		PE_parse_boot_argn("disp_scanout", &scan_mode, sizeof(scan_mode));
		if (scan_mode > HAKIOS_DISP_SCAN_ON) {
			scan_mode = HAKIOS_DISP_SCAN_OFF;
		}
		if (scan_mode != HAKIOS_DISP_SCAN_OFF && (!paced || ctl->scannable == NULL)) {
			say("disp: disp_scanout=%u: %s is not given surfaces: they are copied\n", scan_mode, ctl->name);
			scan_mode = HAKIOS_DISP_SCAN_OFF;
		}
		scan_asked_done = true;
	}
	mode = scan_mode;
	lck_mtx_unlock(&disp_lock);
	return mode;
}

int
hakios_disp_scan_client(const struct hakios_disp_scan_ops *ops)
{
	int err = 0;

	if (ops == NULL || ops->drawn == NULL || ops->told == NULL) {
		return EINVAL;
	}
	if (hakios_disp_scan_mode() == HAKIOS_DISP_SCAN_OFF) {
		return ENOTSUP;
	}
	lck_mtx_lock(&disp_lock);
	if (scan_client != NULL) {
		err = EBUSY;
	} else if ((tell_call = thread_call_allocate(tell, NULL)) == NULL) {
		err = ENOMEM;
	} else {
		scan_client = ops;
	}
	lck_mtx_unlock(&disp_lock);
	return err;
}

int
hakios_disp_scan(uint64_t phys, uint32_t rowbytes, uint64_t cookie)
{
	const struct disp_flip_frame frame = { phys, cookie, rowbytes };
	const char *why;
	int err = 0;

	lck_mtx_lock(&disp_lock);
	if (scan_client == NULL || flip.off) {
		lck_mtx_unlock(&disp_lock);
		return ENOTSUP;
	}
	if (pacing.asleep) {
		lck_mtx_unlock(&disp_lock);
		return EAGAIN;
	}
	why = ctl->scannable(ctl_ctx, phys, rowbytes);
	if (why != NULL || scan_mode == HAKIOS_DISP_SCAN_DRY) {
		err = ENOTSUP;
	} else {
		int took = disp_flip_queue(&flip, &frame);

		err = took == DISP_FLIP_OK ? 0 : took == DISP_FLIP_FULL ? EBUSY : took == DISP_FLIP_BAD ? EINVAL : ENOTSUP;
	}
	if (err == 0) {
		pacing.on_demand = !pacing.plain;
		if (idle.low) {
			pace_now();
		}
	}
	if (!scan_said && err != EBUSY) {
		scan_said = true;
		say("disp: %s: the first surface offered, %llx, rows of %u: %s%s (said once)\n", ctl->name, phys, rowbytes,
		    why != NULL ? "copied: " : err == 0 ? "shown as it is" : "could be shown as it is, and is copied (disp_scanout=1)",
		    why != NULL ? why : "");
	}
	lck_mtx_unlock(&disp_lock);
	return err;
}

bool
hakios_disp_scan_settle(uint32_t ms)
{
	uint64_t deadline;
	bool settled;

	nanoseconds_to_absolutetime(now_ns() + (uint64_t)ms * NSEC_PER_MSEC, &deadline);
	lck_mtx_lock(&disp_lock);
	while (!(settled = disp_flip_settled(&flip) || pacing.asleep)) {
		if (lck_mtx_sleep_deadline(&disp_lock, LCK_SLEEP_DEFAULT, &flip, THREAD_UNINT, deadline) == THREAD_TIMED_OUT) {
			settled = disp_flip_settled(&flip) || pacing.asleep;
			break;
		}
	}
	lck_mtx_unlock(&disp_lock);
	return settled;
}

int
hakios_disp_latched(void)
{
	int latched = 0;

	lck_mtx_lock(&disp_lock);
	if (ctl != NULL) {
		/* started here: latched once the frame presented has been started (it is then on its way) */
		latched = paced ? !pacing.dirty && flip.next.cookie == 0 : ctl->latched(ctl_ctx) != 0;
	}
	lck_mtx_unlock(&disp_lock);
	return latched;
}

uint32_t
hakios_disp_refreshes(void)
{
	uint32_t refreshes = 0;

	lck_mtx_lock(&disp_lock);
	if (ctl != NULL) {
		refreshes = paced ? (uint32_t)pacing.vsyncs : ctl->frames(ctl_ctx);
	}
	lck_mtx_unlock(&disp_lock);
	return refreshes;
}

uint32_t
hakios_disp_hz(void)
{
	uint32_t hz;

	lck_mtx_lock(&disp_lock);
	/* (the rate with something moving: not the one it rests at) */
	hz = (paced && pacing.rate.hz != 0 && !idle.low) ? pacing.rate.hz : asked_hz;
	lck_mtx_unlock(&disp_lock);
	return hz;
}

/* the pacer told the display is off or on */
static void
pace_power(bool on)
{
	lck_mtx_lock(&disp_lock);
	if (paced) {
		disp_pacing_power(&pacing, on);
		if (on) {
			pace_now();
		} else {
			flip_moved();
		}
	}
	lck_mtx_unlock(&disp_lock);
}

/*
 * Off: no frame is started from now on, then the panel is put to sleep. On: the panel is woken, then frames are started
 * again (the first whoever presents: the panel may have lost its picture). A panel that refuses to sleep stays lit and
 * goes on being sent frames.
 */
int
hakios_disp_power(bool on)
{
	const struct hakios_disp_panel_ops *p = panel;
	int err;

	if (p == NULL || p->power == NULL) {
		return ENODEV;
	}
	if (!on) {
		pace_power(false);
	}
	err = p->power(panel_ctx, on);
	if (on ? err == 0 : err != 0) {
		pace_power(true);
	}
	return err;
}

int
hakios_disp_set_hz(uint32_t hz)
{
	const struct hakios_disp_panel_ops *p = panel;
	int err;

	if (p == NULL || p->set_hz == NULL) {
		return ENODEV;
	}
	if (disp_period_ns(hz) == 0) {
		return EINVAL;
	}
	err = p->set_hz(panel_ctx, hz);
	if (err == 0) {
		hakios_disp_mode_changed(hz);
	}
	return err;
}
