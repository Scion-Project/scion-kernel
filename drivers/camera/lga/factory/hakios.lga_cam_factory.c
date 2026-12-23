/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's cameras' factory measurements for iOS's side: read once for each camera in a run, judged, kept in memory.
 * hakios.lga_factory.h has where they lie and what is believed.
 *
 *   lga_cam_factory=0      (also without the argument) no message to a module's memory for this
 *   lga_cam_factory=1      read and judged: the log says whether they are believable, and none of the numbers
 *   lga_cam_factory=2      ... and given to iOS's camera program: sysctl kern.hakios.camera_factory, a struct
 *                          lga_factory_facts for each camera that has been on. Root and that program only, whatever
 *                          hakios_dev_strict= says: the numbers tell one phone from every other
 *
 * Nothing is written to a memory, and nothing of it to a file. Not run on a phone.
 */
#include <stdint.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include <sys/sysctl.h>
#include "hakios.camera_core.h"
#include "hakios.dev_strict.h"
#include "hakios.lga_cam_factory.h"
#include "hakios.lga_cam_mode.h"
#include "hakios.lga_cam_view.h"
#include "hakios.lga_factory.h"

enum { FACTORY_NOT, FACTORY_LOOK, FACTORY_GIVE };

static struct lga_factory_facts facts[LGA_CAMS];        /* under hakios_camera_lock; bytes is 0 until there is something */
static uint8_t looked;                                  /* bit n: camera n's, whatever came of it */

static uint32_t
allowed(void)
{
	uint32_t is = FACTORY_NOT;
	(void)PE_parse_boot_argn("lga_cam_factory", &is, sizeof(is));
	return is <= FACTORY_GIVE ? is : FACTORY_NOT;
}

void
hakios_lga_cam_factory(const struct lga_cam_board *board, unsigned cam)
{
	static struct lga_factory_raw raw;              /* (the thread's: too much for its stack) */
	static struct lga_factory_facts f;
	const uint32_t may = allowed();
	const struct lga_cam_part *part = lga_cam_part(cam);
	const struct lga_cam_mode *mode = lga_cam_mode(cam);
	enum lga_factory_doubt white, grid;
	const char *why;
	if (may == FACTORY_NOT || (looked & 1u << cam) != 0) {
		return;
	}
	looked |= (uint8_t)(1u << cam);
	why = lga_factory_read(board, cam, &raw);
	if (why != NULL) {
		say("lga_cam_factory: %s: the module's memory was not read: %s\n", part->name, why);
		bzero(&raw, sizeof(raw));
		return;
	}
	lga_factory_judge(cam, &raw, &f, &white, &grid);
	f.model = part->id;
	f.sensor = lga_cam_number(cam);
	f.whole_width = mode->width;
	f.whole_height = mode->height;
	say("lga_cam_factory: %s: white under three lights: %s; the shading: %s%s\n", part->name, lga_factory_doubt_is(white),
	    lga_factory_doubt_is(grid), f.grid_is == LGA_FACTORY_BRIGHTNESS ? ", as brightness" : f.grid_is == LGA_FACTORY_GAIN ? ", as a gain" : "");
	if (may == FACTORY_GIVE && (f.white_good || f.grid_is != LGA_FACTORY_NEITHER)) {
		lck_mtx_lock(&hakios_camera_lock);
		facts[cam] = f;
		lck_mtx_unlock(&hakios_camera_lock);
	}
	bzero(&raw, sizeof(raw));
	bzero(&f, sizeof(f));
}

static int
factory_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	static const char *const programs[] = { "/usr/libexec/cameracaptured", NULL };
	struct lga_factory_facts one;
	int error = req->newptr != USER_ADDR_NULL ? EPERM : hakios_dev_caller_check("kern.hakios.camera_factory", programs);
	for (unsigned cam = 0; error == 0 && cam < LGA_CAMS; cam++) {
		lck_mtx_lock(&hakios_camera_lock);
		one = facts[cam];
		lck_mtx_unlock(&hakios_camera_lock);
		if (one.bytes != 0) {
			error = SYSCTL_OUT(req, &one, sizeof(one));
		}
	}
	return error;
}
SYSCTL_DECL(_kern_hakios);
SYSCTL_PROC(_kern_hakios, OID_AUTO, camera_factory, CTLTYPE_OPAQUE | CTLFLAG_RD | CTLFLAG_KERN | CTLFLAG_LOCKED, NULL, 0, factory_sysctl,
    "S,lga_factory_facts", "what the factory measured of the camera modules, for iOS's camera program alone (lga_cam_factory=2)");
