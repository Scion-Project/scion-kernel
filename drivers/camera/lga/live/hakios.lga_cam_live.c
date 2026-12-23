/* SPDX-License-Identifier: MIT-0 */
/*
 * lga_camera=8: the Pixel 10's four cameras behind /dev/hakios-camera, the back end of drivers/camera/core for this phone.
 * iOS's capture stack reads the node and does the rest itself (exposure, white balance, the picture: userland/src/
 * camera_device.c and camera_isp.c), as on the Galaxy S9.
 *
 * One thread. While something reads, the camera asked for (HAKIOS_CAMERA_SENSOR) is powered up and streams; each finished
 * picture of the receiver's becomes a frame in ordinary memory (hakios.lga_cam_view.h), so a reader never holds what the
 * hardware writes. When another camera is asked for, or nobody has read for two seconds, everything goes down again.
 *
 * A camera's first stream of a run begins with its own flat test colours for a frame or two: they say in which order its
 * colours lie, which no source here does, and in which bits a sample is. After that it is the lens's picture.
 *
 *   lga_cam_full=1         frames of the sensor's whole picture (4000 x 3000 and the like: 12 million samples, four times
 *                          the work for the reader) instead of half of it each way
 *   lga_cam_tele=N         the telephoto's zoom over the main camera's in hundredths, 447 without it
 *   kern.hakios.camera_tele_zoom   that; kern.hakios.camera_ultrawide: there is one
 *   kern.hakios.camera_tele        2: there is a telephoto camera, for the reader's zoom; 0: it failed in this run
 *
 * Not run on a phone.
 */
#include <stdint.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <mach/mach_time.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.camera.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include <sys/sysctl.h>
#include "hakios.camera_core.h"
#include "hakios.lga_cam_board.h"
#include "hakios.lga_cam_hw.h"
#include "hakios.lga_cam_factory.h"
#include "hakios.lga_cam_lens.h"
#include "hakios.lga_cam_live.h"
#include "hakios.lga_cam_shoot.h"
#include "hakios.lga_cam_view.h"
#include "hakios.lga_i2c.h"

#define PLACES          3               /* the receiver's; the readers' are the core's CAM_RING_SLOTS */
#define FRAME_WAIT_MS   500             /* the longest exposure a reader may ask for is two frames of 33 ms */
#define TRIES           5               /* pictures of flat colours before a camera's order is given up */
#define TURN            3               /* frames from the last word to a sensor to a picture that is wholly by it */
#define BLACK           64              /* of 1023, all four: the phone's own tuning files, by a separate reader */
/*
 * The makers' fields of view, corner to corner: 82 degrees main, 22 telephoto (Google's published specifications): tan 41 over
 * tan 11. What it is with this driver's modes, a phone has to show; lga_cam_tele= says another
 */
#define TELE_ZOOM       447
#define FIRST_GAIN      0x400           /* 4x at half a frame's time: a room, until the reader asks */

static struct {
	bool known;
	uint8_t shift;
	uint32_t order;                         /* sys/hakios.camera.h's bayer */
	struct lga_cam_exposure last;           /* a stream begins as the last one ended */
} learned[LGA_CAMS];

static struct lga_fe_ring receiver;
static uint16_t *frames;
static uint64_t numbered;                       /* frames of the streams before this one: the numbers go on */
static uint32_t full;
static volatile uint32_t wanted = LGA_CAM_MAIN;
static uint32_t streaming = LGA_CAM_MAIN, stream_number;        /* whose frames the ring has */
static volatile bool over;                      /* something did not go off: nothing is switched on any more */
static int telephoto = 2;
SYSCTL_DECL(_kern_hakios);
SYSCTL_INT(_kern_hakios, OID_AUTO, camera_tele, CTLFLAG_RD | CTLFLAG_KERN | CTLFLAG_LOCKED, &telephoto, 0,
    "the telephoto camera: 0 none (or it failed), 2 there");
static int telephoto_zoom = TELE_ZOOM;
SYSCTL_INT(_kern_hakios, OID_AUTO, camera_tele_zoom, CTLFLAG_RD | CTLFLAG_KERN | CTLFLAG_LOCKED, &telephoto_zoom, 0,
    "how much closer the telephoto's picture is than the main camera's, in hundredths");
