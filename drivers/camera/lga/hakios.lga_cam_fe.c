/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's camera front end switched on and off: its subsystem and two domains through the power-management
 * processor (lga_cpm=3), its registers mapped, its reset (hakios.lga_fe.h), and a look at the SMMU in front of its writes
 * (hakios.lga_fe_smmu.h). No supply of a camera is touched here.
 *
 *   lga_cam_smmu=1         if that SMMU refuses everything after power-up, it is told to let addresses through
 *
 * Sources: the subsystem, the domains and the level: the stock device tree and the open kernel drivers around it (GPL-2.0,
 * read for facts). Not run on a phone.
 */
#include <stdint.h>
#include <kern/clock.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.cpm_msg.h"
#include "hakios.lga_cam_hw.h"
#include "hakios.lga_cpm.h"
#include "hakios.lga_fe_smmu.h"

static vm_offset_t window;
static bool powered;

static uint32_t
rd(void *ctx __unused, uint32_t at)
{
	return *(volatile uint32_t *)(window + at);
}

static void
wr(void *ctx __unused, uint32_t at, uint32_t value)
{
	__asm__ volatile ("dsb sy" : : : "memory");     /* what the block is told of in memory is there first */
	*(volatile uint32_t *)(window + at) = value;
}

static void
wait_us(void *ctx __unused, uint32_t us)
{
	if (us < 100) {
		delay((int)us);
	} else {
		delay_for_interval(us, NSEC_PER_USEC);
	}
}

static struct lga_fe front = { .rd = rd, .wr = wr, .wait_us = wait_us };

static const char *
power(bool on)
{
	static const uint8_t domains[] = { CPM_PD_ISPFE_PIPE, CPM_PD_ISPFE_CSIS };
	const char *why = on ? hakios_lga_cpm_power_set(CPM_SS_ISPFE, true) : NULL;
	for (unsigned i = 0; why == NULL && i < sizeof(domains); i++) {
		why = hakios_lga_cpm_domain(CPM_PD_ISPFE, domains[on ? i : sizeof(domains) - 1 - i], on);
	}
	return why != NULL || on ? why : hakios_lga_cpm_power_set(CPM_SS_ISPFE, false);
}

static const char *
smmu(void)
{
	static const char *const says[] = { "lets addresses through", "refuses everything", "translates already", "cannot be read" };
	uint32_t gbpa = 0, pass = 0;
	const enum lga_fe_smmu is = lga_fe_smmu(&front, &gbpa);
	say("lga_camera: the front end's SMMU %s (GBPA %x)\n", says[is], gbpa);
	if (is == LGA_FE_SMMU_PASSES) {
		return NULL;
	}
	(void)PE_parse_boot_argn("lga_cam_smmu", &pass, sizeof(pass));
	if (is == LGA_FE_SMMU_REFUSES && pass == 1) {
		return lga_fe_smmu_pass(&front);
	}
	return is == LGA_FE_SMMU_REFUSES ? "the front end's SMMU refuses its writes, and lga_cam_smmu=1 is not there" :
	       "the front end's SMMU is in a state this driver does not work with";
}

const char *
hakios_lga_cam_fe_on(struct lga_fe **fe)
{
	const char *why;
	if (window == 0) {
		window = ml_io_map((vm_offset_t)LGA_FE_PA, LGA_FE_SIZE);
		if (window == 0) {
			return "the front end's registers could not be mapped";
		}
	}
	if (powered) {
		return "the front end is on already";
	}
	powered = true;                                 /* from here on it may be, whatever is answered */
	why = power(true);
	if (why != NULL) {
		(void)power(false);
		powered = false;
		return why;
	}
	why = hakios_lga_cpm_ispfe_fast();
	if (why != NULL) {                              /* it runs at the level it has, perhaps too slow for a big picture */
		say("lga_camera: the front end's level: %s\n", why);
	}
	front.stray = 0;
	why = lga_fe_open(&front);
	if (why == NULL) {
		why = smmu();
	}
	if (why != NULL) {
		(void)hakios_lga_cam_fe_off();
		return why;
	}
	*fe = &front;
	return NULL;
}

const char *
hakios_lga_cam_fe_off(void)
{
	const char *why;
	if (!powered) {
		return NULL;
	}
	why = lga_fe_close(&front);
	if (front.stray != 0) {
		say("lga_camera: a write to %x of the front end was left out: it is not one of this driver's registers\n", front.stray);
	}
	if (why != NULL) {
		return why;     /* perhaps in the middle of a write: without power it could hold the bus for good */
	}
	powered = false;
	return power(false);
}
