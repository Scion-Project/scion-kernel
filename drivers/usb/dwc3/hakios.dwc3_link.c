/* SPDX-License-Identifier: MIT-0 */
/*
 * The link's life after it has come up once: the cable out and in, a host that gets no answer, a restart.
 *
 * The cable. Nothing in the controller reports the cable going: the PHY's VBUS is forced valid (the VBUS pad is not
 * wired to it, dt is_not_vbus_pad: hakios.exynos_usb.c step i), so there is no disconnect event. On Android the MUIC
 * and charger interrupts make dwc3/otg.c stop the controller and bring it up again from dwc3_core_init on every attach.
 * Without a restart, a link after a replug takes the host's resets but never delivers a SETUP, and the host retries
 * indefinitely. So the link follows Android's two signals and also watches its own state:
 *   - VBUS: hakios.max77705.c reads it (the MUIC's BC_STATUS) four times a second and tells this file
 *     (hakios_usb_gadget_vbus). When it goes: every transfer ended, the pull-up off, the PHY down, the log kept in the
 *     ring (1 MB). When it comes back: the PHY's sequence again, the core reset and set up, the pull-up on (link_restart),
 *     and the log from where the host left it.
 *   - the link's own state: a host's reset without a SETUP after it, four in a row (or twelve resets without a
 *     configuration), means what a replug nobody saw would mean: the same restart, at most every 2 s, doubling to 30 s,
 *     until the host configures it. A USB controller reset on the host's side comes in by this door or by a plain reset.
 *     VBUS there and neither a SOF nor a reset for 5 s, configured or not: the switch closed again and the restart, five
 *     times at most until the next change or configuration, for a host that has stopped trying (macOS gives a port up after
 *     eight failures in some 10 s) and only sees a new pull-up. A wall charger has VBUS too and never talks, and a host
 *     that suspends the port stops its SOFs: both get those five and no more.
 * The restart never waits on VBUS alone: a reading that stops coming puts a stopped link back up after 3 s.
 */
#include <mach/mach_time.h>
#include <kern/clock.h>
#include <libkern/libkern.h>
#include <os/atomic_private.h>
#include <pexpert/pexpert.h>
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>

#include "hakios.dwc3_internal.h"
#include "hakios.usb_function.h"

#define VBUS_UNKNOWN            (-1)
#define VBUS_SILENT_SECONDS     3       /* a stopped link goes back up when VBUS has not been heard of for this long */
#define STORM_NO_SETUP          4       /* resets with no SETUP after them */
#define STORM_NO_CONFIG         12      /* resets with no SET_CONFIGURATION after them */
#define RESTART_WAIT_FIRST      2       /* seconds between restarts, doubling ... */
#define RESTART_WAIT_MOST       30      /* ... up to this; back to the first once the host has configured the link */
#define QUIET_SECONDS           5       /* VBUS there and no SOF or reset from a host for this long ... */
#define QUIET_RESTARTS          5       /* ... restarts for that, then none until the next change (a wall charger never talks) */
static int vbus_report = VBUS_UNKNOWN, vbus_seen = VBUS_UNKNOWN;
static uint64_t vbus_heard_at;          /* mach_absolute_time of the last report */
static bool watch_storms = true;        /* the console's usb watch */
static bool want_restart;               /* the console's usb restart */
static uint32_t want_drop_ms;           /* the console's usb drop */
static uint32_t quiet_restarts;
static uint32_t last_sof;               /* DSTS's frame number when last looked at */
static uint32_t restart_wait = RESTART_WAIT_FIRST;
static uint64_t restart_after;          /* mach_absolute_time before which no storm restarts the link */

void
dwc3_set_state(const char *s)
{
	strlcpy(dwc3.state, s, sizeof(dwc3.state));
}

