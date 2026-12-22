/* SPDX-License-Identifier: MIT-0 */
/*
 * The display core's kernel side (hakios.disp_core.h says what it is for): the one controller and the one panel that
 * registered, the calls of the display service passed on to them, and, for a controller whose frames software starts,
 * the thread call that looks at it and starts them when hakios.disp_pacing.h says so. Nothing here knows a SoC: no
 * register, no address. Every five seconds in which frames were started, one line says how many and on what clock.
 *
 * Nothing in this file has run on a phone. The pacing is held by tools/disp-pacing-test.sh on a computer.
 */

#include <stdint.h>
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/thread_call.h>
#include <mach/mach_time.h>
#include <sys/errno.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.disp_core.h"
#include "hakios.disp_pacing.h"

#define REPORT_NS       (5ull * NSEC_PER_SEC)
#define SETTLE_LOOK_MS  5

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
	reported_ns = now;
	reported_starts = pacing.starts;
}

/* one look at the controller, and the next one asked for */
static void
pace(thread_call_param_t a __unused, thread_call_param_t b __unused)
{
	uint64_t now, deadline, refreshes;
	void (*fn)(void *arg) = NULL;
	void *arg;

	lck_mtx_lock(&disp_lock);
	now = now_ns();
	refreshes = pacing.vsyncs;
	if (disp_pacing_tick(&pacing, ctl->events != NULL ? ctl->events(ctl_ctx) : 0, ctl->frames(ctl_ctx), now)) {
		ctl->frame_start(ctl_ctx);
	}
	report(now);
	nanoseconds_to_absolutetime(disp_pacing_next_ns(&pacing, now), &deadline);
	if (pacing.vsyncs != refreshes) {
		fn = refresh_fn;
	}
	arg = refresh_arg;
	lck_mtx_unlock(&disp_lock);
	thread_call_enter_delayed(pace_call, deadline);
	if (fn != NULL) {
		fn(arg);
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

/* held: disp_lock. The pacer looks again now, not when it had meant to */
static void
pace_now(void)
{
	if (paced) {
		thread_call_enter(pace_call);
	}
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
	}
	lck_mtx_unlock(&disp_lock);
	return err;
}

int
hakios_disp_latched(void)
{
	int latched = 0;

	lck_mtx_lock(&disp_lock);
	if (ctl != NULL) {
		/* started here: latched once the frame presented has been started (it is then on its way) */
		latched = paced ? !pacing.dirty : ctl->latched(ctl_ctx) != 0;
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
	hz = (paced && pacing.rate.hz != 0) ? pacing.rate.hz : asked_hz;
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
