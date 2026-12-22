/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's ways out of a run: restart and power-off. A kernel of the ios-27 tree had none on this board
 * (the Galaxy S9's are its own PMU's, bsd/dev/starlte_reboot.c): iOS's restart, its power-off and the end of every
 * panic stopped at "MACH Reboot" with the phone still on, to be ended by holding Power. Here they are made the way
 * the boot shim and the loader already make theirs: Arm's PSCI, SYSTEM_RESET and SYSTEM_OFF, by HVC to the shim
 * (socs/lga/shim), which keeps EL2 and passes the call to the firmware at EL3. Which call ends what is plain C beside
 * this file (hakios.lga_restart.h), run on a computer (tools/lga-restart-test.sh).
 *
 * A restart goes back to whatever the boot loader starts: for an image run from RAM (fastboot boot), Android. With the
 * console kept in RAM (the ADT's "sweet-ramlog"), Android then has this run's log in /sys/fs/pstore.
 *
 *   lga_restart=0          this file does nothing: the kernel ends as it did without it
 *   lga_restart_panic=0    a panic does not restart the phone: its text stays on the screen (hold Power to leave)
 *   lga_restart_after=N    the phone restarts N seconds after the kernel started (5 to 86400): a test run that ends by
 *                       itself, as loader_return_after= ends the other kernels'
 * A panic's restart is made when its diagnostics are done (kPEPanicDiagnosticsDone: its text and backtraces are out by
 * then), not at the restart XNU asks for after it: with the loader's debug= the kernel never asks, it waits for a
 * debugger that a phone has no way to attach.
 * The hook is set as soon as the boot arguments can be read, so that a panic in any driver's start restarts as well (with
 * xnu#198: before IOKit has its platform expert, PEHaltRestart() asked nobody).
 * On unless lga_restart=0: nothing is called until the kernel is asked to restart or power off, panics, or N has passed.
 *
 * Nothing is written anywhere: no register, no storage. PSCI's two calls are the firmware's own. Not run on a phone;
 * in QEMU (qemu/frankel-ios27-gate.sh) the restart ends the machine.
 */

#include <stdint.h>
#include <kern/clock.h>
#include <kern/debug.h>
#include <kern/startup.h>
#include <kern/thread_call.h>
#include <pexpert/pexpert.h>
#include <IOKit/IOPlatformExpert.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.lga_restart.h"

static uint32_t panic_restarts = 1, after_s;
static thread_call_t after_call;

/* SMCCC: x0 is the function and the result; x1 to x17 are the callee's to change. Neither call comes back if it is taken. */
static int32_t
psci(uint32_t function)
{
	register uint64_t x0 __asm__("x0") = function;
	register uint64_t x1 __asm__("x1") = 0;
	register uint64_t x2 __asm__("x2") = 0;
	register uint64_t x3 __asm__("x3") = 0;

	__asm__ volatile ("hvc #0" : "+r" (x0), "+r" (x1), "+r" (x2), "+r" (x3) : :
	    "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "cc", "memory");
	return (int32_t)x0;
}

static int
lga_halt_restart(unsigned int type)
{
	enum lga_end_kind kind = type == kPEHaltCPU ? LGA_END_OFF :
	    type == kPERestartCPU ? LGA_END_RESTART :
	    (type == kPEPanicRestartCPU || type == kPEPanicRestartCPUNoCallouts || type == kPEPanicDiagnosticsDone) ?
	    LGA_END_PANIC : LGA_END_OTHER;
	uint32_t function = lga_restart_psci(kind, panic_restarts != 0);

	if (function == 0) {
		return -1;
	}
	if (kind == LGA_END_PANIC) {
		/* said by nobody: in a panic kprintf is silent, and the panic's own lines are the reason, already out */
		(void)psci(function);
		return -1;
	}
	say("lga_restart: %s (PSCI %x)\n", function == LGA_PSCI_SYSTEM_OFF ? "power off" : "restart", function);
	say("lga_restart: the firmware did not take it (%d)\n", psci(function));
	return -1;
}

static void
after(thread_call_param_t p0 __unused, thread_call_param_t p1 __unused)
{
	say("lga_restart: lga_restart_after=%u: the run's time is up\n", after_s);
	(void)lga_halt_restart(kPERestartCPU);
}

/* The hook, before any driver can panic: it needs the boot arguments and nothing else. Said later, with the timer. */
__startup_func
static void
lga_restart_hook(void)
{
	uint32_t on = 1;

	(void)PE_parse_boot_argn("lga_restart", &on, sizeof(on));
	if (on == 0) {
		return;
	}
	(void)PE_parse_boot_argn("lga_restart_panic", &panic_restarts, sizeof(panic_restarts));
	PE_halt_restart = lga_halt_restart;
}
STARTUP(TUNABLES, STARTUP_RANK_LAST, lga_restart_hook);

/* The timed restart, before the drivers that start in EARLY_BOOT: one of them may stand still. */
__startup_func
static void
lga_restart_timer(void)
{
	uint32_t asked = 0;
	uint64_t deadline;

	if (PE_halt_restart != lga_halt_restart) {
		return;
	}
	(void)PE_parse_boot_argn("lga_restart_after", &asked, sizeof(asked));
	switch (lga_restart_after(asked, &after_s)) {
	case -1:
		say("lga_restart: lga_restart_after=%u is not %u to %u seconds: no timed restart\n", asked, LGA_RESTART_AFTER_MIN_S,
		    LGA_RESTART_AFTER_MAX_S);
		break;
	case 1:
		after_call = thread_call_allocate(after, NULL);
		if (after_call == NULL) {
			say("lga_restart: no call to time the restart with: none\n");
			break;
		}
		clock_interval_to_deadline(after_s, NSEC_PER_SEC, &deadline);
		thread_call_enter_delayed(after_call, deadline);
		break;
	default:
		break;
	}
	say("lga_restart: restart and power-off by PSCI; a panic %s; %s%u s\n", panic_restarts ? "restarts" : "stays",
	    after_s ? "the run ends after " : "no timed restart: ", after_s);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_FIRST, lga_restart_timer);