static int ultrawide = 1;
SYSCTL_INT(_kern_hakios, OID_AUTO, camera_ultrawide, CTLFLAG_RD | CTLFLAG_KERN | CTLFLAG_LOCKED, &ultrawide, 0, "there is an ultra-wide camera");

static uint16_t *
frame_at(const struct lga_cam_view *v, unsigned slot)
{
	return frames + (uint64_t)slot * v->width * v->height;
}

/* ---- what the core asks, all locked ---- */

static bool
live_over(void)
{
	return over;
}

static void
live_look(int32_t slot, struct hakios_camera_frame *f, struct cam_pixels *px)
{
	const struct cam_shot *shot = &hakios_camera_ring.shot[slot];
	const struct lga_cam_mode *m = lga_cam_mode(streaming);
	const struct lga_cam_view v = lga_cam_view(m, full == 0);
	const uint32_t needs = shot->lines + m->margin;
	px->base = (vm_offset_t)frame_at(&v, (unsigned)slot);
	px->line_bytes = v.width * 2;
	px->mark = stream_number;
	f->width = v.width;
	f->height = v.height;
	f->bayer = learned[streaming].order;
	f->black = BLACK;
	f->line_ns = lga_cam_line_ns(m);
	f->gain_unity = 0x100;
	f->gain_max = m->again_most;
	f->frame_lines = needs > m->frame_lines ? needs : m->frame_lines;
	f->frame_lines_min = m->frame_lines;
	f->frame_lines_max = m->frame_lines * 2;
	f->margin = m->margin;
	f->sensor = shot->sensor;
	f->reserved[CAM_HEADER_MODEL] = lga_cam_part(streaming)->id;
	f->focus = hakios_lga_cam_lens_place();
}

static bool
live_still_good(uint64_t mark)
{
	return mark == stream_number && wanted == streaming;
}

static void
live_sensor(uint32_t which)
{
	const unsigned cam = lga_cam_numbered(which);
	if (cam < LGA_CAMS) {
		wanted = cam;
	}
}

static void
live_focus(const struct hakios_camera_command *c)
{
	hakios_lga_cam_lens_ask(c->a);
}

static const char *const programs[] = { "/usr/libexec/cameracaptured", NULL };

static const struct cam_backend backend = {
	.programs = programs, .over = live_over, .look = live_look, .still_good = live_still_good, .sensor = live_sensor, .focus = live_focus,
};

/* ---- the thread ---- */

static bool
wake(void)
{
	return cam_ring_wanted();
}

/* the order of the camera's colours and the place of a sample's bits, from its flat colours, then the lens's picture */
static const char *
learn(struct lga_cam_shoot *s, unsigned cam)
{
	const struct lga_fe_output *out = &receiver.out;
	const char *why = NULL;
	uint64_t number;
	unsigned slot = 0;
	int order = -1;
	for (unsigned i = 0; why == NULL && order < 0 && i < TRIES; i++) {
		why = lga_cam_frame(&receiver, FRAME_WAIT_MS, &slot, &number);
		if (why == NULL) {
			const struct lga_fe_judged j = lga_fe_judge(hakios_lga_cam_pixels(slot, out->stride * out->height), out->stride, out->width, out->height);
			order = lga_cam_order(&j);
			learned[cam].shift = j.shift > 0 ? (uint8_t)j.shift : 0;
			if (order >= 0 || i == TRIES - 1) {
				say("lga_camera: %s: its flat colours are %u %u %u %u, bits %x: order %d%s\n", s->part->name, j.mean[0], j.mean[1],
				    j.mean[2], j.mean[3], j.bits, order, order < 0 ? ", NOT KNOWN: the colours will be wrong" : "");
			}
		}
	}
	if (why == NULL) {
		learned[cam].order = order < 0 ? 0 : (uint32_t)order;
		learned[cam].known = true;
		why = lga_cam_test_over(s->board, s->part);
	}
	for (unsigned i = 0; why == NULL && i < TURN; i++) {
		why = lga_cam_frame(&receiver, FRAME_WAIT_MS, &slot, &number);
	}
	return why;
}