/* what the link is doing, for the log; said before a restart too, so that a bad one leaves a trace */
void
dwc3_link_say(int (*out)(const char *, ...), const char *when)
{
	char st[120] = "";

	if (dwc3.glue->phy_state != NULL) {
		dwc3.glue->phy_state(st, sizeof(st));
	}
	out("usb: link %s: %s (%s); DCTL %08x DCFG %08x DSTS %08x DALEPENA %08x events %08x; ep0 state %d, OUT active %d (TRB %08x %08x), "
	    "IN active %d (TRB %08x %08x); bulk IN active %d OUT active %d, config %u; %llu resets, %llu requests, %u/%u resets since a "
	    "SETUP/a configuration; VBUS %d, stopped %d, %llu restarts\n", when, dwc3.state, st, rd(DCTL), rd(DCFG), rd(DSTS), rd(DALEPENA),
	    rd(GEVNTCOUNT), dwc3.ep0_state, dwc3.pep[0].active, dwc3_trb_of(0)->size, dwc3_trb_of(0)->ctrl, dwc3.pep[1].active,
	    dwc3_trb_of(1)->size, dwc3_trb_of(1)->ctrl, dwc3.pep[PEP_IN].active, dwc3.pep[PEP_OUT].active, usb_fn.acm.config,
	    dwc3.n_resets, dwc3.n_setups, dwc3.resets_no_setup, dwc3.resets_no_config, vbus_seen, dwc3.link_stopped, dwc3.n_restarts);
}

void
dwc3_link_configured(void)
{
	dwc3.resets_no_config = 0;
	quiet_restarts = 0;
	restart_wait = RESTART_WAIT_FIRST;
}

/* Asked on the console: tick() does it, after this event. */
void
dwc3_link_ask_restart(void)
{
	want_restart = true;
}

void
dwc3_link_ask_drop(uint32_t ms)
{
	want_drop_ms = ms;
}

void
dwc3_link_check(bool on)
{
	watch_storms = on;
}

static int
say_nothing(__unused const char *format, ...)
{
	return 0;
}

/* Take the link down: controller stopped, transfers ended, a picture being sent dropped. */
static void
link_down(void)
{
	int phase = usb_shot_phase();

	for (int p = 0; p < dwc3.npeps; p++) {
		if (p != 4) {
			dwc3_end_xfer(p);
		}
	}
	(void)dwc3_stop();
	usb_shot_drop(phase);
	dwc3.connected = false;
	usbacm_reset(&usb_fn.acm);
	memset(&usb_fn.cline, 0, sizeof(usb_fn.cline));
}

/*
 * The link up again as from the start of the run (the steps' 2, 3 and 4), in the memory it already has: what Android does
 * on every attach (dwc3/otg.c dwc3_otg_start_gadget: dwc3_phy_setup, dwc3_core_init, the pull-up). false: it stays down, for
 * the next try.
 */
static bool
link_restart(const char *why)
{
	uint64_t ns;
	bool ok = false;
	int e;

	dwc3.n_restarts++;
	dwc3_link_say(say, why);
	say("usb: restarting the link (%llu; %s)\n", dwc3.n_restarts, why);
	link_down();
	if ((e = dwc3.glue->phy_on(say_nothing, dwc3.glue_flags)) != 0) {
		say("usb: the PHY did not come back (%d)\n", e);
		goto out;
	}
	for (uint32_t i = 0; i < EVT_SIZE + 0x1000u; i += 4) {
		*(volatile uint32_t *)(dwc3.dma + i) = 0;    /* the event buffer and the TRBs */
	}
	memset(dwc3.pep, 0, sizeof(dwc3.pep));
	if ((e = dwc3_core_init()) != 0) {
		say("usb: the core did not come back (%d)\n", e);
		goto out;
	}
	if (dwc3_run() != 0) {
		goto out;
	}
	ok = true;
out:
	dwc3.link_stopped = false;
	dwc3.resets_no_setup = ok ? 0 : STORM_NO_SETUP;      /* a failed one is tried again by the check for storms */
	dwc3.resets_no_config = 0;
	dwc3.say_resets = 16;
	dwc3.say_setups = 16;
	dwc3.last_phy_say = 0;
	dwc3_set_state(ok ? "waiting" : "stuck");
	nanoseconds_to_absolutetime((uint64_t)restart_wait * NSEC_PER_SEC, &ns);
	restart_after = mach_absolute_time() + ns;
	usb_acm_hold_log();
	dwc3.last_heard = mach_absolute_time();
	restart_wait = restart_wait * 2 > RESTART_WAIT_MOST ? RESTART_WAIT_MOST : restart_wait * 2;
	return ok;
}

