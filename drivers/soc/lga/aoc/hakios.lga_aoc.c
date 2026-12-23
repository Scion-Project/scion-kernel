/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's always-on core (the AoC of the Tensor G5): a processor block of its own beside the CPU, through which the
 * phone's sound, its sensors and part of its touch screen go. It runs only firmware signed by Google. The phone has that
 * firmware on its own vendor partition; this driver reads it from there at run time, has the phone's security processor
 * check it exactly as Android does, starts it, and passes messages between its services and this kernel's drivers
 * (hakios.lga_aoc.h). Nothing of the firmware is in this repository, and an image the security processor refuses is not
 * started: there is no other way in here.
 *
 *   lga_aoc=1   a look, reading only: does its part of the chip have power, are the sensors' supplies on, its registers
 *   lga_aoc=2   ... and the trusted service is asked what state it is in (needs trusty=2)
 *   lga_aoc=3   ... and the firmware is read from the phone and looked at: its version is said, nothing is copied anywhere
 *   lga_aoc=4   ... and it is checked, started, and the list of its services said. No driver may use them
 *   lga_aoc=5   ... and the kernel's drivers may
 *   lga_aoc_power=1     the sensors' two supplies may be switched on, at the voltages they are set to (hakios.lga_cpm.h).
 *                       Without it step 4 stops when they are off
 *   lga_aoc_restart=N   started again after a crash, at most N times; 0, the default: it stays off until the next boot
 * lga_cpm=3 is needed for all of it. ON A PHONE EACH STEP FROM 2 IS FOR ITS OWNER TO APPROVE FIRST.
 *
 * The order, which is Google's driver's (aoc.c and aoc_lga.c, GPL-2.0, read for the facts): the supplies, the image into
 * the AoC's memory, the reset let go, every doorbell listened to, the security processor's check, what the firmware is to
 * know put into the shared memory, the start. Then it has ten seconds to write its own tables there.
 *
 * WHILE IT RUNS the pads of the sensors and, with the screen off, the touch screen's bus are the AoC's: a driver that
 * drives them itself has to have stopped before (docs/pixel10-aoc.md, "Whose pads").
 *
 * A crash is noticed three ways: the last doorbell, the shared memory's magic gone, a client who gets no answers. The ports
 * go offline, its own sentence about it goes into the log, and it is shut down and let go. Its power domain is never
 * switched: the USB port shares it. Whether it can be started again without that is one of the things only a phone can say.
 *
 * Tested on a computer against a made-up AoC (tools/lga-aoc-test.sh). NOT RUN ON A PHONE.
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/startup.h>
#include <kern/thread.h>
#include <kern/thread_call.h>
#include <libkern/libkern.h>
#include <machine/atomic.h>
#include <mach/mach_time.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.lga_aoc.h"
#include "hakios.lga_aoc_internal.h"
#include "hakios.lga_board.h"

#define START_WAIT_MS           3000            /* after the start of the kernel: the CPM's and Trusty's drivers first */
#define ONLINE_WAIT_MS          10000           /* Google's driver waits this long */
#define DUMP_WAIT_MS            15000           /* ... and this long for the firmware's dump of itself */
#define LOOK_MS                 1000            /* without a bell: does it still run? */

static uint32_t step, restarts;
static bool may_power;
static struct aoc_image image;                  /* what was said of it; its bytes are not kept */
static struct aoc_control control;
static struct aoc_service services[AOC_SERVICES_MOST];
static uint32_t service_count;

static LCK_GRP_DECLARE(about_group, "hakios.lga_aoc-about");
static LCK_MTX_DECLARE(about_lock, &about_group);
static struct lga_aoc_about about;
static bool runs;                               /* or was told to start: its pads may be its own */
static char trouble[96];                        /* why it is given up; empty: it is not */

bool
lga_aoc_may_be_used(void)
{
	return step >= LGA_AOC_STEP_USE;
}

bool
hakios_lga_aoc_about(struct lga_aoc_about *out)
{
	bool answer;

	lck_mtx_lock(&about_lock);
	*out = about;
	answer = runs;
	lck_mtx_unlock(&about_lock);
	return answer;
}

void
lga_aoc_give_up(const char *who, const char *why)
{
	lck_mtx_lock(&about_lock);
	if (runs && trouble[0] == 0) {
		scnprintf(trouble, sizeof(trouble), "%s: %s", who, why);
	}
	lck_mtx_unlock(&about_lock);
	lga_aoc_bells_kick();
}

static bool
in_trouble(void)
{
	bool answer;

	lck_mtx_lock(&about_lock);
	answer = trouble[0] != 0;
	lck_mtx_unlock(&about_lock);
	return answer;
}

static void
now_runs(bool yes)
{
	lck_mtx_lock(&about_lock);
	runs = yes;
	trouble[0] = 0;
	if (yes) {
		about.starts++;
	}
	lck_mtx_unlock(&about_lock);
}

