/* SPDX-License-Identifier: MIT-0 */
/*
 * A USB device ("gadget") link for phones with a DesignWare DWC3: the kernel's log streamed to a host over a CDC-ACM
 * serial port (Linux /dev/ttyACM0, macOS /dev/cu.usbmodem*, Windows COMn), and a small line console back. For a run that
 * has no serial port and gave back only what fits in pstore (32 KB on the Galaxy S9, read in TWRP), this is the whole
 * log, as it is written, for as long as the run lasts, and the panic text at the end.
 * Device-neutral, in three parts:
 *   drivers/usb/dwc3      the DWC3 in device mode. Here: the steps, the poll, the way back to the loader;
 *                         hakios.dwc3_core.c the controller's reset and set-up; hakios.dwc3_ep.c the endpoints' commands;
 *                         hakios.dwc3_ep0.c control transfers; hakios.dwc3_event.c the event buffer; hakios.dwc3_link.c
 *                         the cable and the restarts
 *   drivers/usb/function  the CDC-ACM port, the log on it and the console behind it (hakios.usb_function.h); its
 *                         descriptors and requests are plain C, checked on the build machine (tools/usb-acm-test.sh)
 *   a glue                what the SoC has to do first (clocks, power, the PHY) and has a say in (hakios.dwc3_tune.h):
 *                         hakios.usb_glue.h; the Exynos 9810's (drivers/usb/exynos, the Galaxy S9) or the Tensor G5's
 *                         (drivers/usb/lga, the Pixel 10)
 * Polled from a thread call, no interrupt; one control transfer at a time, one TRB per transfer.
 * Nothing else in the tree provides USB device mode. The POCO loader's fastboot uses Qualcomm's UEFI USB protocol
 * (xnuloader/loader.c, usb_start()); the S9's Silicium UEFI has no USB driver in its firmware volume, and nothing of
 * that survives the hand-over into the kernel. This code is not a port of it.
 *
 * The steps (usb_gadget=N does the first N; each says what it is about to do before it does it):
 *   1  look: the glue reads the SoC's side (PMU isolation, clocks, the PHY's registers, the supplies through ACPM) and,
 *      when the controller has a clock, the DWC3's: its ID (GSNPSID), GCTL, DCTL (RUN_STOP: did S-Boot leave it running?),
 *      DSTS, the event buffer it was given. Reads only.
 *   2  PHY: a controller left running is stopped first (DCTL RUN_STOP clear, DEVCTRLHLT awaited, its events masked; a
 *      glue whose port may be off switches it on before that), then the glue's PHY sequence (hakios.exynos_usb.c's head,
 *      every write read back; hakios.lga_usb_seq.h).
 *   3  core: a device soft reset (DCTL CSFTRST, as dwc3_soft_reset()), whatever the boot left (hakios.dwc3_core.c says why); then the
 *      USB 2.0 PHY interface, GCTL in device mode, bus bursts, the event buffer in this kernel's memory, DCFG high speed,
 *      the device events, endpoint 0 (DEPSTARTCFG, a transfer resource each, DEPCFG) and the first SETUP TRB. The pull-up
 *      stays off: the host sees nothing.
 *   4  enumerate: DCTL RUN_STOP: the host sees a device and asks; endpoint 0 answers (USB 2.0 chapter 9 and CDC's
 *      requests), each request said in the log (the first 64, then every hundredth); SET_CONFIGURATION sets up the bulk
 *      endpoints, nothing is sent on them. The PHY's line state is said every 10 s until a host is seen.
 *   5  ACM: the kernel's log from its first line (the part the kernel keeps of it, then everything new) goes out on
 *      bulk IN, and lines typed on the host come in on bulk OUT to the line console (hakios.usb_console.c).
 *
 * Boot-args:
 *   usb_gadget=<1-5>      the steps (0, or none: nothing) on the Exynos 9810; the Tensor G5's are lga_usb= (hakios.lga_usb.c)
 *   usb_gadget_soc=<name> the glue (exynos9810, the only one; the default)
 *   usb_gadget_clk=1      the glue may open a clock the boot left shut (Android's mux, divider and gate)
 *   usb_gadget_ldo=1      the glue puts the PHY's supplies into Android's USB mode (S9: S2MPS18 LDO9-14 mode 3, read back)
 *   usb_gadget_fs=1       full speed (12 Mbit/s) instead of high speed
 *   usb_gadget_susphy=1   let the link suspend the 2.0 PHY when idle (GUSB2PHYCFG SUSPHY, as Linux does; off by default)
 *   usb_gadget_poll=<ms>  the poll period while a host is attached (1-50; 2)
 *   usb_gadget_drain=<ms> on the way back to the loader, how long to keep sending the rest of the log (0-5000; 1000)
 *   usb_gadget_crlf=0     send the log's line ends as they are (LF) rather than CR LF
 */
