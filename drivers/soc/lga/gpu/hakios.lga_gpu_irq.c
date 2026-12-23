/*
 * The Pixel 10's GPU's interrupt: the line taken from the GIC while the core is on, and a sleep that it ends. What is
 * done with one is drivers/gpu/pvr/interrupt/hakios.pvr_irq.h's to say; here are the registers, the line and the sleep.
 *
 * The line is attached only while the core has power: its registers must not be read without, and the handler reads
 * them. Where the line cannot be had, or it is given up, hakios_lga_gpu_sleep() sleeps for as long as it was told, which is
 * a millisecond while there is work: slower, and nothing else changes, because an interrupt here only means "look again".
 *
 * Sources: the line is the phone's stock device tree's (SPI 130, level, high). This code has not run on a phone.
 */

#include <stdint.h>
#include <kern/clock.h>
#include <kern/sched_prim.h>
#include <machine/atomic.h>
#include <mach/mach_types.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.gic.h"
#include "hakios.lga_gpu.h"
#include "hakios.pvr_irq.h"

#define LGA_GPU_INTID           162             /* SPI 130 */

static struct pvr_irq irq;
static bool attached;
static uint32_t given_up;
static uint32_t asked;                          /* hakios_lga_gpu_wake() */

static uint32_t
rd32(void *ctx __unused, uint32_t off)
{
	return hakios_lga_gpu_reg32(off);
}

static void
wr32(void *ctx __unused, uint32_t off, uint32_t v)
{
	hakios_lga_gpu_irq_clear(off, v);
}

static const struct pvr_irq_io io = { rd32, wr32, NULL };

static void
arrived(void *context __unused, uint32_t intid)
{
	switch (pvr_irq_taken(&irq, &io)) {
	case PVR_IRQ_WAKE:
		thread_wakeup((event_t)&irq);
		break;
	case PVR_IRQ_GIVE_UP:
		gic_v3_spi_mask(intid);
		os_atomic_store(&given_up, 1, relaxed);
		break;
	default:
		break;
	}
}

void
hakios_lga_gpu_irq(bool on)
{
	kern_return_t kr;

	if (on == attached) {
		return;
	}
	if (!on) {
		gic_v3_spi_detach(LGA_GPU_INTID);       /* and no handler of it runs any more */
		attached = false;
		if (os_atomic_load(&given_up, relaxed)) {
			say("lga_gpu: the GPU's interrupt had been given up: it was up with nothing behind it\n");
		}
		return;
	}
	irq.strays = 0;
	os_atomic_store(&given_up, 0, relaxed);
	kr = gic_v3_spi_attach(LGA_GPU_INTID, false, arrived, NULL);
	attached = kr == KERN_SUCCESS;
	if (!attached) {
		say("lga_gpu: no interrupt from the GPU (%d): it is looked at every millisecond\n", kr);
	}
}

uint32_t
hakios_lga_gpu_irqs(void)
{
	return os_atomic_load(&irq.wakes, relaxed);
}

/* news, or somebody who asked. Only the one thread that sleeps looks */
static bool
awake(void)
{
	const bool news = pvr_irq_arrived(&irq);

	return os_atomic_xchg(&asked, 0, acquire) != 0 || news;
}

void
hakios_lga_gpu_sleep(uint32_t ms)
{
	if (awake()) {
		return;
	}
	assert_wait_timeout((event_t)&irq, THREAD_UNINT, ms, NSEC_PER_MSEC);
	if (awake()) {                                  /* between the look and the wait */
		thread_wakeup((event_t)&irq);
	}
	thread_block(THREAD_CONTINUE_NULL);
}

void
hakios_lga_gpu_wake(void)
{
	os_atomic_store(&asked, 1, release);
	thread_wakeup((event_t)&irq);
}
