/*
 * The Pixel 10's GPU given memory and work, once its firmware runs and answers (hakios.lga_gpu_boot.c). What is done,
 * in which order, and what has to be seen before the next step are plain C beside this file and run on a computer
 * (hakios.lga_gpu_work.h, tools/lga-gpu-work-test.sh); here are the clock, a register read and what is said.
 *
 *   lga_gpu=7   page tables made for an address space, a buffer mapped, found, forgotten by the GPU and taken back
 *   lga_gpu=8   ... two queues, and four empty jobs that wait for each other across them
 *   lga_gpu=9   ... the firmware stopped and started again, as after a hang nothing else helped, and the jobs again
 *   lga_gpu=10  ... and a shader: eight bytes stored by the GPU itself, and looked at (hakios.lga_gpu_compute.h)
 *   lga_gpu=11  ... and a picture: a triangle into memory, and every pixel looked at (hakios.lga_gpu_draw.h)
 *   lga_gpu=12  ... and the same into the frame the panel showed first, many times over, and that shown
 *   lga_gpu=13  7 and 8, and then programs may draw (hakios.lga_gpu_device.c). None of the trials in between
 *
 * Up to 9 no engine of the GPU runs: an empty job is read, ordered and reported by the firmware.
 *
 * Sources: hakios.lga_gpu_work.h's. This code has not run on a phone.
 */

#include <stdint.h>
#include <kern/clock.h>
#include <mach/mach_types.h>
#include <machine/machine_routines.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.disp_core.h"
#include "hakios.lga_dpu.h"
#include "hakios.lga_gpu.h"
#include "hakios.lga_gpu_compute.h"
#include "hakios.lga_gpu_device.h"
#include "hakios.lga_gpu_draw.h"
#include "hakios.lga_gpu_work.h"

#define FRAME_PICTURES          240u            /* two seconds of the panel's fastest rate */

static struct lga_gpu_work work;
static struct lga_gpu_compute compute;
static struct lga_gpu_draw drawing;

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
	hakios_lga_gpu_sleep(1);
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

/* -- pictures -- */

/* false: it went wrong, and `drawing` is not to be used again */
static bool
draw(const char *what, struct lga_gpu_draw_to to)
{
	struct pvr_client_memory *handles = hakios_lga_gpu_handles();
	const struct pvr_triangle_seen *seen = &drawing.seen;
	const bool fine = said(what, handles == NULL ? "no memory for a list of it" :
	    lga_gpu_draw_run(&work, &drawing, &hakios_lga_gpu_pages, handles, to));

	if (handles != NULL) {
		say("lga_gpu: %s: %u pixels of the triangle, %u of the ground, %u of neither; the first wrong one %08x at %u, %u; %u ms%s\n", what,
		    seen->orange, seen->blue, seen->other, seen->found, seen->x, seen->y, drawing.ms,
		    drawing.late ? "; it was in the GPU's cache until that was written back" : "");
	}
	return fine;
}

static uint32_t
frame_read(void *ctx, uint32_t at)
{
	return ((volatile uint32_t *)ctx)[at];
}

static void
draw_frame(void)
{
	struct hakios_lga_frame f;
	vm_offset_t va, size;

	if (!hakios_lga_dpu_frame(&f)) {
		say("lga_gpu: no frame of the display's to draw into\n");
		return;
	}
	size = (vm_offset_t)f.rowbytes * f.height;
	va = ml_io_map((vm_offset_t)f.phys, size);
	if (va == 0) {
		say("lga_gpu: no mapping of the display's frame\n");
		return;
	}
	/* whoever writes to the screen meanwhile is found among the wrong pixels: what counts is what the panel shows */
	(void)draw("a triangle on the display", (struct lga_gpu_draw_to){ .pa = f.phys, .width = f.width, .height = f.height,
	    .stride = f.rowbytes / 4, .read = frame_read, .ctx = (void *)va, .pictures = FRAME_PICTURES });
	say("lga_gpu: %u pictures of %ux%u in %u ms; shown: %d\n", FRAME_PICTURES, f.width, f.height, drawing.ms,
	    hakios_disp_present(f.phys, f.rowbytes));
}

/* -- */

/* a shader, a picture into memory, a picture on the display */
static void
trials(uint32_t mode)
{
	if (!said("shader", lga_gpu_compute_run(&work, &compute))) {
		say("lga_gpu: at the shader's target: %08x%08x after %u ms\n", compute.found[1], compute.found[0], compute.ms);
		return;
	}
	say("lga_gpu: the GPU ran a shader: %08x%08x stored where it was told, in %u ms\n", compute.found[1], compute.found[0],
	    compute.ms);
	if (mode < 11 || !draw("a triangle in memory", (struct lga_gpu_draw_to){ .pa = 0 }) || mode < 12) {
		return;
	}
	draw_frame();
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
	if (mode >= 13) {
		hakios_lga_gpu_survey();
		say("lga_gpu: programs may draw with the GPU\n");
		hakios_lga_gpu_device(&work);
	}
	if (mode < 9 || !said("restart", lga_gpu_work_restart(&work))) {
		return;
	}
	say("lga_gpu: the firmware was stopped and started again (generation %u), and the jobs went through in %u ms\n",
	    work.recovery.generation, work.jobs_ms);
	if (mode >= 10) {
		trials(mode);
	}
}