#include <mach/mach_time.h>
#include <kern/clock.h>
#include <kern/startup.h>
#include <kern/thread_call.h>
#include <os/atomic_private.h>
#include <pexpert/pexpert.h>
#include <sys/param.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>

#include "hakios.dwc3_internal.h"
#include "hakios.usb_function.h"
#include "hakios.usb_peers.h"

SYSCTL_DECL(_kern_hakios);

struct dwc3_link dwc3 = {
	.say_resets = 16,
	.say_setups = 64,
	.state = "off",
	.npeps = NPEPS_PLAIN,
};

static uint32_t poll_ms = 2, drain_ms = 1000;
static thread_call_t call;
static int stage;                       /* how far the bring-up got: 0 none ... 5 */
static bool started;
static uint32_t busy;                   /* the poll, or the way back to the loader, has the controller */

SYSCTL_NODE(_kern_hakios, OID_AUTO, usb, CTLFLAG_RW | CTLFLAG_LOCKED, 0, "the USB gadget link (drivers/usb/dwc3, usb_gadget=N)");
SYSCTL_STRING(_kern_hakios_usb, OID_AUTO, state, CTLFLAG_RD | CTLFLAG_LOCKED, dwc3.state, 0, "off, phy, core, waiting, default, address, configured");
SYSCTL_QUAD(_kern_hakios_usb, OID_AUTO, bytes_in, CTLFLAG_RD | CTLFLAG_LOCKED, &usb_fn.n_in, "log bytes the host has taken");
SYSCTL_QUAD(_kern_hakios_usb, OID_AUTO, bytes_out, CTLFLAG_RD | CTLFLAG_LOCKED, &usb_fn.n_out, "bytes the host has sent");
SYSCTL_QUAD(_kern_hakios_usb, OID_AUTO, resets, CTLFLAG_RD | CTLFLAG_LOCKED, &dwc3.n_resets, "bus resets");
SYSCTL_UINT(_kern_hakios_usb, OID_AUTO, dropped, CTLFLAG_RD | CTLFLAG_LOCKED, &usb_fn.ring_dropped, 0, "log bytes dropped: the host did not read fast enough");
SYSCTL_QUAD(_kern_hakios_usb, OID_AUTO, restarts, CTLFLAG_RD | CTLFLAG_LOCKED, &dwc3.n_restarts, "the link restarted: a replug, or a host that got no answer");
/* writable so a diagnosis can arm more setup lines than the boot's share, or a link restart's 16, without a reboot */
SYSCTL_UINT(_kern_hakios_usb, OID_AUTO, say_setups, CTLFLAG_RD | CTLFLAG_WR | CTLFLAG_LOCKED | CTLFLAG_ANYBODY | CTLFLAG_KERN,
    &dwc3.say_setups, 0, "setup packets still to be logged on the console");

