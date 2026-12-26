#define HAKIOS_SOC_FIXED
/*
 * Power off for the Galaxy S9: releases PS_HOLD, for the TMU's stop (tmu_off=1) and, with halt_off=N, for a halt.
 *
 * Without this a halt hands the phone back to the loader with the rails up, and the panel (S6E3HA8, MIPI command mode)
 * keeps showing its last frame from its own memory, so the phone looks frozen until the battery is flat.
 *
 * The PMIC (S2MPS18) keeps the phone on while the SoC holds PWRHOLD high, which it does while bit 8 of the PMU's
 * PS_HOLD_CONTROL is set. Clearing that bit is how Samsung's kernel ends a power-off (exynos-reboot.c: exynos_power_off(),
 * sec_reboot.c: sec_power_off(); the offset from sec_ext.h). With a charger attached or the power key held the PMIC keeps
 * the phone up anyway; Samsung then restarts into its charging screen, and here the run returns to the loader.
 *
 * halt_off=
 *   0  a halt returns to the loader
 *   1  save the data volume, blank the panel (DCS display-off 0x28, sleep-in 0x10), release PS_HOLD unless a charger is
 *      reported (default: the Note9 powers off this way)
 *   2  the same, and stop the APM first (Samsung's acpm_enter_wfi(), sent before every PS_HOLD by exynos_acpm_reboot())
 * If the phone is still running a second after PS_HOLD, the run returns to the loader with the panel dark.
 *
 * The Galaxy S8 (Exynos 8895) the same way: its PMU (0x16480000) has PS_HOLD_CONTROL at the same offset, bit 8 the same, as its
 * exynos-reboot.c writes it; the PMIC there is an S2MPS17, and its panel driver here is no S6E3HA8's, so halt_off=1 leaves it
 * lit (the stand-in says so). The numbers are its SoC's table's (EXYNOS_PMU_PA, EXYNOS_POWEROFF_PMU_PS_HOLD_CONTROL).
 *
 * Level 1 is how the Note9 powers off (cooblg's rounds), and the 9810 phones' default; on the S8 it has not been run, and
 * there the default stays 0. Level 2 has not been run anywhere: what the APM answers to the stop request is unknown. QEMU
 * has no such PMU: never give halt_off= there.
 */
#include <stdint.h>
#include <kern/clock.h>
#include <kern/thread_call.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/reboot.h>
#include <sys/systm.h>
#include <sys/hakios.exynos_acpm.h>
#include <sys/hakios.exynos_soc.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.battery_charger.h"
#include "hakios.kern.h"
extern void hakios_var_save_on_return(void);
extern bool hakios_s6e3ha8_blank(int (*say)(const char *, ...));   /* drivers/display/panel/s6e3ha8/hakios.s6e3ha8.c; a stand-in says no */


bool hakios_exynos_power_off(const char *who, int (*say_as)(const char *, ...));
void hakios_exynos_halt_off(boolean_t reboot);
void hakios_shutdown_watch(int howto);

extern volatile uint64_t loader_return_boot_pmu;       /* osfmk/arm64/loader_return.c: SWRESET into BOOT at the return */

static volatile bool halting;           /* halt_all_cpus() reached: the watch has nothing to do */

#define PMU_PA                  ((uint32_t)EXYNOS_PMU_PA)     /* flexpmu_cal_system_exynos9810.h:39 */
#define PMU_PS_HOLD_CONTROL     EXYNOS_POWEROFF_PMU_PS_HOLD_CONTROL         /* sec_ext.h:33 */
#define PS_HOLD_HIGH            (1u << 8)       /* sec_reboot.c:135, exynos-reboot.c:252 */
#define PMU_INFORM2             0x808u          /* xnuloader/loader.c (sec_ext.h): 0x12345678, a restart */
#define PMU_INFORM3             0x80Cu          /* ... 0x12345674, into recovery */

/*
 * PS_HOLD low, when the battery driver says no charger is attached (not known counts as attached): returns only if the
 * phone is still running a second later, or was not powered off. `who` begins each line said, in the caller's `say`.
 */
