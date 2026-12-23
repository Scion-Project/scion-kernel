/* SPDX-License-Identifier: MIT-0 */
/*
 * What the Pixel 10's always-on core (the AoC) needs before it can run: its memory, its firmware out of the phone's own
 * vendor partition, its supplies, and the two trusted sides that check the firmware and start it. The order of these is
 * hakios.lga_aoc.c's; the layouts and messages are plain C beside this file (hakios.aoc_*.h).
 *
 *   0x8d200000 + 48 MB   its memory, kept out of everybody's hands by the device tree (reserved-memory, no-map)
 *   0x0b4c0000           the AoC's power registers ("lcpm" of the node aoc@9000000): +0x400 its first processor's power,
 *                        only read here; +0x480 its part of the chip held in reset or not, to which Google's driver
 *                        writes 0 once when it starts (aoc_lga.c, GPL-2.0, read for the facts), and so does this one
 *
 * THE FIRMWARE IS GOOGLE'S, read at run time from the phone it is for, and is not in this repository. Its signature is
 * checked by the security processor exactly as under Android (hakios.lga_gsa.h); an image it does not take is never
 * started, and there is no way round that here: the registers that would start the AoC without the check are not written.
 *
 * Not yet run on a phone.
 */
#include <stdbool.h>
#include <stdint.h>
#include <kern/clock.h>
#include <kern/kalloc.h>
#include <machine/machine_routines.h>
#include <mach/mach_types.h>
#include <mach/vm_param.h>
#include <vm/memory_types.h>
#include <sys/errno.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include <sys/random.h>
#include "hakios.cpm_msg.h"
#include "hakios.kern.h"
#include "hakios.lga_abl.h"
#include "hakios.lga_aoc_internal.h"
#include "hakios.lga_cpm.h"
#include "hakios.lga_gsa.h"
#include "hakios.trusty.h"
#include "hakios.vendor_file.h"

#define LCPM_PA                 0x0b4c0000ULL
#define LCPM_SIZE               0x1000
#define LCPM_PROCESSOR          0x400
#define LCPM_RESET              0x480
#define FIRMWARE                "/firmware/aoc.bin"
#define STORAGE_WAIT_S          60
#define SUPPLIES_MS             100             /* before the sensors behind a new supply are ready (the Pixel 10 Pro's port) */
#define ANSWER_MS               10000           /* of the trusted service: Google's driver waits this long */

static vm_offset_t lcpm_va;
static struct aoc_ipc shared;
static struct trusty_chan *service;
static const uint8_t *file;
static uint64_t file_size;

const char *
lga_aoc_hw_map(void)
{
	const char *why;

	if (lcpm_va == 0) {
		lcpm_va = ml_io_map((vm_offset_t)LCPM_PA, LCPM_SIZE);
	}
	why = lga_aoc_bells_map();
	return lcpm_va == 0 ? "no mapping of its power registers" : why;
}

void
lga_aoc_hw_say(void)
{
	say("lga_aoc: its first processor's power %x, its reset %x\n", ml_io_read32(lcpm_va + LCPM_PROCESSOR),
	    ml_io_read32(lcpm_va + LCPM_RESET));
	lga_aoc_bells_say();
}

const char *
lga_aoc_hw_powered(void)
{
	uint32_t state = 0;
	const char *why = hakios_lga_cpm_power_get(CPM_SS_AOC, &state);

	if (why != NULL) {
		return why;
	}
	say("lga_aoc: the power processor calls its part of the chip %u\n", state);
	/* two of Google's files name two values for "on" (hakios.cpm_ops.h) */
	return state == 2 || state == 3 ? NULL : "its part of the chip has no power";
}

const char *
lga_aoc_hw_supplies(bool may)
{
	bool low = false, high = false;
	const char *why = hakios_lga_cpm_sensor_rails(&low, &high);

	if (why != NULL) {
		return why;
	}
	say("lga_aoc: the sensors' supplies: 1.8 V %s, 3.3 V %s\n", low ? "on" : "off", high ? "on" : "off");
	if (low && high) {
		return NULL;
	}
	if (!may) {
		return "the sensors' supplies are off, and are not switched on without lga_aoc_power=1";
	}
	why = hakios_lga_cpm_sensor_rails_on();
	delay_for_interval(SUPPLIES_MS, NSEC_PER_MSEC);
	return why;
}

