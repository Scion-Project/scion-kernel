/*
 * The Pixel 10's GPU, first step: its subsystem powered, the core's power gate opened, the clock checked, and the
 * core asked what it is. The GPU is an Imagination PowerVR DXT-48-1536, not a Mali: none of the Galaxy S9's GPU
 * driver applies, and this is the bottom of a driver of its own. The order of the steps is plain C beside this file
 * (hakios.lga_gpu_seq.h) and what a PowerVR core says of itself is in drivers/gpu/pvr/hakios.pvr_core.h; both run on
 * a computer against a model (tools/lga-gpu-test.sh). The subsystem's power is asked of hakios.lga_cpm.c, so
 * lga_cpm=3 has to be there too.
 *
 *   lga_gpu=1   a look: the state of the GPU's subsystem as the CPM gives it. Nothing switched, nothing in the
 *               subsystem touched
 *   lga_gpu=2   ... the GPU powered, its identity said (71.2.2448.1212 is expected), eighteen of its status
 *               registers said, its timer read twice a millisecond apart to see that its clock runs, and the GPU
 *               powered off again
 *   lga_gpu=3   ... and the GPU's service inside Trusty asked whether it is there (hakios.lga_gpu_ta.h over
 *               hakios.trusty.c's link, so trusty=2 has to be there too). The question changes nothing: no
 *               firmware is handed over and the core is not started
 * Nothing is touched without lga_gpu=. Nothing inside the subsystem is mapped for reading before the CPM has said
 * the subsystem is on.
 *
 * What this is not yet: the GPU's firmware handed to that service and started, its MMU, the command queues, and
 * everything Metal needs above them. Those come as their own steps.
 *
 * Sources: hakios.lga_gpu_seq.h and hakios.pvr_core.h say where their facts are from; the addresses are the phone's
 * stock device tree (Google's factory image CP3A.261005.005). The same steps passed on a Pixel 10 Pro in the port
 * this follows; this code has not run on a phone.
 */

#include <stdint.h>
#include <kern/clock.h>
#include <kern/startup.h>
#include <kern/thread_call.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.cpm_msg.h"
#include "hakios.lga_cpm.h"
#include "hakios.lga_gpu_seq.h"
#include "hakios.lga_gpu_ta.h"
#include "hakios.trusty.h"

#define START_WAIT_MS           800             /* after the CPM's own start */
#define CLOCK_GAP_US            1000
#define CONTROL_SIZE            0x1000
#define PFSM_SIZE               0x1000

static vm_offset_t spaces[3];                   /* by enum lga_gpu_space */
static thread_call_t start_call;
static uint32_t mode;

static uint32_t
gpu_rd(void *ctx __unused, enum lga_gpu_space space, uint32_t off)
{
	return *(volatile uint32_t *)(spaces[space] + off);
}

static void
gpu_wr(void *ctx __unused, enum lga_gpu_space space, uint32_t off, uint32_t v)
{
	*(volatile uint32_t *)(spaces[space] + off) = v;
}

static const char *
gpu_power(void *ctx __unused, bool on)
{
	return hakios_lga_cpm_power_set(CPM_SS_GPU, on);
}

static void
gpu_wait(void *ctx __unused, uint32_t us)
{
	delay((int)us);
}

static const struct lga_gpu_hw hw = { gpu_rd, gpu_wr, gpu_power, gpu_wait, NULL };

static void
survey(void)
{
	struct pvr_io io = lga_gpu_core_io(&hw);
	uint64_t ticks = 0;
	const char *why;
	for (size_t i = 0; i < PVR_SURVEY_REGS; i++) {
		const struct pvr_reg *r = &pvr_survey[i];
		if (r->wide) {
			say("lga_gpu: %s +%x: %llx\n", r->name, r->off, (unsigned long long)pvr_rd64(&io, r->off));
		} else {
			say("lga_gpu: %s +%x: %x\n", r->name, r->off, io.rd32(io.ctx, r->off));
		}
	}
	why = pvr_clock_ticks(&io, CLOCK_GAP_US, &ticks);
	if (why != NULL) {
		say("lga_gpu: %s\n", why);
	} else if (ticks == 0) {
		say("lga_gpu: the core's timer stood still for %u us: it has no clock\n", CLOCK_GAP_US);
	} else {
		say("lga_gpu: the core's clock runs: its timer moved %llu in %u us\n", (unsigned long long)ticks, CLOCK_GAP_US);
	}
}