bool
hakios_exynos_power_off(const char *who, int (*say_as)(const char *, ...))
{
	int charger = hakios_battery_charger();         /* (the driver's value: no sysctl, which fails this late) */

	if (charger != 0) {
		say_as("%s: %s: the loader's way\n", who, charger > 0 ? "a charger is attached" : "no battery report: a charger not known");
		return false;
	}
	vm_offset_t pmu = ml_io_map(PMU_PA + (PMU_PS_HOLD_CONTROL & ~0xfffu), 0x1000);

	if (pmu == 0) {
		say_as("%s: cannot map the PMU at %#x: the loader's way\n", who, PMU_PA);
		return false;
	}
	volatile uint32_t *ps_hold = (volatile uint32_t *)(pmu + (PMU_PS_HOLD_CONTROL & 0xfffu));
	uint32_t v = *ps_hold;

	/*
	 * The loader writes INFORM2/INFORM3 for "restart into recovery" when it arms the watchdog (xnuloader/wdt_exynos.c,
	 * recovery_after_reset()), so that a run that ends goes to TWRP with its log. They outlive PS_HOLD: the next start
	 * with the power key went to TWRP and not into BOOT. A power-off clears them, as Samsung's sec_power_off() leaves
	 * no reboot reason behind.
	 */
	vm_offset_t inform = ml_io_map(PMU_PA, 0x1000);

	if (inform != 0) {
		*(volatile uint32_t *)(inform + PMU_INFORM2) = 0;
		*(volatile uint32_t *)(inform + PMU_INFORM3) = 0;
		__asm__ volatile ("dsb sy" ::: "memory");
	}
	say_as("%s: PS_HOLD_CONTROL %08x: INFORM2/3 cleared (%s), PS_HOLD low, the phone off (this log is lost with it)\n",
	    who, v, inform != 0 ? "the next start is BOOT's" : "NOT: the PMU not mapped");
	*ps_hold = v & ~PS_HOLD_HIGH;
	delay(1000 * 1000);
	say_as("%s: still running a second after PS_HOLD (%08x): the loader's way instead\n", who, *ps_hold);
	return false;
}

/*
 * Powered off with a charger attached (the PMIC keeps the phone up then): what was the loader's way restarted into
 * recovery, so the phone came back in TWRP on its own. Instead the phone stays here, the panel dark, as Samsung's
 * phones sit in their charging screen: the power key held a second starts iOS (the PMU's software reset into BOOT,
 * INFORM2/3 cleared, as the console's "reboot"); the charger taken away powers the phone off (PS_HOLD), if the battery
 * driver's value says so this late. The keys are read as hakios.exynos_keys.c reads them (power: GPA2 pin 4, 0 held).
 */
#define OFF_POLL_US             100000u         /* 0.1 s */
#define OFF_KEY_POLLS           10              /* the power key held this many polls in a row: 1 s */

static void
charger_off_wait(void)
{
	vm_offset_t alive = ml_io_map(EXYNOS_GPIO_ALIVE_PA, 0x1000), pmu = ml_io_map(PMU_PA, 0x1000);
	uint32_t held = 0, released_seen = 0;

	if (alive == 0 || pmu == 0) {
		say("halt_off: 4: the GPIO block or the PMU cannot be mapped: the loader's way\n");
		return;
	}
	say("halt_off: 4: off on the charger: the power key held 1 s starts iOS, the charger taken away powers off\n");
	for (;;) {
		bool down = ((*(volatile uint32_t *)(alive + EXYNOS_KEYS_BANK_GPA2 + 0x04) >> 4) & 1) == 0;

		/* (the press that asked for the power-off may still be held: it must be let go first) */
		if (!down) {
			released_seen = 1;
			held = 0;
		} else if (released_seen && ++held >= OFF_KEY_POLLS) {
			say("halt_off: 4: the power key held: iOS again (the PMU's software reset into BOOT)\n");
			loader_return_boot_pmu = pmu;
			return;
		}
		if (hakios_battery_charger() == 0) {
			say("halt_off: 4: the charger was taken away: powering off\n");
			(void)hakios_exynos_power_off("halt_off: 5", say);
			return;
		}
		delay(OFF_POLL_US);
	}
}

