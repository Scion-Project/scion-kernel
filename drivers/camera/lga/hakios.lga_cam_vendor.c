/* SPDX-License-Identifier: MIT-0 */
/*
 * A sensor's long list of settings out of the phone's own camera package on /vendor (hakios.lga_cam_table.h says what such
 * a list looks like). The package is some 300 MB and the lists' places move with each update, so it is gone through once,
 * a piece at a time; what is found is kept. Only read, and only when a camera that needs it is started. Not run on a phone.
 */
#include <stdint.h>
#include <kern/clock.h>
#include <kern/kalloc.h>
#include <libkern/libkern.h>
#include <sys/errno.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.lga_abl.h"
#include "hakios.lga_cam_hw.h"
#include "hakios.lga_cam_search.h"
#include "hakios.vendor_file.h"

#define PIECE           (4u << 20)
#define STORAGE_WAIT_S  30              /* the root's storage is up some seconds after the kernel's drivers start */

static struct {
	const struct lga_cam_table *is;
	const uint8_t *table;
} kept[LGA_CAM_SEARCHES];

static int
part(void *ctx, uint64_t at, uint8_t *to, uint32_t length, uint64_t *size)
{
	return hakios_vendor_part(ctx, LGA_CAM_TABLE_FILE, at, to, length, size);
}

const char *
hakios_lga_cam_table(const struct lga_cam_table *want, const uint8_t **table)
{
	struct hakios_vendor *vendor = NULL;
	struct lga_cam_search s = { .part = part, .want = want, .align = HAKIOS_VENDOR_PART };
	const char *why;
	unsigned waited = 0, slot = 0;
	int error;
	while (slot < LGA_CAM_SEARCHES && kept[slot].is != NULL && kept[slot].is != want) {
		slot++;
	}
	if (slot == LGA_CAM_SEARCHES) {
		return "no room for another sensor's settings";
	}
	if (kept[slot].is == want) {
		*table = kept[slot].table;
		return NULL;
	}
	while ((error = hakios_vendor_open(hakios_lga_abl_slot(), &vendor)) == ENXIO && waited < STORAGE_WAIT_S) {
		waited++;
		delay_for_interval(1, NSEC_PER_SEC);
	}
	if (error != 0) {
		say("lga_camera: the phone's /vendor is not to be read after %u s (%d%s)\n", waited, error,
		    error == ENXIO ? ": no storage; the root has to be on the phone's UFS" : "");
		return "the sensor needs its settings from the phone's /vendor";
	}
	s.ctx = vendor;
	s.buffer_bytes = PIECE;
	s.buffer = kalloc_data(PIECE, Z_WAITOK);
	s.table = kalloc_data(LGA_CAM_TABLE_BYTES(want), Z_WAITOK);
	why = s.buffer == NULL || s.table == NULL ? "no memory to look for a sensor's settings" : lga_cam_search(&s);
	hakios_vendor_close(vendor);
	if (s.buffer != NULL) {
		kfree_data(s.buffer, PIECE);
	}
	if (why != NULL) {
		if (s.table != NULL) {
			kfree_data(s.table, LGA_CAM_TABLE_BYTES(want));
		}
		return why;
	}
	say("lga_camera: the %s sensor's %u settings are at %llx of its package\n", want->name, want->before + want->pairs, s.found);
	kept[slot].is = want;
	kept[slot].table = s.table;
	*table = s.table;
	return NULL;
}
