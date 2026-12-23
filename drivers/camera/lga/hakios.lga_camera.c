/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's four cameras, as far as this driver goes: each powered up in the stock order, its sensor asked who it is,
 * a raw frame of it stored in memory and described in the log, and powered down. The orders are plain C beside this file
 * (power/, sensor/, link/, frontend/), run on a computer against models of the chips and the receiver
 * (tools/lga-cam-test.sh, tools/lga-cam-raw-test.sh); hakios.lga_cam_board.c is the hardware under a sensor,
 * hakios.lga_cam_hw.h what a frame needs, hakios.lga_cam_capture.c the frames; this file is the steps and the policy.
 *
 *   lga_camera=1   a look, reading only and through the power-management processor alone: the state of the two groups of
 *                  serial blocks, of the cameras' five pads of the main power chip and of their interface supply
 *   lga_camera=2   ... the three supplies all cameras share switched on, the two power chips' numbers and the voltage
 *                  limits the bigger one holds read and said, all off again. No sensor has power
 *   lga_camera=3   ... one camera (lga_cam=0 main, 1 ultra-wide, 2 telephoto, 3 front; default 1): powered up, its number
 *                  read, powered down
 *   lga_camera=4   ... all four, one after another
 *   lga_camera=5   no camera at all, nor any of its supplies: the front end behind them powered up and reset, the state of
 *                  its SMMU said, off again
 *   lga_camera=6   ... and its own picture generator's flat colours stored in memory and checked
 *   lga_camera=7   one camera (lga_cam=): powered up, its number read, a frame of it stored and described; with
 *                  lga_cam_test=1 the sensor's flat colours instead of what the lens sees
 *   lga_camera=8   all four behind /dev/hakios-camera for iOS, each powered while it is read (live/hakios.lga_cam_live.c)
 * Nothing is touched without lga_camera=. 2, 3, 4, 7 and 8 switch supplies, so lga_cam_power=1 has to be there too
 * (hakios.cpm_cam.h: which, and at which voltages), and lga_cpm=3, lga_gpio=2 and lga_i2c=3; 5 and 6 need lga_cpm=3.
 * Whatever fails, everything that is on goes off, and the run ends there.
 *
 * lga_lens=1 or 2 with a step that switches a camera on: its lens looked at, or driven (lens/hakios.lga_cam_lens.c); with
 * steps 3 and 4 once from infinity to the closest and back.
 *
 * Not done: the modules' calibration memories are never written, and only the lens's two ends are read from them.
 *
 * Sources: hakios.lga_cam_parts.h says where each fact is from. Not run on a phone.
 */

#include <stdint.h>
#include <kern/clock.h>
#include <kern/startup.h>
#include <kern/thread_call.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.cpm_msg.h"
#include "hakios.lga_cam_board.h"
#include "hakios.lga_cam_capture.h"
#include "hakios.lga_cam_factory.h"
#include "hakios.lga_cam_lens.h"
#include "hakios.lga_cam_live.h"
#include "hakios.lga_cpm.h"
#include "hakios.lga_i2c.h"

#define START_WAIT_MS           2000            /* after the buses' own start, and the flash's look on the same bus */

enum { STEP_LOOK = 1, STEP_SUPPLIES, STEP_ONE, STEP_ALL, STEP_FRONT_END, STEP_PICTURE, STEP_FRAME, STEP_LIVE };

static thread_call_t start_call;
static uint32_t step, only = LGA_CAM_ULTRAWIDE;

/* NULL when everything asked was answered */
static const char *
look(void)
{
	static const struct { uint8_t id; const char *name; } groups[] = { { CPM_SS_LSIO_E, "LSIO_E" }, { CPM_SS_LSIO_S, "LSIO_S" } };
	static const struct { uint8_t pad; const char *name; } pads[] = {
		{ CPM_CAM_PAD_SLG, "the power chip" }, { CPM_CAM_PAD_BB, "3.2 V" }, { CPM_CAM_PAD_BUCK, "1.35 V" },
		{ CPM_CAM_PAD_VANA, "main, analogue" }, { CPM_CAM_PAD_VDIG, "main, digital" },
	};
	const char *why = NULL;
	bool on = false;
	for (unsigned i = 0; why == NULL && i < sizeof(groups) / sizeof(groups[0]); i++) {
		uint32_t state = 0;
		why = hakios_lga_cpm_power_get(groups[i].id, &state);
		if (why == NULL) {
			say("lga_camera: %s is in state %u\n", groups[i].name, state);
		}
	}
	for (unsigned i = 0; why == NULL && i < sizeof(pads) / sizeof(pads[0]); i++) {
		struct cpm_pmic_pad is;
		why = hakios_lga_cpm_pmic_pad(pads[i].pad, &is);
		if (why == NULL) {
			say("lga_camera: pad %u (%s): %s, %s\n", pads[i].pad, pads[i].name, is.output ? "driven" : "an input",
			    is.high ? "high" : "low");
		}
	}
	if (why == NULL) {
		why = hakios_lga_cpm_rail_is_on(CPM_CAM_IO, &on);
	}
	if (why == NULL) {
		say("lga_camera: the interface supply is %s\n", on ? "on" : "off");
	}
	return why;
}