/* the image out of the vendor partition: what it is */
static const char *
read_image(void)
{
	const char *why = lga_aoc_hw_image(&image);

	if (why == NULL) {
		say("lga_aoc: firmware %s%s, %u bytes behind a header of %u%s; its memory shared from %x on\n", image.version,
		    image.release ? "" : " (not a release)", image.body_size, image.header_size,
		    image.post_quantum ? " with post-quantum signatures" : "", image.shared);
	}
	return why;
}

/* the trusted service's state has to be `want`; `what` says when */
static const char *
state_is(enum aoc_ask ask, uint32_t want, const char *what)
{
	uint32_t state = 0;
	const char *why = lga_aoc_hw_ask(ask, &state);

	if (why == NULL) {
		say("lga_aoc: %s: state %u (0 empty, 1 checked, 2 running)\n", what, state);
		why = state == want ? NULL : "not the state it should be in";
	}
	return why;
}

/* the firmware's own tables: its version, and the services that can be used */
static const char *
read_services(const struct aoc_ipc *shared)
{
	struct aoc_ipc m = { shared->at, AOC_SHARED_END - image.shared };
	const char *why = aoc_ipc_control(&m, &control);
	uint32_t left_out = 0;

	service_count = 0;
	if (why != NULL) {
		return why;
	}
	for (uint32_t i = 0; i < control.services; i++) {
		struct aoc_service *s = &services[service_count];

		why = aoc_ipc_service(&m, &control, i, s);
		if (why != NULL) {
			say("lga_aoc: service %u %s: %s\n", i, s->name, why);
			left_out++;
			continue;
		}
		say("lga_aoc: service %u %s: %s, bells %u/%u, from it %u x %u, to it %u x %u\n", i, s->name,
		    s->ring ? "a ring" : "a queue", s->bell_out, s->bell_in, s->from.slots, s->from.size, s->to.slots, s->to.size);
		service_count++;
	}
	lck_mtx_lock(&about_lock);
	about.firmware = control.firmware;
	about.hardware = control.hardware;
	memcpy(about.firmware_name, control.name, sizeof(about.firmware_name));
	about.clock_offset = control.clock_offset;
	about.services = service_count;
	lck_mtx_unlock(&about_lock);
	say("lga_aoc: THE ALWAYS-ON CORE RUNS: %s, firmware %x, hardware %x, %u services, %u left out\n", control.name,
	    control.firmware, control.hardware, service_count, left_out);
	return service_count != 0 ? NULL : "none of its services can be used";
}

static const char *
wait_online(const struct aoc_ipc *shared)
{
	for (uint32_t waited = 0; !aoc_ipc_runs(shared); waited += 10) {
		if (waited >= ONLINE_WAIT_MS) {
			/* what it left behind is all there is to go by */
			say("lga_aoc: silent for %u ms; the shared memory starts with %x %x %x %x, a dump %s\n", waited, aoc_ipc_get(shared, 0),
			    aoc_ipc_get(shared, 4), aoc_ipc_get(shared, 8), aoc_ipc_get(shared, 12),
			    aoc_crash_written(shared, AOC_CRASH_AT - image.shared) ? "is there" : "is not");
			lga_aoc_hw_say();
			return "it was told to start and never said anything";
		}
		(void)lga_aoc_bells_wait(10);
	}
	return NULL;
}

/* from an empty AoC to one that runs. *begun: something was given to it, and has to be taken back */
static const char *
start_it(bool *begun)
{
	const struct aoc_ipc *shared;
	const char *why = lga_aoc_hw_supplies(may_power);

	why = why != NULL ? why : read_image();
	/* one that runs already, or has an image from before: its memory is not written over */
	why = why != NULL ? why : state_is(AOC_ASK_STATE, AOC_EMPTY, "before");
	why = why != NULL ? why : lga_aoc_hw_place(&image);
	if (why != NULL) {
		lga_aoc_hw_image_free();
		return why;
	}
	shared = lga_aoc_hw_shared();
	lga_aoc_hw_release();
	lga_aoc_bells_open();
	why = lga_aoc_hw_check(&image);
	lga_aoc_hw_image_free();
	*begun = true;
	if (why != NULL) {
		return why;
	}
	say("lga_aoc: the security processor found the firmware good\n");
	aoc_params_write(shared->at, lga_aoc_hw_seed());
	AOC_ORDER();
	now_runs(true);
	why = state_is(AOC_ASK_START, AOC_RUNNING, "started");
	why = why != NULL ? why : wait_online(shared);
	return why != NULL ? why : read_services(shared);
}

/* shut down and let go, whatever state it is in */
static const char *
take_down(void)
{
	uint32_t state = 0;
	const char *why = lga_aoc_hw_ask(AOC_ASK_STATE, &state);

	aoc_ipc_put(lga_aoc_hw_shared(), 0, 0);
	if (why == NULL && state == AOC_RUNNING) {
		why = state_is(AOC_ASK_SHUTDOWN, AOC_LOADED, "shut down");
		state = AOC_LOADED;
	}
	if (why == NULL && state == AOC_LOADED) {
		why = lga_aoc_hw_ask(AOC_ASK_UNLOAD, &state);
	}
	lga_aoc_bells_close();
	if (why == NULL) {
		now_runs(false);                        /* only now are its pads surely nobody's */
	}
	return why;
}