/* frames to the readers until nobody reads or another camera is asked for */
static const char *
serve(struct lga_cam_shoot *s, unsigned cam)
{
	const struct lga_cam_view v = lga_cam_view(s->mode, full == 0);
	const uint32_t bytes = receiver.out.stride * receiver.out.height;
	struct lga_cam_asked exposure = { .now = learned[cam].last };
	uint64_t count = 0;
	unsigned slot, to = 0;
	const char *why = NULL;
	cam_ring_begin();
	while (wanted == cam && cam_ring_wanted()) {
		uint64_t number;
		uint32_t lines, gain;
		bool told = false;
		why = lga_cam_frame(&receiver, FRAME_WAIT_MS, &slot, &number);
		if (why != NULL) {
			break;
		}
		const uint64_t when = mach_absolute_time();
		const struct lga_cam_exposure *was = lga_cam_asked_was(&exposure, number);
		/* the slot after the newest: the oldest, and a reader that is still in it is told to read again (cam_lapped()) */
		lga_cam_take(frame_at(&v, to), hakios_lga_cam_pixels(slot, bytes), receiver.out.stride, &v, learned[cam].shift);
		lck_mtx_lock(&hakios_camera_lock);
		cam_ring_publish((int32_t)to, &(struct cam_shot){ .sequence = numbered + number + 1, .time = when, .lines = was->lines,
		    .again = was->again, .dgain = was->dgain, .sensor = lga_cam_number(cam) });
		if (!exposure.pending) {
			told = cam_ring_manual(&lines, &gain);
		}
		lck_mtx_unlock(&hakios_camera_lock);
		cam_ring_wake();
		(void)cam_ring_manual_over();           /* the last exposure asked for stays: this driver has no other */
		if (told) {
			const uint32_t most = s->mode->frame_lines * 2 - s->mode->margin;
			const struct lga_cam_exposure e = lga_cam_exposure_for(s->mode, lines < most ? lines : most, gain);
			why = lga_cam_expose(s->board, s->part, s->mode, &e);
			if (why != NULL) {
				break;
			}
			lga_cam_asked(&exposure, &e, number);
			learned[cam].last = e;
		}
		hakios_lga_cam_lens_step(s->board);
		to = (to + 1) % CAM_RING_SLOTS;
		count = number + 1;
	}
	numbered += count;
	say("lga_camera: %s: %llu frames, %u lost, the receiver's errors %x; the last exposure %u lines, gain %x\n", s->part->name, count,
	    receiver.lost, receiver.errors, exposure.now.lines, exposure.now.again);
	return why;
}

/* the camera has power and said who it is */
static const char *
stream(struct lga_cam_board *board, unsigned cam)
{
	const struct lga_cam_mode *mode = lga_cam_mode(cam);
	const struct lga_cam_view v = lga_cam_view(mode, full == 0);
	struct lga_cam_shoot s = { .board = board, .part = lga_cam_part(cam), .mode = mode, .ring = &receiver, .test = !learned[cam].known };
	const uint8_t *table = NULL;
	const char *off, *why = mode->table == NULL ? NULL : hakios_lga_cam_table(mode->table, &table);
	if (why == NULL) {
		why = hakios_lga_cam_fe_on(&receiver.fe);
	}
	if (why != NULL) {
		return why;
	}
	if (learned[cam].last.lines == 0) {
		learned[cam].last = lga_cam_exposure_for(mode, mode->frame_lines / 2, FIRST_GAIN);
	}
	lga_cam_shape(&receiver, mode, (uint16_t)v.taken_width, (uint16_t)v.taken_height);
	why = hakios_lga_cam_memory(&receiver, PLACES, receiver.out.stride * receiver.out.height);
	if (why == NULL) {
		hakios_lga_cam_factory(board, cam);
		hakios_lga_cam_lens_begin(board, cam);
		why = lga_cam_start(&s, table, &learned[cam].last);
	}
	if (why == NULL) {
		if (s.test) {
			why = learn(&s, cam);
		}
		if (why == NULL) {
			lck_mtx_lock(&hakios_camera_lock);
			streaming = cam;
			stream_number++;
			lck_mtx_unlock(&hakios_camera_lock);
			why = serve(&s, cam);
		}
		off = lga_cam_stop(&s);
		why = why != NULL ? why : off;
	}
	hakios_lga_cam_lens_end(board);
	off = hakios_lga_cam_fe_off();
	if (off != NULL) {
		over = true;
		say("lga_camera: the front end did not go off: %s\n", off);
	}
	return why != NULL ? why : off;
}