static bool
bring_up(void)
{
	int e;

	say("usb: steps 1-%u (1 look, 2 PHY, 3 core, 4 enumerate, 5 log and console) on %s's glue\n", dwc3.steps, dwc3.glue->name);
	say("usb: 1: reading what the boot left\n");
	bool readable = dwc3.glue->look(say, dwc3.glue_flags);
	dwc3.regs = ml_io_map((vm_offset_t)dwc3.glue->dwc3_pa, dwc3.glue->dwc3_size);
	if (dwc3.regs == 0) {
		say("usb: could not map the DWC3 at %#llx; off\n", dwc3.glue->dwc3_pa);
		return false;
	}
	if (readable) {
		dwc3_say("as the boot left it");
	}
	stage = 1;
	if (dwc3.steps < 2) {
		return false;
	}

	if (dwc3.glue->power_on != NULL) {
		say("usb: 2: the port's power, clocks and resets (%s)\n", dwc3.glue->name);
		if ((e = dwc3.glue->power_on(say, dwc3.glue_flags)) != 0) {
			say("usb: 2: the port did not come up (%d); off\n", e);
			return false;
		}
		if (!readable) {
			dwc3_say("with the port on");
		}
		readable = true;
	}
	if (readable && (rd(DCTL) & DCTL_RUN_STOP)) {
		say("usb: 2: the controller was left running (DCTL %08x): stopping it first\n", rd(DCTL));
		say("usb: 2: %s\n", dwc3_stop() ? "halted" : "NOT halted after 100 ms; going on");
	}
	say("usb: 2: the PHY (%s)\n", dwc3.glue->name);
	if ((e = dwc3.glue->phy_on(say, dwc3.glue_flags)) != 0) {
		say("usb: 2: the PHY did not come up (%d); off\n", e);
		return false;
	}
	stage = 2;
	dwc3_set_state("phy");
	if (dwc3.steps < 3) {
		return false;
	}

	say("usb: 3: memory for the controller (32 KB, uncached)\n");
	if (dwc3_dma_alloc() != 0) {
		say("usb: 3: no memory for the controller; off\n");
		return false;
	}
	say("usb: 3: at %#llx; resetting the core and setting it up as a device (%s speed), pull-up off\n", dwc3.dma_pa,
	    dwc3.full_speed ? "full" : "high");
	if ((e = dwc3_core_init()) != 0) {
		say("usb: 3: failed (%d); off\n", e);
		return false;
	}
	stage = 3;
	dwc3_set_state("core");
	if (dwc3.steps < 4) {
		return false;
	}

	if (dwc3.steps >= 5) {
		if (!usb_acm_ring_alloc()) {
			say("usb: 5: no memory for the log's ring; going on without it (step 4)\n");
			dwc3.steps = 4;
		} else {
			say("usb: 5: the kernel's log goes out on bulk IN from its first line; lines from the host to the console\n");
			usb_acm_log_from_start();
		}
	}
	say("usb: 4: pull-up on (DCTL RUN_STOP): a host should see %04x:%04x \"%s\"\n", USBACM_VID, USBACM_PID, "HakiOS kernel log and console");
	if (dwc3_run() != 0) {
		return false;
	}
	stage = dwc3.steps >= 5 ? 5 : 4;
	dwc3_set_state("waiting");
	return true;
}

static void
tick(__unused thread_call_param_t p0, __unused thread_call_param_t p1)
{
	uint64_t deadline;

	if (!os_atomic_cmpxchg(&busy, 0, 1, acquire)) {
		goto again;
	}
	if (!started) {
		started = true;
		if (!bring_up()) {
			os_atomic_store(&busy, 0, release);
			return;
		}
	}
	if (stage >= 4) {
		dwc3_link_watch();
	}
	if (!dwc3.link_stopped) {
		dwc3_events();
		usb_acm_pump();
		usb_disk_pump();
		usb_msc_pump();
	}
	if (!dwc3.connected && !dwc3.link_stopped && dwc3.glue->phy_state != NULL) {
		uint64_t now = mach_absolute_time(), ns;

		absolutetime_to_nanoseconds(now - dwc3.last_phy_say, &ns);
		if (dwc3.last_phy_say == 0 || ns > 10 * NSEC_PER_SEC) {
			char st[120];

			dwc3.glue->phy_state(st, sizeof(st));
			say("usb: waiting for a host: %s; DSTS %08x\n", st, rd(DSTS));
			dwc3.last_phy_say = now;
		}
	}
	os_atomic_store(&busy, 0, release);
	usb_console_poll();
again:
	clock_interval_to_deadline(dwc3.connected ? poll_ms : 20, NSEC_PER_MSEC, &deadline);
	thread_call_enter_delayed(call, deadline);
}

/* the disk's thread, which cannot wait for the next tick for every question */
bool
dwc3_poll_now(void)
{
	if (stage < 5 || !os_atomic_cmpxchg(&busy, 0, 1, acquire)) {
		return false;
	}
	if (stage >= 5 && !dwc3.link_stopped) {
		usb_disk_pump();
		dwc3_events();
	}
	os_atomic_store(&busy, 0, release);
	return true;
}

/* hakios (#11): what the KDP debugger's thread needs while it owns the machine: the ACM's events and pump
 * now, without waiting for the next tick. During a session the debugger's XCall has the other processors
 * stopped and their ticks do not run there, so this is the link's only heartbeat. Bounded retries on busy:
 * a stopped core could have left it held mid-tick. */
bool
dwc3_acm_poll_now(void)
{
	bool got = false;

	if (stage < 5) {
		return false;
	}
	for (int i = 0; i < 1000; i++) {
		if (os_atomic_cmpxchg(&busy, 0, 1, acquire)) {
			got = true;
			break;
		}
		delay(100);            /* the poll is mid-way; hakios_usb_gadget_quiesce's own idiom */
	}
	if (!got) {
		return false;           /* somebody still has it: ask again later */
	}
	if (!dwc3.link_stopped) {
		dwc3_events();
		usb_acm_pump();
	}
	os_atomic_store(&busy, 0, release);
	return true;
}

