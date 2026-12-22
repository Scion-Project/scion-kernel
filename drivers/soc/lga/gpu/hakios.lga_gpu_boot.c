/*
 * The Pixel 10's GPU firmware started and asked how it is, once hakios.lga_gpu_service.c has handed it over. The
 * order, the waits and what is done when something fails are plain C beside this file and run on a computer
 * (hakios.lga_gpu_boot.h, tools/lga-gpu-boot-test.sh); here are the memory, the monitor's call and what is said.
 *
 *   lga_gpu=5   the memory the firmware and this kernel share laid out, the core powered, the firmware started
 *   lga_gpu=6   ... and two commands sent to it: the stock driver's "are you there", and one that changes nothing
 *               and has to come back executed
 *   lga_gpu=7.. and on to hakios.lga_gpu_work.c
 *
 * The shared memory is the 30 MiB after the firmware's private 2 MiB in the same reserved range (gpu_fw in the
 * device tree), which the boot loader keeps out of the kernel's memory. It is mapped uncached, as the firmware uses it.
 *
 * After this the core stays on with its firmware running until the phone restarts, and after a minute without work
 * it asks to be switched off, which is not answered yet. A step for a test of a few minutes, not for a phone in use.
 *
 * Sources: hakios.lga_gpu_boot.h's. This code has not run on a phone.
 */

#include <stdint.h>
#include <mach/mach_types.h>
#include <machine/machine_routines.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.lga_gpu.h"
#include "hakios.lga_gpu_boot.h"

static vm_offset_t shared;                      /* where the range's PVR71_MAIN_HEAP is mapped */

static void
shared_wr(void *ctx __unused, uint32_t off, uint32_t v)
{
	*(volatile uint32_t *)(shared + (off - PVR71_MAIN_HEAP)) = v;
}

static uint32_t
shared_rd(void *ctx __unused, uint32_t off)
{
	return *(volatile uint32_t *)(shared + (off - PVR71_MAIN_HEAP));
}

static const char *
core_power(void *ctx __unused, bool on)
{
	const char *why;

	if (!on) {
		hakios_lga_gpu_irq(false);              /* its handler reads the core */
		return hakios_lga_gpu_power(false);
	}
	why = hakios_lga_gpu_power(true);
	if (why == NULL) {
		hakios_lga_gpu_irq(true);
	}
	return why;
}

static void
ring(void *ctx __unused)
{
	hakios_lga_gpu_ring();
}

static void
flush(void *ctx __unused)
{
	__asm__ volatile ("dsb sy" ::: "memory");
}

static void
wait_ms(void *ctx __unused, uint32_t ms)
{
	IOSleep(ms);
}

/* The only call to the monitor made here; its function is a constant, and `what` one of two. */
static uint32_t
monitor(uint64_t what)
{
	register uint64_t x0 __asm__ ("x0") = LGA_GPU_SMC;
	register uint64_t x1 __asm__ ("x1") = what;
	register uint64_t x2 __asm__ ("x2") = 0;
	register uint64_t x3 __asm__ ("x3") = 0;
	const boolean_t were = ml_set_interrupts_enabled(FALSE);
	__asm__ volatile ("dsb sy\n\tsmc #0"
	    : "+r" (x0), "+r" (x1), "+r" (x2), "+r" (x3) :
	    : "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory", "cc");
	ml_set_interrupts_enabled(were);
	return (uint32_t)x0;
}

static uint32_t
monitor_start(void *ctx __unused)
{
	return monitor(LGA_GPU_SMC_START);
}

static uint32_t
monitor_stop(void *ctx __unused)
{
	return monitor(LGA_GPU_SMC_STOP);
}

static const struct lga_gpu_boot_hw hw = {
	{ shared_wr, shared_rd, NULL }, core_power, monitor_start, ring, flush, wait_ms, monitor_stop,
};

void
hakios_lga_gpu_boot(uint32_t mode)
{
	static struct lga_gpu_boot_state s;
	const char *why;
	shared = ml_io_map((vm_offset_t)(LGA_GPU_FW_PA + PVR71_MAIN_HEAP), PVR71_RAW_SIZE - PVR71_MAIN_HEAP);
	if (shared == 0) {
		say("lga_gpu: no mapping of the memory shared with the firmware: nothing started\n");
		return;
	}
	why = lga_gpu_boot_start(&hw, &s);
	if (why != NULL) {
		say("lga_gpu: %s (the monitor's answer %x)\n", why, s.refused);
		return;
	}
	say("lga_gpu: the GPU's firmware runs: started after %u ms, active after %d ms more\n", s.started_ms, (int)s.active_ms);
	if (mode >= 6) {
		why = lga_gpu_boot_health(&hw, &s);
		if (why != NULL) {
			say("lga_gpu: %s\n", why);
		} else {
			say("lga_gpu: the firmware answers: a command taken in %u ms and executed in %u ms\n", s.taken_ms, s.executed_ms);
		}
	}
	if (s.trouble != 0) {
		say("lga_gpu: NOT CLEAN: the firmware has a message nobody asked for, type %x: it had trouble of its own\n", s.trouble);
	} else {
		say("lga_gpu: no trouble reported by the firmware\n");
	}
	if (mode >= 7) {
		if (why == NULL && s.trouble == 0) {
			hakios_lga_gpu_work(mode, &hw, &s);
		} else {
			say("lga_gpu: no work is given to a firmware that is not well\n");
		}
	}
	hakios_lga_gpu_survey();
}