/* from hakios.max77705.c, every read of VBUS (a low only when it has stayed low): the poll does what follows from it */
void
hakios_usb_gadget_vbus(bool present)
{
	os_atomic_store(&vbus_heard_at, mach_absolute_time(), relaxed);
	os_atomic_store(&vbus_report, present ? 1 : 0, release);
}

/* a host configured the link: a computer on the cable, whatever the MUIC says (the charger guard, max77705_chg=) */
bool
hakios_usb_gadget_host(void)
{
	return strcmp(dwc3.state, "configured") == 0;
}

/* From the cable and the link's state, decide whether to stop or restart the link. Runs in the poll. */
void
dwc3_link_watch(void)
{
	int vbus = os_atomic_load(&vbus_report, acquire);
	uint64_t now = mach_absolute_time(), ns;
	uint32_t sof = dwc3.link_stopped ? last_sof : (rd(DSTS) >> 3) & 0x3fffu;     /* [16:3], SOFFN */

	if (vbus != VBUS_UNKNOWN && vbus != vbus_seen) {
		int was = vbus_seen;

		vbus_seen = vbus;
		if (vbus == 0 && was == 1) {
			say("usb: VBUS gone: the cable is out; the link down until it is back, the log kept\n");
			dwc3_link_say(say, "at the unplug");
			link_down();
			if (dwc3.glue->phy_off != NULL) {
				dwc3.glue->phy_off();
			}
			dwc3.link_stopped = true;
			dwc3_set_state("unplugged");
			return;
		}
		if (vbus == 1 && was == 0) {
			say("usb: VBUS back: a cable in\n");
			quiet_restarts = 0;
			if (dwc3.link_stopped || usb_fn.acm.config == 0) {
				restart_wait = RESTART_WAIT_FIRST;
				(void)link_restart("VBUS back");
				return;
			}
		}
	}
	if (want_restart) {
		want_restart = false;
		(void)link_restart("asked on the console");
		return;
	}
	if (want_drop_ms != 0) {
		uint32_t ms = want_drop_ms;

		want_drop_ms = 0;
		say("usb: the pull-up off for %u ms\n", ms);
		wr(DCTL, rd(DCTL) & ~DCTL_RUN_STOP);
		IOSleep(ms);
		wr(DCTL, rd(DCTL) | DCTL_RUN_STOP);
		say("usb: the pull-up on again\n");
		return;
	}
	if (dwc3.link_stopped) {
		absolutetime_to_nanoseconds(now - os_atomic_load(&vbus_heard_at, relaxed), &ns);
		if (ns > (uint64_t)VBUS_SILENT_SECONDS * NSEC_PER_SEC) {
			(void)link_restart("nothing heard of VBUS");
		}
		return;
	}
	if (watch_storms && (dwc3.resets_no_setup >= STORM_NO_SETUP || dwc3.resets_no_config >= STORM_NO_CONFIG) && now >= restart_after) {
		(void)link_restart(dwc3.resets_no_setup >= STORM_NO_SETUP ? "bus resets, no SETUP" : "bus resets, no configuration");
		return;
	}
	if (sof != last_sof || dwc3.last_heard == 0) {
		last_sof = sof;
		dwc3.last_heard = now;
	}
	if (watch_storms && vbus_seen == 1 && quiet_restarts < QUIET_RESTARTS && now >= restart_after) {
		absolutetime_to_nanoseconds(now - dwc3.last_heard, &ns);
		if (ns > (uint64_t)QUIET_SECONDS * NSEC_PER_SEC) {
			quiet_restarts++;
			if (dwc3.glue->cable_close != NULL) {
				dwc3.glue->cable_close();
			}
			(void)link_restart("VBUS there, no host talking");
		}
	}
}