const char *
lga_aoc_hw_ask(enum aoc_ask what, uint32_t *state)
{
	uint32_t question[2], answer[8] = { 0 }, bytes = 0, length = aoc_hwmgr_ask(what, question);
	const char *why = service != NULL ? NULL : hakios_trusty_open(AOC_HWMGR_PORT, &service);

	*state = AOC_EMPTY;
	if (why != NULL) {
		service = NULL;
		return why;
	}
	why = length == 0 ? "a question this kernel does not ask" : hakios_trusty_send(service, question, length);
	why = why != NULL ? why : hakios_trusty_recv(service, answer, sizeof(answer), &bytes, ANSWER_MS);
	return why != NULL ? why : aoc_hwmgr_answer(what, answer, bytes, state);
}

void
lga_aoc_hw_image_free(void)
{
	uint8_t *mine = (uint8_t *)(uintptr_t)file;     /* its memory is the caller's of hakios_vendor_file() */

	if (mine != NULL) {
		kfree_data(mine, (vm_size_t)file_size);
		file = NULL;
	}
}

const char *
lga_aoc_hw_image(struct aoc_image *image)
{
	struct hakios_vendor *vendor = NULL;
	const char *why = NULL;
	int error;

	if (file == NULL) {
		for (unsigned waited = 0; (error = hakios_vendor_open(hakios_lga_abl_slot(), &vendor)) == ENXIO && waited < STORAGE_WAIT_S;
		    waited++) {
			delay_for_interval(1, NSEC_PER_SEC);
		}
		if (error == 0) {
			error = hakios_vendor_file(vendor, FIRMWARE, AOC_FILE_MOST, &file, &file_size);
			hakios_vendor_close(vendor);
		}
		if (error != 0) {
			file = NULL;
			say("lga_aoc: /vendor%s: %d%s\n", FIRMWARE, error, error == ENXIO ? ": no storage" : "");
			return "no firmware from the phone's own vendor partition";
		}
	}
	why = aoc_image_read(file, file_size, image);
	if (why != NULL) {
		lga_aoc_hw_image_free();
	}
	return why;
}

const char *
lga_aoc_hw_place(const struct aoc_image *image)
{
	uint32_t header_at = aoc_image_header_at(image);
	struct aoc_ipc whole = { .size = image->shared };

	/* the loader keeps this memory out of the kernel's; if it ever did not, this is the last place to notice */
	for (uint32_t off = 0; off < AOC_MEMORY_SIZE; off += PAGE_SIZE) {
		if (pmap_valid_address(AOC_MEMORY_PA + off)) {
			return "the AoC's memory is in use as this kernel's own";
		}
	}
	if (shared.at == NULL) {
		shared.at = (volatile uint8_t *)ml_io_map_unmappable((vm_offset_t)AOC_MEMORY_PA + image->shared,
		    AOC_MEMORY_SIZE - image->shared, VM_WIMG_WCOMB);
		shared.size = AOC_MEMORY_SIZE - image->shared;
	}
	if (shared.at == NULL || shared.size != AOC_MEMORY_SIZE - image->shared) {
		return "no mapping of the shared memory";
	}
	/* the image's part only for as long as it takes: once it is checked this side must not even look at it by accident */
	whole.at = (volatile uint8_t *)ml_io_map_unmappable((vm_offset_t)AOC_MEMORY_PA, image->shared, VM_WIMG_WCOMB);
	if (whole.at == NULL) {
		return "no mapping of the image's memory";
	}
	aoc_ipc_out(&whole, 0, image->body, image->body_size);
	aoc_ipc_zero(&whole, image->body_size, header_at - image->body_size);
	aoc_ipc_out(&whole, header_at, image->header, image->header_size);
	aoc_ipc_zero(&shared, 0, shared.size);
	AOC_ORDER();
	ml_io_unmap((vm_offset_t)whole.at, image->shared);
	return NULL;
}

void
lga_aoc_hw_release(void)
{
	uint32_t was = ml_io_read32(lcpm_va + LCPM_RESET);

	ml_io_write32(lcpm_va + LCPM_RESET, 0);
	say("lga_aoc: its reset was %x and is %x\n", was, ml_io_read32(lcpm_va + LCPM_RESET));
}

const char *
lga_aoc_hw_check(const struct aoc_image *image)
{
	return hakios_lga_gsa_load_aoc(aoc_image_header_at(image), image->header_size, image->body_size, image->shared);
}

const struct aoc_ipc *
lga_aoc_hw_shared(void)
{
	return shared.at != NULL ? &shared : NULL;
}

uint32_t
lga_aoc_hw_seed(void)
{
	uint32_t seed = 0;

	read_random(&seed, sizeof(seed));
	return seed;
}
