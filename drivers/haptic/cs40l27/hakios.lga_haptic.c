/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's vibration motor for iOS: Cirrus Logic's CS40L27 at 0x43 on I2C bus 10, its reset one pad of the SoC.
 * The chip is plain C beside this file (hakios.cs40l27.h: the writes ever made, the voltage and current limits, the
 * faults), and so is when the motor runs (../hakios.haptic_request.h, shared with the Galaxy S9's motor); both run on a
 * computer (tools/cs40l27-test.sh, tools/haptic-request-test.sh). This file is where the chip is on this phone, its reset
 * pad, /dev/hakios-haptic and the policy. The bus and the pad are asked of hakios.lga_i2c.c and hakios.lga_gpio.c, so
 * lga_cpm=3, lga_gpio=2 and lga_i2c=3 have to be there too; without them this says so once and touches nothing.
 *
 * On by default: this file is only in the Pixel 10's kernels.
 *   lga_haptic=0   off, as any number not here: nothing made, nothing touched
 *   lga_haptic=1   the motor for iOS (the default)
 *   lga_haptic=2   a dry run: /dev/hakios-haptic made, what iOS plays counted and said ("would buzz"), the chip not
 *                  touched. Also what haptics=2 means without lga_haptic=: a test image stays silent on this phone too
 *                  (docs/ios27/HAPTICS.md, "Test phones stay silent")
 *   lga_haptic=3   a look: the chip out of reset, identified, woken, its limits set and read back, put to sleep and back
 *                  in reset. No wave is played and iOS gets no device
 *   lga_haptic=4   a tap, a click and a buzz once at start, a second apart, then as 1
 *   lga_haptic_max=N   the cap on strength, 1 to 10000 (default 6000: 6.6 V across the motor at most; 10000: 8 V)
 *   lga_haptic_ms=N    a run is cut here, 20 to 1000 ms (default 500), with as long a rest after it
 *   lga_haptic_wave=N  the ROM's wave to play, 0 to 38 (default 0, the one the Pixel 10 Pro port played)
 * kern.hakios.lga_haptic is the mode while the system runs: 0 still, 2 the dry run, 1 the motor (only on a boot that set
 * it up). The Galaxy S9's kern.hakios.haptics is another driver's and changes nothing here.
 *
 * All messages to the chip are sent by one thread; write() only notes the time and the loudness. Any failure, and any
 * fault the chip reports, puts it in reset, where its output floats, for the rest of the run.
 *
 * Not done here: iOS's waveforms as they are, and the chip's gain, which need Google's firmware (hakios.cs40l27.h); the
 * chip's interrupt (its faults are asked for every CHECK_MS while it plays); its supplies, which the stock tree names no
 * regulator for: nothing is switched, and whether they are on is for the first run to say.
 *
 * Sources: the phone's stock device tree, Google's factory image CP3A.261005.005 (cs40l26a@43 "cirrus,cs40l27b": the
 * bus, the address, reset-gpios lsioe pad 31, active low); hakios.cs40l27_regs.h for the chip. That the chip answers as a
 * CS40L27 B2, that it plays ROM wave 0 with no firmware loaded and stops after 100 ms with no fault, and that such a buzz
 * is felt, are findings of Anders Madsen's Pixel 10 Pro port (MIT; NOTICE): facts, no code. Not run on a phone.
 */

#include <stdint.h>
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/sched_prim.h>
#include <kern/startup.h>
#include <kern/thread.h>
#include <kern/thread_call.h>
#include <libkern/libkern.h>
#include <mach/mach_time.h>
#include <mach/mach_types.h>
#include <miscfs/devfs/devfs.h>
#include <pexpert/pexpert.h>
#include <sys/conf.h>
#include <sys/errno.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <sys/uio.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.cpm_msg.h"
#include "hakios.cs40l27.h"
#include "hakios.dev_strict.h"
#include "hakios.haptic_request.h"
#include "hakios.lga_cpm.h"
#include "hakios.lga_gpio.h"
#include "hakios.lga_i2c.h"

#define HAPTIC_BUS              10
#define RESET_BANK              LGA_GPIO_LSIOE
#define RESET_PAD               31              /* low: the chip in reset */
#define RESET_LOW_MS            2               /* the chip asks for 1.5 ms */
#define RESET_READY_MS          7               /* ... and for 6 ms before the first message */
#define START_WAIT_MS           1500            /* after the bus's own start */
#define TICK_US                 2000            /* the thread's step while the motor runs */
#define CHECK_MS                20
#define SLEEP_AFTER_MS          2000            /* still for this long, the chip may hibernate */
#define MINUTE_US               60000000ull

enum { MODE_OFF, MODE_MOTOR, MODE_DRY, MODE_LOOK, MODE_EFFECTS, MODES };

static thread_call_t start_call;
static volatile uint32_t mode;                  /* kern.hakios.lga_haptic writes it, the thread reads it */
static bool made;                               /* /dev/hakios-haptic is there and the thread runs */
static volatile bool motor_ready;               /* the chip set up, and no failure since */
static uint32_t wave;
static struct haptic_run run;                   /* the thread's own, with what is below */
static bool motor_on;
static uint64_t slice_until_us, check_at_us, still_since_us;
static volatile uint64_t heard_us;              /* write()'s: when iOS last played something, and how loud */
static volatile uint32_t heard_peak, writes;
static int wake_event;

static uint64_t
now_us(void)
{
	uint64_t ns;
	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / NSEC_PER_USEC;
}

static const char *
chip_transfer(void *ctx __unused, const uint8_t *tx, size_t ntx, uint8_t *rx, size_t nrx)
{
	return hakios_lga_i2c_transfer(HAPTIC_BUS, CS40L27_ADDR, tx, ntx, rx, nrx);
}

static void
chip_sleep(void *ctx __unused, uint32_t ms)
{
	delay_for_interval(ms, NSEC_PER_MSEC);
}

static struct cs40l27 chip = { .transfer = chip_transfer, .sleep_ms = chip_sleep };

/* ---- the chip on this phone: the thread's alone ----------------------------------------------------------------- */

/* the chip in reset: its output floats, whatever it was playing */
static void
chip_down(void)
{
	const char *why = hakios_lga_gpio_drive(RESET_BANK, RESET_PAD, false);
	motor_ready = false;
	motor_on = false;
	if (why != NULL) {
		say("lga_haptic: the reset pad could not be driven low: %s\n", why);
	}
}

static void
broken(const char *what, const char *why)
{
	say("lga_haptic: %s: %s (events %x): the chip in reset, no motor for this run\n", what, why, chip.faults);
	chip_down();
}

/* NULL with the chip out of reset, known, its limits set and read back, and asleep; else why not, with it in reset */
static const char *
chip_up(void)
{
	const char *why = hakios_lga_i2c_ready(HAPTIC_BUS);     /* asked first: with no bus the pad is left alone */
	if (why == NULL) {
		why = hakios_lga_cpm_power_set(CPM_SS_LSIO_E, true);
	}
	if (why == NULL) {
		why = hakios_lga_cpm_domain(CPM_PD_LSIO_E, CPM_PD_LSIO_CLI, true);
	}
	if (why == NULL) {
		why = hakios_lga_gpio_function(RESET_BANK, RESET_PAD, LGA_PAD_PLAIN);
	}
	if (why == NULL) {
		why = hakios_lga_gpio_drive(RESET_BANK, RESET_PAD, false);
	}
	if (why != NULL) {
		return why;
	}
	delay_for_interval(RESET_LOW_MS, NSEC_PER_MSEC);
	why = hakios_lga_gpio_drive(RESET_BANK, RESET_PAD, true);
	if (why == NULL) {
		delay_for_interval(RESET_READY_MS, NSEC_PER_MSEC);
		why = cs40l27_identify(&chip);
	}
	if (why == NULL) {
		why = cs40l27_wake(&chip);
	}
	if (why == NULL) {
		why = cs40l27_sleep(&chip);
	}
	if (why != NULL) {
		say("lga_haptic: the chip says it is a %x revision %x, events %x\n", chip.device, chip.revision, chip.faults);
		chip_down();
		return why;
	}
	motor_ready = true;
	say("lga_haptic: a CS40L27 (%x) revision %x: its ROM's program runs, the boost held to %u mV and %u mA\n", chip.device,
	    chip.revision, cs40l27_boost_mv(haptic_cap(&cs40l27_limits, run.cap)), CS40L27_COIL_MA);
	return NULL;
}

/* the motor running at a strength: called every step of a run, a message sent only when one is due */
static void
motor_go(uint32_t strength)
{
	uint64_t now = now_us();
	const char *why = NULL;
	if (!motor_ready) {
		return;
	}
	if (!motor_on || now >= slice_until_us) {
		why = cs40l27_wake(&chip);
		if (why == NULL) {
			why = cs40l27_play(&chip, wave, strength);
		}
		if (why != NULL) {
			broken("a wave was not started", why);
			return;
		}
		motor_on = true;
		slice_until_us = now + CS40L27_SLICE_MS * 1000u;
		check_at_us = now + CHECK_MS * 1000u;
	} else if (now >= check_at_us) {
		check_at_us = now + CHECK_MS * 1000u;
		why = cs40l27_check(&chip);
		if (why != NULL) {
			broken("while a wave played", why);
		}
	}
}

/* the motor still; after a while the chip asleep */
static void
motor_still(void)
{
	const char *why;
	if (!motor_ready) {
		return;
	}
	if (motor_on) {
		why = cs40l27_stop(&chip);
		if (why == NULL) {
			why = cs40l27_check(&chip);
		}
		if (why != NULL) {
			broken("at a stop", why);
			return;
		}
		motor_on = false;
		still_since_us = now_us();
	} else if (chip.awake && now_us() - still_since_us >= SLEEP_AFTER_MS * 1000ull) {
		why = cs40l27_sleep(&chip);
		if (why != NULL) {
			broken("going to sleep", why);
		}
	}
}

/* lga_haptic=4: each effect once, within the same limits as iOS's */
static void
play_effects(void)
{
	for (unsigned i = 0; i < HAPTIC_NEFFECTS && motor_ready; i++) {
		struct haptic_effect e = haptic_effect_limited(&cs40l27_limits, &haptic_effects[i], run.cap, run.run_ms);
		uint64_t until = now_us() + e.ms * 1000ull;
		say("lga_haptic: a %s: %u mV for %u ms\n", e.name, cs40l27_boost_mv(e.strength), e.ms);
		while (now_us() < until && motor_ready) {
			motor_go(e.strength);
			delay_for_interval(TICK_US, NSEC_PER_USEC);
		}
		motor_still();
		delay_for_interval(1000, NSEC_PER_MSEC);
	}
}

/* ---- /dev/hakios-haptic ----------------------------------------------------------------------------------------- */

/* from the audio server's I/O thread: never waits for the motor */
static int
haptic_write(dev_t dev __unused, struct uio *uio, int ioflag __unused)
{
	int16_t samples[256];
	while (uio_resid(uio) >= (user_ssize_t)sizeof(samples[0])) {
		user_ssize_t bytes = uio_resid(uio);
		uint32_t peak;
		int error;
		bytes = bytes > (user_ssize_t)sizeof(samples) ? (user_ssize_t)sizeof(samples) : bytes & ~(user_ssize_t)1;
		error = uiomove((caddr_t)samples, (int)bytes, uio);
		if (error != 0) {
			return error;
		}
		writes++;
		peak = haptic_peak(samples, (size_t)bytes / sizeof(samples[0]));
		if (peak > cs40l27_limits.silent_below) {
			heard_peak = peak;
			heard_us = now_us();
			thread_wakeup((event_t)&wake_event);
		}
	}
	return 0;
}

/* hakios_dev_strict=1: opened only by root and by the audio server, as on the S9 */
static int
haptic_open(dev_t dev __unused, int flags __unused, int type __unused, struct proc *p __unused)
{
	static const char *const programs[] = { "/usr/sbin/mediaserverd", "/usr/libexec/audiomxd", NULL };
	return hakios_dev_open_check("/dev/hakios-haptic", programs) != 0 ? EPERM : 0;
}

static int
haptic_close(dev_t dev __unused, int flags __unused, int type __unused, struct proc *p __unused)
{
	return 0;
}

static const struct cdevsw haptic_cdevsw = {
	.d_open = haptic_open, .d_close = haptic_close, .d_read = eno_rdwrt, .d_write = haptic_write,
	.d_ioctl = eno_ioctl, .d_stop = eno_stop, .d_reset = eno_reset, .d_select = eno_select,
	.d_mmap = eno_mmap, .d_strategy = eno_strat, .d_type = 0
};

/* ---- the thread: a step every TICK_US while the motor runs, else asleep until iOS plays ------------------------- */

static void
say_minute(uint32_t m)
{
	static uint32_t runs, cuts, seen;
	if (run.runs != runs || run.cuts != cuts || writes != seen) {
		say("lga_haptic: a minute: %u writes from iOS, %u runs %s, %u of them cut at %u ms\n", writes - seen,
		    run.runs - runs, m == MODE_DRY ? "would buzz (a dry run)" : m == MODE_MOTOR && motor_ready ? "buzzed" :
		    "dropped", run.cuts - cuts, haptic_run_ms(&cs40l27_limits, run.run_ms));
		runs = run.runs;
		cuts = run.cuts;
		seen = writes;
	}
}

static void
serve(void)
{
	uint64_t minute_at = now_us() + MINUTE_US;
	for (;;) {
		uint32_t m = mode, strength = 0;
		uint64_t heard = heard_us, now = now_us(), until;       /* a write after this is seen before the sleep below */
		int what = haptic_step(&cs40l27_limits, &run, now, heard, heard_peak, &strength);
		if (what == HAPTIC_GO && m == MODE_MOTOR) {
			motor_go(strength);
		} else {
			motor_still();
		}
		if (now >= minute_at) {
			say_minute(m);
			minute_at = now + MINUTE_US;
		}
		if (run.on || motor_on || (heard <= now && heard != 0 && now - heard < cs40l27_limits.active_us)) {
			delay_for_interval(TICK_US, NSEC_PER_USEC);
			continue;
		}
		until = motor_ready && chip.awake ? now + SLEEP_AFTER_MS * 1000ull : minute_at;
		until = until > minute_at ? minute_at : until;
		assert_wait_timeout((event_t)&wake_event, THREAD_UNINT, (uint32_t)(until - now), NSEC_PER_USEC);
		if (heard_us != heard || mode != m) {
			clear_wait(current_thread(), THREAD_AWAKENED);
		} else {
			(void)thread_block(THREAD_CONTINUE_NULL);
		}
	}
}

static void
service(void *arg __unused, wait_result_t result __unused)
{
	int major;
	if (mode != MODE_DRY) {
		const char *why = chip_up();
		if (why != NULL) {
			say("lga_haptic: %s: no motor\n", why);
			goto out;
		}
		if (mode == MODE_LOOK) {
			say("lga_haptic: a look only: the chip back in reset\n");
			chip_down();
			goto out;
		}
		if (mode == MODE_EFFECTS) {
			play_effects();
			mode = MODE_MOTOR;
		}
	}
	major = cdevsw_add(-1, &haptic_cdevsw);
	if (major < 0 || devfs_make_node(makedev(major, 0), DEVFS_CHAR, UID_ROOT, GID_WHEEL, 0666, "hakios-haptic") == NULL) {
		say("lga_haptic: /dev/hakios-haptic cannot be made: no motor\n");
		if (motor_ready) {
			chip_down();
		}
		goto out;
	}
	made = true;
	say("lga_haptic: /dev/hakios-haptic for iOS: %s, strength up to %u, a run cut at %u ms\n", mode == MODE_DRY ?
	    "a dry run, nothing on the bus" : "the motor", haptic_cap(&cs40l27_limits, run.cap),
	    haptic_run_ms(&cs40l27_limits, run.run_ms));
	serve();
out:
	thread_terminate(current_thread());
}

/* ---- kern.hakios.lga_haptic ------------------------------------------------------------------------------------- */

SYSCTL_DECL(_kern_hakios);
static int
mode_sysctl(struct sysctl_oid *oidp __unused, void *arg1 __unused, int arg2 __unused, struct sysctl_req *req)
{
	int value = (int)mode;
	int error = sysctl_io_number(req, value, sizeof(value), &value, NULL);
	if (error != 0 || req->newptr == 0) {
		return error;
	}
	if (value < MODE_OFF || value > MODE_DRY) {
		return EINVAL;
	}
	if (!made || (value == MODE_MOTOR && !motor_ready)) {
		return EPERM;
	}
	mode = (uint32_t)value;
	thread_wakeup((event_t)&wake_event);            /* a running motor sees it at its next step */
	say("lga_haptic: kern.hakios.lga_haptic=%d\n", value);
	return 0;
}
SYSCTL_PROC(_kern_hakios, OID_AUTO, lga_haptic, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, NULL, 0, mode_sysctl,
    "I", "the vibration motor now: 0 still, 1 the motor (only on a boot that set it up), 2 a dry run");

/* ---- start ------------------------------------------------------------------------------------------------------ */

static void
start(thread_call_param_t p0 __unused, thread_call_param_t p1 __unused)
{
	thread_t thread;
	if (kernel_thread_start(service, NULL, &thread) != KERN_SUCCESS) {
		say("lga_haptic: no thread to work in: nothing started\n");
		return;
	}
	thread_deallocate(thread);
}

/* what the command line asks for: the motor when it says nothing, but still when it asks for silence or for nonsense */
static uint32_t
mode_asked(void)
{
	uint32_t v;
	if (PE_parse_boot_argn("lga_haptic", &v, sizeof(v))) {
		return v < MODES ? v : MODE_OFF;
	}
	return PE_parse_boot_argn("haptics", &v, sizeof(v)) && v == MODE_DRY ? MODE_DRY : MODE_MOTOR;
}

__startup_func
static void
lga_haptic_init(void)
{
	uint64_t deadline;
	mode = mode_asked();
	if (mode == MODE_OFF) {
		return;
	}
	PE_parse_boot_argn("lga_haptic_max", &run.cap, sizeof(run.cap));
	PE_parse_boot_argn("lga_haptic_ms", &run.run_ms, sizeof(run.run_ms));
	PE_parse_boot_argn("lga_haptic_wave", &wave, sizeof(wave));
	wave = wave < CS40L27_ROM_WAVES ? wave : 0;
	start_call = thread_call_allocate(start, NULL);
	if (start_call == NULL) {
		say("lga_haptic: no call to start from: nothing started\n");
		return;
	}
	clock_interval_to_deadline(START_WAIT_MS, NSEC_PER_MSEC, &deadline);
	thread_call_enter_delayed(start_call, deadline);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, lga_haptic_init);
