#define HAKIOS_SOC_FIXED
/*
 * The interrupt of the Galaxy S9's Wi-Fi chip (hakios.brcmfmac.c): INTx through the Exynos root complex's latch and the GIC.
 */
#include <kern/locks.h>
#include <kern/sched_prim.h>
#include <kern/thread.h>
#include <os/atomic_private.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <sys/errno.h>
#include <sys/hakios.exynos_pcie.h>
#include <sys/hakios.input.h>
#include <sys/hakios.lx.h>
#include <sys/systm.h>
#include <sys/hakios.exynos_soc.h>
#include <sys/hakios.xnu.h>

#include "hakios.brcmfmac_internal.h"

#ifdef EXYNOS_PCIE_INTX_SPI
/* the SoC's table names the root complex's INTx (the Exynos 8895's SPI 345, scion-greatlte); else the 9810's, the header's */
#undef HAKIOS_EXYNOS_PCIE_INTX_SPI
#define HAKIOS_EXYNOS_PCIE_INTX_SPI     EXYNOS_PCIE_INTX_SPI
#endif

extern kern_return_t gic_v3_spi_attach(uint32_t intid, bool edge, void (*handler)(void *context, uint32_t intid), void *context);
extern void gic_v3_spi_mask(uint32_t intid);
extern void gic_v3_spi_unmask(uint32_t intid);
extern void gic_v3_spi_detach(uint32_t intid);
extern uint64_t gic_v3_spi_count(uint32_t intid);

static LCK_GRP_DECLARE(brcmfmac_lock_group, "hakios-brcmfmac-intx");

/*
 * ---- the chip's interrupt, brcmfmac=5 (sys/hakios.lx.h's line): INTx, latched by the root complex in ELBI's
 * PCIE_IRQ_PULSE and passed to the GIC as SPI 253, level high (Samsung's device tree: interrupts <0 253 0> and the
 * interrupt-map of every INTx to it, type 4; use-msi "false"). In interrupt context the SPI is masked and this file's
 * thread told; the thread clears the latch (Android's exynos_pcie_irq_handler() does that first too) and calls the
 * object's function, which calls brcmfmac's handlers (the chip's mailbox read and cleared, which ends its INTA) and then
 * lx_os_irq_line_enable(). An INTA asserted again meanwhile is latched again, and fires as soon as the SPI is unmasked.
 */
#define INTX_INTID      (32u + HAKIOS_EXYNOS_PCIE_INTX_SPI)

static struct {
	void (*function)(void *);
	void *argument;
	volatile bool attached;
	bool running;
	uint32_t pending;
	thread_t thread;
	uint64_t latched_not_a;                 /* times the latch held something besides INTA */
} line;
static LCK_MTX_DECLARE(line_lock, &brcmfmac_lock_group);

static void
line_arrived(__unused void *context, uint32_t intid)
{
	gic_v3_spi_mask(intid);
	os_atomic_store(&line.pending, 1, release);
	thread_wakeup((event_t)&line.pending);
}

static void
line_runs(__unused void *parameter, __unused wait_result_t result)
{
	for (;;) {
		for (;;) {
			assert_wait((event_t)&line.pending, THREAD_UNINT);
			if (os_atomic_xchg(&line.pending, 0, acquire) != 0) {
				clear_wait(current_thread(), THREAD_AWAKENED);
				break;
			}
			thread_block(THREAD_CONTINUE_NULL);
		}
		lck_mtx_lock(&line_lock);
		if (!line.attached) {
			lck_mtx_unlock(&line_lock);
			continue;
		}
		line.running = true;
		lck_mtx_unlock(&line_lock);
		if (hakios_exynos_pcie_intx_ack() & ~1u) {
			line.latched_not_a++;
		}
		line.function(line.argument);
		lck_mtx_lock(&line_lock);
		line.running = false;
		lck_mtx_unlock(&line_lock);
		thread_wakeup((event_t)&line.running);
	}
}

int
lx_os_irq_line_attach(void (*function)(void *), void *argument)
{
	kern_return_t kr;

	if (!hakios_exynos_pcie_ready() || function == NULL) {
		return ENXIO;
	}
	if (line.thread == THREAD_NULL) {
		if (kernel_thread_start(line_runs, NULL, &line.thread) != KERN_SUCCESS) {
			line.thread = THREAD_NULL;
			return ENOMEM;
		}
		thread_set_thread_name(line.thread, "brcmfmac-intx");
	}
	say("brcmfmac: 5: THE GIC'S DISTRIBUTOR IS WRITTEN for the chip's interrupt: SPI %u (INTID %u) level-triggered, to "
	    "this processor; then the root complex's INTA to INTD enabled (ELBI +0x00C)\n", HAKIOS_EXYNOS_PCIE_INTX_SPI, INTX_INTID);
	lck_mtx_lock(&line_lock);
	line.function = function;
	line.argument = argument;
	line.attached = true;
	lck_mtx_unlock(&line_lock);
	if ((kr = gic_v3_spi_attach(INTX_INTID, false, line_arrived, NULL)) != KERN_SUCCESS) {
		lck_mtx_lock(&line_lock);
		line.attached = false;
		lck_mtx_unlock(&line_lock);
		say("brcmfmac: 5: the GIC refuses SPI %u (%d)\n", HAKIOS_EXYNOS_PCIE_INTX_SPI, kr);
		return kr == KERN_NAME_EXISTS ? EBUSY : EINVAL;
	}
	gic_v3_spi_mask(INTX_INTID);
	hakios_exynos_pcie_intx(true);
	hakios_exynos_pcie_say_dma("the interrupt attached");
	return 0;
}

void
lx_os_irq_line_enable(void)
{
	if (line.attached) {
		gic_v3_spi_unmask(INTX_INTID);
	}
}

void
lx_os_irq_line_detach(void)
{
	if (!line.attached) {
		return;
	}
	hakios_exynos_pcie_say_dma("the interrupt let go");
	hakios_exynos_pcie_intx(false);
	gic_v3_spi_detach(INTX_INTID);
	lck_mtx_lock(&line_lock);
	line.attached = false;
	while (line.running && current_thread() != line.thread) {
		lck_mtx_sleep(&line_lock, LCK_SLEEP_DEFAULT, (event_t)&line.running, THREAD_UNINT);
	}
	lck_mtx_unlock(&line_lock);
	say("brcmfmac: the chip's interrupt let go: %llu arrived; the latch held more than INTA %llu times\n",
	    gic_v3_spi_count(INTX_INTID), line.latched_not_a);
}

unsigned long long
lx_os_irq_line_count(void)
{
	return line.attached ? gic_v3_spi_count(INTX_INTID) : 0;
}

/* On every way back to the loader, after a panic too (hakios.brcmfmac.c, hakios_wifi_stop()): only the SPI masked. */
__attribute__((weak)) void
hakios_wifi_quiesce(void)
{
	if (line.attached) {
		gic_v3_spi_mask(INTX_INTID);
	}
}