/* the shared supplies on, the power chips' registers said; the caller switches off */
static const char *
supplies(struct lga_cam_power *p)
{
	const char *why = NULL;
	uint8_t enabled = 0, fault = 0;
	bool switched;
	for (unsigned rail = LGA_CAM_BB; why == NULL && rail <= LGA_CAM_IO; rail++) {
		why = lga_cam_rail(p, (enum lga_cam_rail)rail, true, &switched);
	}
	say("lga_camera: the power chip's number is %x, the converter's %x\n", p->pattern, p->converter_id);
	if (why == NULL) {
		why = p->slg.rd(p->slg.ctx, SLG_ENABLE, &enabled);
	}
	if (why == NULL) {
		why = p->slg.rd(p->slg.ctx, SLG_FAULT, &fault);
	}
	if (why == NULL) {
		say("lga_camera: the power chip's LDOs enabled: %x; faults: %x\n", enabled, fault);
	}
	for (unsigned n = 1; why == NULL && n <= SLG_LDOS; n++) {
		const struct slg_ldo *l = slg_ldo_is(n);
		uint8_t is = 0, least = 0, most = 0;
		why = p->slg.rd(p->slg.ctx, l->base, &is);
		if (why == NULL) {
			why = p->slg.rd(p->slg.ctx, l->base + SLG_LEAST, &least);
		}
		if (why == NULL) {
			why = p->slg.rd(p->slg.ctx, l->base + SLG_MOST, &most);
		}
		if (why == NULL) {
			say("lga_camera: LDO %u: set to %u mV, held between %u and %u, wanted %u\n", n, l->first_mv + is * l->step_mv,
			    l->first_mv + least * l->step_mv, l->first_mv + most * l->step_mv, l->mv);
		}
	}
	return why;
}

/* one camera up, asked, used if there is something to use it for, and down */
static const char *
identify(struct lga_cam_board *board, unsigned cam, const char *(*use)(struct lga_cam_board *board, unsigned cam))
{
	const struct lga_cam_part *part = lga_cam_part(cam);
	struct lga_cam_state state = { 0, 0 };
	uint16_t id = 0;
	const char *down, *why = lga_cam_up(board, part, &state);
	if (why != NULL) {
		say("lga_camera: %s: not powered up: %s\n", part->name, why);
		return why;
	}
	why = hakios_lga_i2c_start(part->bus);
	if (why == NULL) {
		why = lga_cam_ask(board, part, &id);
	}
	say("lga_camera: %s (%s), bus %u at %x: number %x, expected %x: %s\n", part->name, part->sensor, part->bus, part->addr, id,
	    part->id, why != NULL ? why : "it is there");
	if (why == NULL) {
		hakios_lga_cam_factory(board, cam);
		hakios_lga_cam_lens_begin(board, cam);
		if (use != NULL) {
			why = use(board, cam);
		} else {
			hakios_lga_cam_lens_walk(board);
		}
		hakios_lga_cam_lens_end(board);
	}
	down = lga_cam_down(board, part, &state);
	if (down != NULL) {
		say("lga_camera: %s: powering down: %s\n", part->name, down);
	}
	return why != NULL ? why : down;
}

static const char *
run(struct lga_cam_board *board)
{
	const char *why;
	if (step == STEP_FRONT_END || step == STEP_PICTURE) {
		return hakios_lga_cam_generated(step == STEP_PICTURE);
	}
	why = look();
	if (why != NULL || step < STEP_SUPPLIES) {
		return why;
	}
	why = step == STEP_FRAME ? hakios_lga_cam_prepare(only) : NULL;
	if (why == NULL) {
		why = hakios_lga_i2c_ready(LGA_CAM_POWER_BUS);
	}
	if (why == NULL) {
		why = hakios_lga_cam_board_rest();
	}
	if (why == NULL) {
		why = supplies(board->power);
	}
	if (board->power->chip_open) {
		const char *off = lga_cam_rails_off(board->power);
		why = why != NULL ? why : off;
	}
	for (unsigned cam = 0; why == NULL && step >= STEP_ONE && cam < LGA_CAMS; cam++) {
		if (step == STEP_ALL || cam == only) {
			why = identify(board, cam, step == STEP_FRAME ? hakios_lga_cam_capture : NULL);
		}
	}
	return why;
}

static void
start(thread_call_param_t p0 __unused, thread_call_param_t p1 __unused)
{
	struct lga_cam_board *board = hakios_lga_cam_board();
	const char *why, *off = NULL;
	if (step == STEP_LIVE) {                        /* the board is its thread's from here on */
		why = hakios_lga_cam_live();
		say("lga_camera: %s\n", why != NULL ? why : "/dev/hakios-camera is there; a camera is switched on when it is read");
		return;
	}
	why = run(board);
	if (board->power->chip_open) {
		off = lga_cam_rails_off(board->power);
	}
	if (why != NULL) {
		say("lga_camera: stopped: %s\n", why);
	}
	if (off != NULL) {
		say("lga_camera: NOT EVERYTHING WENT OFF: %s\n", off);
	}
	say("lga_camera: step %u is over\n", step);
}

__startup_func
static void
lga_camera_init(void)
{
	uint64_t deadline;
	if (!PE_parse_boot_argn("lga_camera", &step, sizeof(step)) || step == 0) {
		return;
	}
	(void)PE_parse_boot_argn("lga_cam", &only, sizeof(only));
	start_call = thread_call_allocate(start, NULL);
	if (step > STEP_LIVE || only >= LGA_CAMS || start_call == NULL) {
		say("lga_camera: no such step or camera, or no call to start from: nothing done\n");
		return;
	}
	clock_interval_to_deadline(START_WAIT_MS, NSEC_PER_MSEC, &deadline);
	thread_call_enter_delayed(start_call, deadline);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, lga_camera_init);