/* The GPU's service in Trusty asked whether it is there. */
static void
service(void)
{
	struct trusty_chan *chan = NULL;
	uint8_t req[LGA_GPU_TA_REQ_LEN], rsp[LGA_GPU_TA_RSP_LEN];
	uint32_t len = 0, result = 0;
	const char *why = hakios_trusty_open(LGA_GPU_TA_PORT, &chan);
	lga_gpu_ta_ping(req);
	if (why == NULL) {
		why = hakios_trusty_send(chan, req, sizeof(req));
	}
	if (why == NULL) {
		why = hakios_trusty_recv(chan, rsp, sizeof(rsp), &len, LGA_GPU_TA_ANSWER_MS);
	}
	if (why == NULL) {
		why = lga_gpu_ta_answer(LGA_GPU_TA_PING, rsp, len, &result);
	}
	if (why != NULL) {
		say("lga_gpu: the GPU's service in Trusty: %s\n", why);
	} else if (result != 0) {
		say("lga_gpu: the GPU's service in Trusty is there and refused the question: result %u\n", result);
	} else {
		say("lga_gpu: the GPU's service in Trusty is there and answers\n");
	}
}

static void
start(thread_call_param_t p0 __unused, thread_call_param_t p1 __unused)
{
	struct lga_gpu_state s = { 0 };
	uint32_t state = 0;
	const char *why = hakios_lga_cpm_power_get(CPM_SS_GPU, &state);
	if (why != NULL) {
		say("lga_gpu: the CPM: %s: nothing switched\n", why);
		return;
	}
	say("lga_gpu: the GPU's subsystem (%u) is in state %u\n", CPM_SS_GPU, state);
	if (mode < 2) {
		return;
	}
	why = lga_gpu_power_on(&hw, &s);
	if (why != NULL) {
		say("lga_gpu: %s (gate %x, clock state %x, identity %llx)\n", why, s.control, s.pfsm, (unsigned long long)s.id);
		return;
	}
	say("lga_gpu: %s: %u.%u.%u.%u (gate %x, clock state %x)\n", s.core->name, s.core->bvnc.branch, s.core->bvnc.version,
	    s.core->bvnc.config, s.core->bvnc.core, s.control, s.pfsm);
	survey();
	why = lga_gpu_power_off(&hw, &s);
	say("lga_gpu: %s\n", why != NULL ? why : "powered off again");
	if (mode >= 3) {
		service();
	}
}

__startup_func
static void
lga_gpu_init(void)
{
	static const struct { uint64_t pa; uint32_t size; } map[3] = {
		[LGA_GPU_CONTROL] = { LGA_GPU_CONTROL_PA, CONTROL_SIZE },
		[LGA_GPU_PFSM] = { LGA_GPU_PFSM_PA, PFSM_SIZE },
		[LGA_GPU_RGX] = { LGA_GPU_RGX_PA, PVR_SURVEY_BYTES },
	};
	uint64_t deadline;
	if (!PE_parse_boot_argn("lga_gpu", &mode, sizeof(mode)) || mode == 0) {
		return;
	}
	start_call = thread_call_allocate(start, NULL);
	for (unsigned i = 0; i < 3; i++) {
		spaces[i] = ml_io_map((vm_offset_t)map[i].pa, map[i].size);        /* mapped, not touched */
		if (spaces[i] == 0 || start_call == NULL) {
			say("lga_gpu: no mapping of the GPU's registers, or no call to start from: nothing started\n");
			mode = 0;
			return;
		}
	}
	clock_interval_to_deadline(START_WAIT_MS, NSEC_PER_MSEC, &deadline);
	thread_call_enter_delayed(start_call, deadline);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, lga_gpu_init);
