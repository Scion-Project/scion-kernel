/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's lenses for the cameras' driver: which may be driven, and by whom. hakios.lga_lens.h knows the chips.
 *
 *   lga_lens=0     (also without the argument) no message to a lens chip or to a module's factory memory
 *   lga_lens=1     a look at each camera that is switched on: the factory's two end positions and where the lens is, in the
 *                  log. Nothing is told to move
 *   lga_lens=2     ... and the lens driven while its camera is on: at infinity, and with lga_camera=8 where iOS's search for
 *                  the sharpest picture puts it. The main camera's stabiliser holds its lens in the middle
 *
 * A lens that did not go where it was sent, or whose chip failed, is let go and not driven again in this run.
 *
 * Not run on a phone.
 */
#include <stdint.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.camera.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.camera_core.h"
#include "hakios.lga_cam_lens.h"
#include "hakios.lga_lens.h"

#define WALK_US         100000u                 /* from one end to the other, with time to spare */

enum { LENS_NOT, LENS_LOOK, LENS_DRIVE };

static struct lga_lens lens;                    /* the thread's; `on' and `place' change under hakios_camera_lock */
static volatile uint32_t asked = LGA_LENS_FAR;
static uint8_t given_up;                        /* bit n: camera n's */

static uint32_t
allowed(void)
{
	uint32_t is = LENS_NOT;
	(void)PE_parse_boot_argn("lga_lens", &is, sizeof(is));
	return is <= LENS_DRIVE ? is : LENS_NOT;
}

/* `with' is the lens as it is from now on */
static void
become(const struct lga_lens *with)
{
	lck_mtx_lock(&hakios_camera_lock);
	lens = *with;
	lck_mtx_unlock(&hakios_camera_lock);
}

void
hakios_lga_cam_lens_begin(const struct lga_cam_board *board, unsigned cam)
{
	const uint32_t may = allowed();
	const char *name = lga_cam_part(cam)->name, *why;
	struct lga_lens l;
	uint8_t raw[LGA_LENS_ENDS_BYTES];
	uint16_t is = 0;
	if (may == LENS_NOT || lga_lens_chip(cam) == NULL || (given_up & 1u << cam) != 0) {
		return;
	}
	why = lga_lens_look(board, cam, &l, raw);
	say("lga_lens: %s: the factory's ends, up, forward, down: %02x%02x %02x%02x %02x%02x and %02x%02x %02x%02x %02x%02x: %s\n", name, raw[0], raw[1],
	    raw[2], raw[3], raw[4], raw[5], raw[6], raw[7], raw[8], raw[9], raw[10], raw[11], why != NULL ? why : "a travel");
	if (why == NULL) {
		why = lga_lens_where(board, &l, &is);
		say("lga_lens: %s: infinity is %u, the closest %u; it is at %u\n", name, l.far, l.near, is);
	}
	if (why == NULL && may == LENS_DRIVE) {
		why = lga_lens_on(board, &l, &is);
		say("lga_lens: %s: sent to %u, seen at %u: %s\n", name, l.far, is, why != NULL ? why : "driven");
	}
	if (why != NULL) {
		given_up |= (uint8_t)(1u << cam);
		say("lga_lens: %s: without focus in this run: %s\n", name, why);
	}
	if (l.on) {
		asked = l.place;                        /* what was asked of the camera before is not for this one */
		become(&l);
	}
}

/* let go; the camera goes on without */
static void
let_go(const struct lga_cam_board *board)
{
	struct lga_lens l = lens;
	const char *why = lga_lens_off(board, &l);
	become(&l);
	if (why != NULL) {
		say("lga_lens: %s: not let go as it should be: %s\n", lga_cam_part(l.cam)->name, why);
	}
}

void
hakios_lga_cam_lens_end(const struct lga_cam_board *board)
{
	if (lens.on) {
		let_go(board);
	}
}

static void
move(const struct lga_cam_board *board, uint32_t place)
{
	struct lga_lens l = lens;
	const char *why = lga_lens_to(board, &l, place);
	become(&l);
	if (why != NULL) {
		say("lga_lens: %s: without focus in this run: %s\n", lga_cam_part(l.cam)->name, why);
		given_up |= (uint8_t)(1u << l.cam);
		let_go(board);
	}
}

void
hakios_lga_cam_lens_step(const struct lga_cam_board *board)
{
	const uint32_t to = asked;
	if (lens.on && to != lens.place) {
		move(board, to);
	}
}

void
hakios_lga_cam_lens_walk(const struct lga_cam_board *board)
{
	static const uint16_t places[] = { LGA_LENS_NEAR, LGA_LENS_FAR };
	for (unsigned i = 0; lens.on && i < sizeof(places) / sizeof(places[0]); i++) {
		uint16_t is = 0;
		const char *why;
		move(board, places[i]);
		if (!lens.on) {
			return;
		}
		board->power->wait_us(board->power->ctx, WALK_US);
		why = lga_lens_there(board, &lens, &is);
		say("lga_lens: %s: sent to %u, seen at %u: %s\n", lga_cam_part(lens.cam)->name, lens.at, is, why != NULL ? why : "it follows");
	}
}

void
hakios_lga_cam_lens_ask(uint32_t place)
{
	if (place != HAKIOS_CAMERA_NO_FOCUS) {          /* on the S9 that asks for the kernel's own search; there is none here */
		asked = place < 1023 ? place : 1023;
	}
}

uint32_t
hakios_lga_cam_lens_place(void)
{
	return lens.on ? lens.place : HAKIOS_CAMERA_NO_FOCUS;
}
