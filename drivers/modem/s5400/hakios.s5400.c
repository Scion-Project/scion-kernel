// SPDX-License-Identifier: MIT-0
/*
 * The Pixel 10's modem (frankel: Samsung's S5400, a chip of its own on the Tensor G5's first PCIe port, with its own processor
 * and its own signed firmware, which it checks itself): the steps, the thread, what happens when it crashes.
 *
 *   s5400=1   a look: the power states of the parts its lines are in, and what it says on its lines. Nothing switched
 *   s5400=2   ... everything a start needs, read from the phone itself and checked: its image, its radio's configuration, its
 *             NV files, the boot loader's tree. The three pieces of memory it shares with the phone are free, and mapped
 *   s5400=3   ... ITS POWER, its ROM on the PCIe link; then off again
 *   s5400=4   ... its boot loader given to its ROM; then off again
 *   s5400=5   ... the rest of its image and the phone's NV files, up to "ready for messages"; then off again
 *   s5400=6   ... kept: its messages answered, its files served from memory, started again after a crash. Its radio off
 *   s5400=7   ... the GPS chip's firmware given to it (hakios.s5400_gnss.c; then drivers/gnss/kepler can talk to the chip)
 *   s5400=8   ... the telephone: SIM, network, signal, a data context (hakios.s5400_radio.c)
 *   s5400_power=1   without it steps 3 to 8 end where 2 does: they switch the modem on
 *   s5400_radio=1   without it step 8 is step 7: the radio may transmit
 *   others: hakios.s5400_radio.c (s5400_sim, s5400_apn, s5400_kb, s5400_route, s5400_user), hakios.s5400_link.c (s5400_sleep),
 *   hakios.s5400_files.c (s5400_hwid)
 * Off by default. It needs lga_cpm=3 and lga_gpio=2, and the phone's storage. Its PCIe port it asks for itself (not lga_pcie=).
 *
 * NOTHING OF THE PHONE'S IS CHANGED. Its partitions are only read (hakios.s5400_files.c), and what the modem writes to its files
 * stays in memory (hakios.modem_store.h). What tells one phone from another is passed from where the boot loader has it to
 * where the modem looks for it as it is; it is not read, not logged, and nothing is put in its place when it is missing: then
 * the modem is not started. NO EMERGENCY CALL can be made with this.
 *
 * Compiled; run on a computer with a simulated modem (tools/modem/s5400-test.sh). Not run on a phone: docs/pixel10-modem.md
 * has the first runs, step by step.
 */
#include <kern/clock.h>
#include <kern/startup.h>
#include <kern/thread.h>
#include <kern/thread_call.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.cell_info.h"
#include "hakios.lga_board.h"
#include "hakios.s5400_internal.h"

#define START_WAIT_MS           3000            /* after the CPM's, the pads' and the ports' own start */
#define STARTS_MOST             4               /* the first, and after a crash */
#define AGAIN_MS                2000
#define IDLE_POLL_MS            10
#define BUSY_POLL_MS            1
#define SAY_MS                  60000
#define OVER                    100             /* added to the state */

struct s5400 s5400;

/* a start from "off" to where the step wants it */
static const char *
start_once(void)
{
	const char *why = s5400_power_on();

	s5400.state = 3;
	if (why != NULL) {
		return why;
	}
	if (!s5400.plan.image) {
		s5400_wait(S5400_ROM_MS);
		return s5400_link_up(1);
	}
	s5400.state = 4;
	if ((why = s5400_rom()) != NULL || !s5400.plan.load) {
		return why;
	}
	s5400.state = 5;
	return (why = s5400_download()) != NULL ? why : s5400_ready();
}

/* it is online: until it is gone */
static const char *
serve(void)
{
	uint64_t next_say = s5400_ms() + SAY_MS;
	const char *why = NULL;

	s5400.state = s5400.step;
	s5400_radio_start();
	s5400_gnss_start();
	while (why == NULL) {
		bool any = false;
		uint64_t now = s5400_ms();

		/* (the queues are this side's memory: they can be looked at and filled while the link sleeps) */
		if ((why = s5400_receive(&any)) == NULL) {
			any |= s5400_radio_says(now);
			s5400_gnss_goes_on(now);
			why = s5400_awake(any);
		}
		if (now >= next_say) {
			next_say = now + SAY_MS;
			s5400_link_say();
		}
		s5400_wait(any ? BUSY_POLL_MS : IDLE_POLL_MS);
	}
	return why;
}

static bool
may_power(void)
{
	uint32_t allowed = 0;

	if (!s5400.plan.power) {
		return false;
	}
	if (!PE_parse_boot_argn("s5400_power", &allowed, sizeof(allowed)) || allowed != 1) {
		say("s5400: step %u switches the modem on: not without s5400_power=1\n", s5400.step);
		return false;
	}
	return true;
}

static void
run(void)
{
	const char *why = NULL;

	say("s5400: s5400=%u: the Pixel 10's modem (docs/pixel10-modem.md)\n", s5400.step);
	if (!lga_board_is_phone()) {
		say("s5400: this is not the phone: nothing is done\n");
		return;
	}
	s5400_radio_device();
	s5400_look();
	s5400.state = 1;
	if (s5400.plan.files) {
		why = s5400_memory();
		why = why != NULL ? why : s5400_files_read();
		why = why != NULL ? why : s5400_link_make();
		s5400.state = 2;
	}
	if (why == NULL && may_power() && (why = s5400_lines_take()) == NULL) {
		do {
			if (s5400.crashes != 0) {
				s5400_wait(AGAIN_MS);
			}
			why = start_once();
			if (why == NULL && s5400.plan.stay) {
				why = serve();
			}
			if (why != NULL) {
				s5400.crashes++;
				say("s5400: THE MODEM IS GONE (%u of %u): %s\n", s5400.crashes, STARTS_MOST, why);
				s5400_link_say();
			}
			s5400_radio_stop();
			s5400_off();
		} while (s5400.plan.stay && s5400.crashes < STARTS_MOST);
	}
	say("s5400: s5400=%u is over at step %u%s%s: nothing of it has power\n", s5400.step, s5400.state, why != NULL ? ": " : "",
	    why != NULL ? why : "");
	s5400.state += OVER;
}

static void
runs(__unused void *parameter, __unused wait_result_t result)
{
	run();
	thread_terminate(current_thread());
}

/* a thread of its own: it stays as long as the modem runs */
static void
start(__unused thread_call_param_t a, __unused thread_call_param_t b)
{
	thread_t thread;

	if (kernel_thread_start(runs, NULL, &thread) != KERN_SUCCESS) {
		say("s5400: no thread: nothing started\n");
		return;
	}
	thread_set_thread_name(thread, "s5400");
	thread_deallocate(thread);
}

static void
view(struct cell_view *v)
{
	s5400_radio_view(v);
	v->stage = s5400.step;
	v->state = s5400.state;
}

__startup_func
static void
s5400_init(void)
{
	static thread_call_t start_call;
	uint64_t deadline;

	if (!PE_parse_boot_argn("s5400", &s5400.step, sizeof(s5400.step)) || s5400.step == 0) {
		return;
	}
	if (!s5400_plan(s5400.step, &s5400.plan)) {
		say("s5400: no step %u: nothing started\n", s5400.step);
		return;
	}
	start_call = thread_call_allocate(start, NULL);
	if (start_call == NULL) {
		say("s5400: no call to start from: nothing started\n");
		return;
	}
	hakios_cell_info_from(view);
	clock_interval_to_deadline(START_WAIT_MS, NSEC_PER_MSEC, &deadline);
	thread_call_enter_delayed(start_call, deadline);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, s5400_init);
