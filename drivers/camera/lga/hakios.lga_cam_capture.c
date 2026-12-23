/* SPDX-License-Identifier: MIT-0 */
/*
 * lga_camera=5 to 7 (hakios.lga_camera.c): a few raw frames of the Pixel 10's cameras, or of the front end's own picture
 * generator, into memory, one after another as a preview would take them, and the last one described in the log. The order
 * of it all is hakios.lga_cam_shoot.h's, tested on a computer; what it needs of the kernel is hakios.lga_cam_hw.h.
 *
 *   lga_cam_test=1       the sensor's own flat colours, to learn the order of its colours
 *
 * Not run on a phone.
 */
#include <stdint.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.lga_cam_capture.h"
#include "hakios.lga_cam_hw.h"
#include "hakios.lga_cam_shoot.h"
#include "hakios.lga_fe_judge.h"

#define SLOTS           3
#define FRAMES          8               /* the exposure is right from the second or third on */
#define FIRST_GAIN      0x400           /* 4x, with half the frame's time: a room */
#define FRAME_WAIT_MS   300

static struct lga_fe_ring ring;

/* FRAMES of them, or fewer and why; *slot is the last one's */
static const char *
frames(const char *of, unsigned *slot)
{
	uint64_t number = 0;
	unsigned got = 0;
	const char *why = NULL;
	while (why == NULL && got < FRAMES) {
		why = lga_cam_frame(&ring, FRAME_WAIT_MS, slot, &number);
		got += why == NULL;
	}
	say("lga_camera: %s: %u frames, the last numbered %llu, %u lost; the receiver's errors %x, its writer's %x\n", of, got, number,
	    ring.lost, ring.errors, lga_fe_s_rd(ring.fe, ring.stream, LGA_FE_S_WRITER_ERROR));
	return got > 0 ? NULL : why;
}

static struct lga_fe_judged
describe(const char *of, unsigned slot)
{
	const uint32_t bytes = ring.out.stride * ring.out.height;
	const bool seen = hakios_lga_cam_coherent(slot);
	const uint16_t *picture = hakios_lga_cam_pixels(slot, bytes);
	const struct lga_fe_judged j = lga_fe_judge(picture, ring.out.stride, ring.out.width, ring.out.height);
	uint16_t map[LGA_FE_MAP_Y][LGA_FE_MAP_X];
	say("lga_camera: %s: %u x %u, %u lines not written; bits ever set %x: a sample is the %s\n", of, ring.out.width, ring.out.height,
	    j.untouched, j.bits, j.shift == 0 ? "low ten bits" : j.shift == 6 ? "high ten bits" : "NEITHER TEN LOW NOR TEN HIGH BITS");
	say("lga_camera: %s: its writes %s the processor's caches\n", of, seen ? "are seen through" : "go past");
	for (unsigned place = 0; place < 4; place++) {
		say("lga_camera: %s: line %u column %u: %u to %u, mean %u\n", of, place / 2, place % 2, j.least[place], j.most[place], j.mean[place]);
	}
	lga_fe_map(picture, ring.out.stride, ring.out.width, ring.out.height, j.shift, map);
	for (unsigned y = 0; y < LGA_FE_MAP_Y; y++) {
		say("lga_camera: %s: | %4u %4u %4u %4u %4u %4u %4u %4u |\n", of, map[y][0], map[y][1], map[y][2], map[y][3], map[y][4],
		    map[y][5], map[y][6], map[y][7]);
	}
	return j;
}

static const char *
places(void)
{
	const uint32_t bytes = ring.out.stride * ring.out.height;
	const char *why = hakios_lga_cam_memory(&ring, SLOTS, bytes);
	for (unsigned i = 0; why == NULL && i < SLOTS; i++) {
		hakios_lga_cam_fill(i, bytes);
	}
	return why;
}

const char *
hakios_lga_cam_generated(bool picture)
{
	static const uint16_t colour[4] = { 100, 300, 500, 900 };
	unsigned slot = 0;
	const char *off, *why = hakios_lga_cam_fe_on(&ring.fe);
	if (why != NULL) {
		return why;
	}
	say("lga_camera: the front end is on and reset\n");
	if (picture) {
		lga_cam_shape(&ring, lga_cam_mode(LGA_CAM_ULTRAWIDE), UINT16_MAX, UINT16_MAX);
		why = places();
		if (why == NULL) {
			why = lga_cam_picture_start(&ring, colour);
		}
		if (why == NULL) {
			why = frames("generated", &slot);
			off = lga_cam_picture_stop(&ring);
			if (why == NULL) {
				const struct lga_fe_judged j = describe("generated", slot);
				say("lga_camera: generated: %s\n", lga_fe_judge_flat(&j, colour) ? "the four colours asked for, in every line" :
				    "NOT the four colours asked for");
			}
			why = why != NULL ? why : off;
		}
	}
	off = hakios_lga_cam_fe_off();
	return why != NULL ? why : off;
}

const char *
hakios_lga_cam_prepare(unsigned cam)
{
	const struct lga_cam_mode *mode = lga_cam_mode(cam);
	const uint8_t *table;
	return mode->table == NULL ? NULL : hakios_lga_cam_table(mode->table, &table);
}

const char *
hakios_lga_cam_capture(struct lga_cam_board *board, unsigned cam)
{
	const struct lga_cam_mode *mode = lga_cam_mode(cam);
	const struct lga_cam_exposure e = lga_cam_exposure_for(mode, mode->frame_lines / 2, FIRST_GAIN);
	struct lga_cam_shoot s = { .board = board, .part = lga_cam_part(cam), .mode = mode, .ring = &ring };
	const uint8_t *table = NULL;
	uint32_t test = 0;
	unsigned slot = 0;
	const char *off, *why = mode->table == NULL ? NULL : hakios_lga_cam_table(mode->table, &table);
	(void)PE_parse_boot_argn("lga_cam_test", &test, sizeof(test));
	s.test = test == 1;
	if (why == NULL) {
		why = hakios_lga_cam_fe_on(&ring.fe);
	}
	if (why != NULL) {
		return why;
	}
	lga_cam_shape(&ring, mode, UINT16_MAX, UINT16_MAX);
	why = places();
	if (why == NULL) {
		why = lga_cam_start(&s, table, &e);
	}
	if (why == NULL) {
		say("lga_camera: %s: link %u: lanes %s before the sensor streamed (%x %x)\n", s.part->name, s.link->number,
		    s.rested ? "at rest" : "NOT AT REST: perhaps not this camera's link", s.lanes[0], s.lanes[1]);
		why = frames(s.part->name, &slot);
		off = lga_cam_stop(&s);
		if (why == NULL) {
			(void)describe(s.part->name, slot);
		}
		why = why != NULL ? why : off;
	}
	off = hakios_lga_cam_fe_off();
	return why != NULL ? why : off;
}