/* halt_all_cpus(): with halt_off=N, a halt is the phone powered off; returns when it is not (the loader's way follows) */
void
hakios_exynos_halt_off(boolean_t reboot)
{
	uint32_t level = EXYNOS_POWEROFF_HALT_DEFAULT;

	halting = true;
	(void)PE_parse_boot_argn("halt_off", &level, sizeof(level));
	if (reboot || level == 0) {
		return;
	}
	say("\n--- halt_off=%u: the panel blanked, %sthen the phone powered off (PS_HOLD) ---\n", level,
	    level >= 2 ? "the APM stopped, " : "");
	hakios_var_save_on_return();
	say("halt_off: 1: the panel %s\n", hakios_s6e3ha8_blank(say) ? "is dark (display off, sleep-in)" :
	    "NOT blanked: it may go on showing its last frame");
	if (level >= 2) {
		int error = hakios_acpm_init(say) ? hakios_acpm_stop() : ENXIO;

		say("halt_off: 2: the APM asked to stop (ACPM channel %d, STOP): %s (%d); PS_HOLD whatever it answered, as "
		    "Samsung's exynos_power_off() does\n", HAKIOS_ACPM_CH_ACPM, error == 0 ? "answered" :
		    error == ENXIO ? "no ACPM, or no such channel" : "no answer", error);
	}
	(void)hakios_exynos_power_off("halt_off: 3", say);
	charger_off_wait();
}

/*
 * The shutdown watch (reboot_kernel(), xnu fork): a shutdown that has not reached halt_all_cpus() WATCH_SECS after
 * reboot(2) is stuck. On the Note9 (merge round 6) it hung in the force unmount of /dev, after the data volume was
 * unmounted, with the spinner on screen until the battery ran down. The watch says the stuck thread's kernel stack,
 * then halts (powered off by halt_off) or restarts as asked. The data volume is saved by the halt's own path
 * (hakios_var_save_on_return()). shutdown_watch=0 turns it off.
 */
#define WATCH_SECS      10

static thread_t watch_thread;
static int watch_howto;

static void
shutdown_stalled(__unused thread_call_param_t p0, __unused thread_call_param_t p1)
{
	if (halting) {
		return;
	}
	say("\n--- shutdown: not halted %d s after reboot(2) (howto %#x): stuck; the shutdown thread's stack (nm on the "
	    "unstripped kernel names the frames) ---\n", WATCH_SECS, watch_howto);
	hakios_thread_say_stack(watch_thread, say);
	say("--- shutdown: the programs' threads still waiting (one of them holds the vnode the unmount drains) ---\n");
	hakios_threads_say_blocked(watch_thread, say);
	say("--- shutdown: %s anyway ---\n", (watch_howto & RB_HALT) ? "halted (powered off)" : "restarted");
	halt_all_cpus((watch_howto & RB_HALT) == 0);
}

void
hakios_shutdown_watch(int howto)
{
	static thread_call_t call;
	uint32_t on = 1;
	uint64_t deadline;

	(void)PE_parse_boot_argn("shutdown_watch", &on, sizeof(on));
	if (on == 0 || call != NULL) {
		return;
	}
	watch_thread = current_thread();
	watch_howto = howto;
	call = thread_call_allocate_with_options(shutdown_stalled, NULL, THREAD_CALL_PRIORITY_KERNEL, 0);
	if (call == NULL) {
		return;
	}
	clock_interval_to_deadline(WATCH_SECS, NSEC_PER_SEC, &deadline);
	thread_call_enter_delayed(call, deadline);
	say("shutdown: reboot(2) with howto %#x: watched for %d s\n", howto, WATCH_SECS);
}