/* one camera up, streaming, and down; false when it failed */
static bool
session(unsigned cam)
{
	struct lga_cam_board *board = hakios_lga_cam_board();
	const struct lga_cam_part *part = lga_cam_part(cam);
	struct lga_cam_state state = { 0, 0 };
	uint16_t id = 0;
	const char *down, *why = hakios_lga_cam_board_rest();
	if (why == NULL) {
		why = lga_cam_up(board, part, &state);
	}
	if (why == NULL) {
		why = hakios_lga_i2c_start(part->bus);
		if (why == NULL) {
			why = lga_cam_ask(board, part, &id);
		}
		if (why == NULL) {
			why = stream(board, cam);
		}
		down = lga_cam_down(board, part, &state);
		if (down != NULL) {
			over = true;
			say("lga_camera: %s did not go off: %s\n", part->name, down);
		}
	}
	lck_mtx_lock(&hakios_camera_lock);
	cam_ring_end();
	lck_mtx_unlock(&hakios_camera_lock);
	if (board->power->chip_open) {
		down = lga_cam_rails_off(board->power);
		if (down != NULL) {
			over = true;
			say("lga_camera: NOT EVERYTHING WENT OFF: %s\n", down);
		}
	}
	if (why != NULL) {
		say("lga_camera: %s: stopped: %s\n", part->name, why);
	}
	return why == NULL && !over;
}

static void
live_thread(void *p __unused, wait_result_t w __unused)
{
	while (!over) {
		cam_ring_wait(wake);
		const unsigned cam = wanted;
		if (session(cam)) {
			continue;
		}
		if (cam == LGA_CAM_TELE) {
			telephoto = 0;                  /* the reader stays on the main camera, and zooms */
		}
		cam_ring_fail();
	}
	say("lga_camera: no camera is switched on any more in this run\n");
	thread_terminate(current_thread());
}

const char *
hakios_lga_cam_live(void)
{
	uint32_t picture = 0, frame = 0;
	thread_t thread;
	const char *why = NULL;
	(void)PE_parse_boot_argn("lga_cam_full", &full, sizeof(full));
	(void)PE_parse_boot_argn("lga_cam_tele", &telephoto_zoom, sizeof(telephoto_zoom));
	why = hakios_lga_i2c_ready(LGA_CAM_POWER_BUS);
	for (unsigned cam = 0; why == NULL && cam < LGA_CAMS; cam++) {
		const struct lga_cam_mode *m = lga_cam_mode(cam);
		const struct lga_cam_view v = lga_cam_view(m, full == 0);
		const uint8_t *table;
		lga_cam_shape(&receiver, m, (uint16_t)v.taken_width, (uint16_t)v.taken_height);
		picture = receiver.out.stride * receiver.out.height > picture ? receiver.out.stride * receiver.out.height : picture;
		frame = v.width * v.height * 2 > frame ? v.width * v.height * 2 : frame;
		if (m->table != NULL && (why = hakios_lga_cam_table(m->table, &table)) != NULL) {
			say("lga_camera: %s has no settings: %s\n", lga_cam_part(cam)->name, why);
			telephoto = cam == LGA_CAM_TELE ? 0 : telephoto;
			why = NULL;                     /* the others may have */
		}
	}
	if (why == NULL) {
		why = hakios_lga_cam_memory(&receiver, PLACES, picture);
	}
	if (why == NULL) {
		frames = hakios_lga_cam_frames(frame * CAM_RING_SLOTS);
		why = frames == NULL ? "no memory for the readers' frames" : NULL;
	}
	if (why == NULL && kernel_thread_start(live_thread, NULL, &thread) != KERN_SUCCESS) {
		why = "no thread for the cameras";
	}
	if (why == NULL) {
		thread_deallocate(thread);
		if (hakios_camera_node_make(&backend) < 0) {
			why = "/dev/hakios-camera could not be made";
		}
	}
	return why;
}
