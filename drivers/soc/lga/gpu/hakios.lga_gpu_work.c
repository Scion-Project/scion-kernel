/*
 * The Pixel 10's GPU given memory and work, once its firmware runs and answers (hakios.lga_gpu_boot.c). What is done,
 * in which order, and what has to be seen before the next step are plain C beside this file and run on a computer
 * (hakios.lga_gpu_work.h, tools/lga-gpu-work-test.sh); here are the clock, a register read and what is said.
 *
 *   lga_gpu=7   page tables made for an address space, a buffer mapped, found, forgotten by the GPU and taken back
 *   lga_gpu=8   ... two queues, and four empty jobs that wait for each other across them
 *   lga_gpu=9   ... the firmware stopped and started again, as after a hang nothing else helped, and the jobs again
 *
 *   lga_gpu=10  ... and a shader: eight bytes stored by the GPU itself, and looked at (hakios.lga_gpu_compute.h)
 *
 * Nothing is drawn. Up to 9 no engine of the GPU runs: an empty job is read, ordered and reported by the firmware.
 *
 * Sources: hakios.lga_gpu_work.h's. This code has not run on a phone.
 */

#include <stdint.h>
#include <kern/clock.h>
#include <mach/mach_types.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.lga_gpu.h"
#include "hakios.lga_gpu_compute.h"
#include "hakios.lga_gpu_work.h"

static struct lga_gpu_work work;
static struct lga_gpu_compute compute;

static uint64_t
reg64(void *ctx __unused, uint32_t off)
{
	return hakios_lga_gpu_reg64(off);
}

static uint64_t
now_ms(void *ctx __unused)
{
	uint64_t ns = 0;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / NSEC_PER_MSEC;
}

static void
nap(void *ctx __unused)
{
	hakios_lga_gpu_nap();
}

static void
heard(void *ctx __unused, const struct pvr_fwmsg *m)
{
	const uint32_t type = pvr_fwmsg_field(m, PVR71_CMD_TYPE);

	if (type == PVR71_MSG_RESET) {
		say("lga_gpu: the firmware reset context %u, job %u: %s (%u), flags %x, MMU %x%08x\n", pvr_fwmsg_field(m, PVR71_MR_CONTEXT),
		    pvr_fwmsg_field(m, PVR71_MR_JOB), pvr_fwmsg_reason(pvr_fwmsg_field(m, PVR71_MR_REASON)),
		    pvr_fwmsg_field(m, PVR71_MR_REASON), pvr_fwmsg_field(m, PVR71_MR_FLAGS),
		    pvr_fwmsg_field(m, PVR71_MR_MMU + 4), pvr_fwmsg_field(m, PVR71_MR_MMU));
	} else if (type != PVR71_MSG_STATS) {
		say("lga_gpu: a message from the firmware, type %x: %x %x\n", type, pvr_fwmsg_field(m, PVR71_CMD_DATA),
		    pvr_fwmsg_field(m, PVR71_CMD_DATA + 4));
	}
}

static const struct lga_gpu_work_hw *
work_hw(const struct lga_gpu_boot_hw *boot)
{
	static struct lga_gpu_work_hw hw;

	hw = (struct lga_gpu_work_hw){ boot, reg64, now_ms, nap, heard };
	return &hw;
}

static bool
said(const char *what, const char *why)
{
	if (why != NULL) {
		say("lga_gpu: %s: FAILED: %s (messages %u, jobs given up %u, state %u)\n", what, why, work.heard, work.failed,
		    work.recovery.health);
		return false;
	}
	return true;
}

void
hakios_lga_gpu_work(uint32_t mode, const struct lga_gpu_boot_hw *hw, struct lga_gpu_boot_state *boot)
{
	const char *why = lga_gpu_work_memory(&work, work_hw(hw), boot);

	for (uint32_t i = 0; i < PVR_MMU_RANGES; i++) {
		say("lga_gpu: page size register %u: %llx\n", i, (unsigned long long)work.ranges[i]);
	}
	if (!said("memory", why)) {
		return;
	}
	say("lga_gpu: page tables work as far as this side can see: pages of %u KiB, %u KiB of tables, forgotten in %u ms\n",
	    1u << (work.vm.shift[PVR_HEAP_GENERAL] - 10), work.pool.taken * 4, work.forget_ms);
	if (mode < 8 || !said("queues", lga_gpu_work_queues(&work))) {
		return;
	}
	say("lga_gpu: four empty jobs went through two queues in order, in %u ms; interrupts from the GPU so far: %u\n",
	    work.jobs_ms, hakios_lga_gpu_irqs());
	if (mode < 9 || !said("restart", lga_gpu_work_restart(&work))) {
		return;
	}
	say("lga_gpu: the firmware was stopped and started again (generation %u), and the jobs went through in %u ms\n",
	    work.recovery.generation, work.jobs_ms);
	if (mode < 10) {
		return;
	}
	if (!said("shader", lga_gpu_compute_run(&work, &compute))) {
		say("lga_gpu: at the shader's target: %08x%08x after %u ms\n", compute.found[1], compute.found[0], compute.ms);
		return;
	}
	say("lga_gpu: the GPU ran a shader: %08x%08x stored where it was told, in %u ms\n", compute.found[1], compute.found[0],
	    compute.ms);
}