/* the firmware runs: bells passed on until something is wrong with it, which is what comes back */
static const char *
serve(const struct aoc_ipc *shared)
{
	const char *why = NULL;

	if (lga_aoc_may_be_used()) {
		lga_aoc_ports_online(shared, services, service_count);
	}
	while (why == NULL) {
		uint32_t bells = lga_aoc_bells_wait(LOOK_MS);

		if ((bells & (1u << AOC_BELL_CRASH)) != 0) {
			why = "it says that it has crashed";
		} else if (!aoc_ipc_runs(shared)) {
			why = "its shared memory is gone";
		} else if (in_trouble()) {
			why = trouble;
		} else {
			lga_aoc_ports_serve(bells);
		}
	}
	lga_aoc_ports_offline();
	return why;
}

static void
say_crash(const struct aoc_ipc *shared, const char *why)
{
	char text[AOC_CRASH_TEXT];
	uint32_t at = AOC_CRASH_AT - image.shared;

	for (uint32_t waited = 0; !aoc_crash_written(shared, at) && waited < DUMP_WAIT_MS; waited += 100) {
		delay_for_interval(100, NSEC_PER_MSEC);
	}
	aoc_crash_text(shared, at, text);
	lck_mtx_lock(&about_lock);
	about.crashes++;
	lck_mtx_unlock(&about_lock);
	say("lga_aoc: THE ALWAYS-ON CORE IS GONE: %s; its own words: %s\n", why, text[0] != 0 ? text : "none");
}

static void
run(void)
{
	const char *why;
	bool begun;

	say("lga_aoc: lga_aoc=%u: the Pixel 10's always-on core (docs/pixel10-aoc.md)\n", step);
	if (!lga_board_is_phone()) {
		say("lga_aoc: this is not the phone: nothing is done\n");
		return;
	}
	why = lga_aoc_hw_powered();
	why = why != NULL ? why : lga_aoc_hw_map();
	if (why == NULL) {
		lga_aoc_hw_say();
	}
	if (why == NULL && step < LGA_AOC_STEP_START) {
		why = lga_aoc_hw_supplies(false);
		say("lga_aoc: step 4 would%s%s\n", why == NULL ? " find what it needs" : " stop: ", why == NULL ? "" : why);
		why = step >= LGA_AOC_STEP_ASK ? state_is(AOC_ASK_STATE, AOC_EMPTY, "asked") : NULL;
		if (step >= LGA_AOC_STEP_IMAGE && why == NULL) {
			why = read_image();
			lga_aoc_hw_image_free();
		}
	}
	for (uint32_t left = restarts; why == NULL && step >= LGA_AOC_STEP_START; left--) {
		begun = false;
		why = start_it(&begun);
		if (why == NULL) {
			why = serve(lga_aoc_hw_shared());
			say_crash(lga_aoc_hw_shared(), why);
			why = left == 0 ? "it is not started again (lga_aoc_restart=)" : NULL;
		}
		if (begun) {
			const char *stuck = take_down();

			say("lga_aoc: taken down: %s\n", stuck != NULL ? stuck : "it is empty");
			why = stuck != NULL ? stuck : why;
		}
	}
	say("lga_aoc: lga_aoc=%u is over%s%s\n", step, why != NULL ? ": " : "", why != NULL ? why : "");
}

static void
runs_on(__unused void *parameter, __unused wait_result_t result)
{
	run();
	thread_terminate(current_thread());
}

static void
start(__unused thread_call_param_t a, __unused thread_call_param_t b)
{
	thread_t thread;

	if (kernel_thread_start(runs_on, NULL, &thread) != KERN_SUCCESS) {
		say("lga_aoc: no thread: nothing started\n");
		return;
	}
	thread_set_thread_name(thread, "lga-aoc");
	thread_deallocate(thread);
}

__startup_func
static void
lga_aoc_init(void)
{
	static thread_call_t start_call;
	uint32_t power = 0;
	uint64_t deadline;

	if (!PE_parse_boot_argn("lga_aoc", &step, sizeof(step)) || step == 0) {
		step = 0;
		return;
	}
	if (step > LGA_AOC_STEP_USE) {
		say("lga_aoc: no step %u: nothing started\n", step);
		step = 0;
		return;
	}
	PE_parse_boot_argn("lga_aoc_power", &power, sizeof(power));
	may_power = power == 1;
	PE_parse_boot_argn("lga_aoc_restart", &restarts, sizeof(restarts));
	start_call = thread_call_allocate(start, NULL);
	if (start_call == NULL) {
		say("lga_aoc: no call to start from: nothing started\n");
		step = 0;
		return;
	}
	clock_interval_to_deadline(START_WAIT_MS, NSEC_PER_MSEC, &deadline);
	thread_call_enter_delayed(start_call, deadline);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, lga_aoc_init);