/*
 * On the way back to the loader (loader_return(), the other processors already stopped, the panic text appended): what
 * is left of the log sent while the host takes it, for up to usb_gadget_drain ms; then the pull-up off, the events
 * masked, the PHY powered down. Nothing of this kernel's memory is used by the controller after it.
 */
void
hakios_usb_gadget_quiesce(void)
{
	if (stage < 3 || dwc3.regs == 0) {
		return;
	}
	for (int i = 0; i < 1000 && !os_atomic_cmpxchg(&busy, 0, 1, acquire); i++) {
		delay(100);     /* the poll is mid-way; after 100 ms it is taken to be gone with its processor */
	}
	usb_acm_release_log();
	if (stage >= 5 && usb_fn.acm.config != 0) {
		for (uint32_t ms = 0; ms < drain_ms; ms++) {
			dwc3_events();
			usb_acm_pump();
			if (!dwc3.pep[PEP_IN].active && os_atomic_load(&usb_fn.ring_head, acquire) == usb_fn.ring_tail) {
				break;
			}
			delay(1000);
		}
	}
	(void)loader_log_tap_set(NULL, NULL);
	usb_acm_down();
	(void)dwc3_stop();
	if (dwc3.glue->phy_off != NULL) {
		dwc3.glue->phy_off();
	}
	stage = 0;
}

/* the settings every glue's link has */
static void
link_args(void)
{
	uint32_t value = 0;

	dwc3.npeps = (usb_disk_on() || usb_msc_on()) ? NPEPS : NPEPS_PLAIN;
	(void)PE_parse_boot_argn("usb_gadget_fs", &dwc3.full_speed, sizeof(dwc3.full_speed));
	(void)PE_parse_boot_argn("usb_gadget_susphy", &dwc3.susphy, sizeof(dwc3.susphy));
	(void)PE_parse_boot_argn("usb_gadget_crlf", &usb_fn.crlf, sizeof(usb_fn.crlf));
	if (PE_parse_boot_argn("usb_gadget_poll", &value, sizeof(value)) && value >= 1 && value <= 50) {
		poll_ms = value;
	}
	if (PE_parse_boot_argn("usb_gadget_drain", &value, sizeof(value)) && value <= 5000) {
		drain_ms = value;
	}
}

void
hakios_usb_gadget_start(const struct hakios_usb_glue *g, uint32_t n, uint32_t flags)
{
	uint64_t deadline;

	if (dwc3.glue != NULL) {
		say("usb: already on %s's glue: %s's not started\n", dwc3.glue->name, g->name);
		return;
	}
	dwc3.glue = g;
	dwc3.glue_flags = flags;
	dwc3.steps = n > 5 ? 5 : n;
	link_args();
	/*
	 * The poll uses the kernel-high group, not the group thread_call_allocate() gives ("high"). That group runs its calls
	 * one at a time (thread_call.c: TCG_NONE), and most drivers' periodic calls are in it, so a long one there would hold
	 * up the console and the log. kernel-high holds the IOKit timers that ask for it and little else. The end of the run
	 * goes to the "high" group, where the timed return (loader_return_after=) runs it; if it waits there, the poll can
	 * force the return (hakios.usb_console.c, return_check()).
	 */
	call = thread_call_allocate_with_priority(tick, NULL, THREAD_CALL_PRIORITY_KERNEL_HIGH);
	usb_console_start();
	clock_interval_to_deadline(dwc3.glue->start_ms, NSEC_PER_MSEC, &deadline);
	thread_call_enter_delayed(call, deadline);
}

/* usb_gadget=: the Exynos 9810's link, and the only one without an argument of its own */
__startup_func
static void
usb_gadget_init(void)
{
	const struct hakios_usb_glue *g = NULL;
	char soc[32] = "exynos9810";
	uint32_t n = 0, value = 0, flags = 0;

	if (!PE_parse_boot_argn("usb_gadget", &n, sizeof(n)) || n == 0) {
		return;
	}
	(void)PE_parse_boot_argn("usb_gadget_soc", soc, sizeof(soc));
	if (PE_parse_boot_argn("usb_gadget_clk", &value, sizeof(value)) && value) {
		flags |= USB_GLUE_CLK;
	}
	if (PE_parse_boot_argn("usb_gadget_ldo", &value, sizeof(value)) && value) {
		flags |= USB_GLUE_LDO;
	}
	if (strcmp(soc, "exynos9810") == 0) {
		g = hakios_usb_glue_exynos9810();
	}
	if (g == NULL) {
		say("usb: usb_gadget=%u, but no glue for \"%s\" in this kernel; off\n", n, soc);
		return;
	}
	hakios_usb_gadget_start(g, n, flags);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, usb_gadget_init);
