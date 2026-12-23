#define HAKIOS_SOC_FIXED
/*
 * hakios.exynos_camera_star2_dev.c: what /dev/hakios-camera (drivers/camera/core) asks of this phone: the path's
 * newest frame, the camera asked for, the lens. One file of the Galaxy S9+'s camera driver (original port by Anan Jaser):
 * hakios.exynos_camera_star2.c says what the driver does, hakios.exynos_camera_star2_internal.h what each file owns.
 */
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_time.h>
#include <mach/mach_types.h>
#include <mach/vm_param.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.exynos_hsi2c.h>
#include <sys/hakios.input.h>
#include <kern/locks.h>
#include <miscfs/devfs/devfs.h>
#include <sys/conf.h>
#include <sys/hakios.camera.h>
#include <sys/hakios.exynos9810_mem.h>
#include <sys/hakios.physmap.h>
#include <sys/systm.h>
#include <sys/uio.h>
#include <vm/vm_kern.h>
#include <sys/hakios.exynos_soc.h>
#include <sys/hakios.xnu.h>
#include <sys/sysctl.h>
#ifdef HAKIOS_DEVICE_IS_STAR2LTE
#include "hakios.exynos_gpio.h"
#include "hakios.exynos_camera_hw.h"
#include "hakios.exynos_camera_math.h"

#include "hakios.exynos_camera_star2_internal.h"

/* cam_s9=6: after the boot's run, the thread stays for the console's camshots (one at a time) */
/*
 * ---- cam_s9=7: the stream, and /dev/hakios-camera ----
 *
 * The sensor streams for the rest of the run into the ring (four slots, the WDMA's frame pointers in turn); each
 * frame end is taken by the camera's thread, which polls the WDMA every millisecond (no interrupt is wired), gives
 * the frame its number (CSIS1's frame counter: frames the thread was too busy to see are counted as lost, not
 * renumbered), meters every third frame and steps the exposure half-way to the aim (cam_s9_ae=0: as asked). Every
 * ten seconds the log says the frame rate and how many were lost. camshot copies the newest frame out of the ring to
 * the still (the ring has three frames' grace, 100 ms, for the copy) and makes the picture from there.
 *
 * /dev/hakios-camera is the camera core's (drivers/camera/core/hakios.camera_node.c). The frames carry the number of the
 * camera that took them, so that a reader that asked for another sees it is not there yet; black level 64.
 */
#define LINE_NS                 (cur->line_ns)          /* front: 10608 clocks of 403.6 MHz */

uint32_t asked_sensor = 2;       /* the frames' "sensor": 2, the front camera, unless asked for another */
uint32_t cam_always;             /* cam_s9_always */

/* a slot's frame, as the core gives it (locked). The stream's path stays as it is while a reader holds a slot */
static void
s9_look(int32_t slot, struct hakios_camera_frame *f, struct cam_pixels *px)
{
	px->base = buffer + (vm_offset_t)((uint64_t)slot * cur->slot_bytes);
	px->line_bytes = LINE_BYTES;
	/*
	 * the front camera's is turned half a turn (its sensor sits a half turn from the iPhone's, and the Camera app showed its
	 * frames upside down); the rear's is as the sensor sends it (0x0101 = 3: it mirrors and flips itself, as on Android)
	 */
	px->turn = cur->turn ? CAM_TURN_HALF : 0;
	f->width = cur->w;
	f->height = cur->h;
	f->bayer = cur->bayer;
	f->black = BLACK_LEVEL;
	f->line_ns = LINE_NS;
	f->gain_unity = 0x20;
	f->gain_max = again_max;
	f->frame_lines = f->frame_lines_min = f->frame_lines_max = MODE_LINES;
	f->margin = MODE_MARGIN;
	f->sensor = cur->sensor;        /* the frames' own sensor: a reader that asked for another sees it is not yet */
	f->focus = af_ok ? af_at : HAKIOS_CAMERA_NO_FOCUS;
}

static void
s9_sensor(uint32_t which)
{
	/*
	 * the front camera (2), the rear one (1) where it is (cam_s9_rear=1), the telephoto (4) where it is (cam_s9_tele=1),
	 * each only if it has not failed this run
	 */
	if (which == 2 || (which == 1 && cam_rear && !rear_broken) || (which == TELE_SENSOR && cam_tele && !tele_broken)) {
		if (which != asked_sensor) {
			say("exynos_camera: 7: the reader asks for %s\n", paths[which == 1 ? REAR : which == TELE_SENSOR ? TELE :
			    FRONT].name);
		}
		asked_sensor = which;
	} else {
		static uint32_t refused;

		if (refused++ < 4) {
			say("exynos_camera: 7: sensor %u asked for: not in this run (%s); the frames of sensor %u go on\n", which,
			    which == 1 ? (rear_broken ? "the rear camera failed earlier" : "cam_s9_rear=0") :
			    which == TELE_SENSOR ? (tele_broken ? "the telephoto failed earlier" : "cam_s9_tele=0") :
			    "no such camera", asked_sensor);
		}
	}
}

static void
s9_focus(const struct hakios_camera_command *c)
{
	/* the lens to c->a (0-1023): written by the stream's thread at the next frame (af_move) */
	/* (HAKIOS_CAMERA_NO_FOCUS is no position: it would clamp to 1023, the macro end) */
	if (c->a != HAKIOS_CAMERA_NO_FOCUS) {
		af_pending = c->a > 1023 ? 1023 : c->a;
	}
}

static bool
s9_over(void)
{
	return shots_closed != 0;
}

/*
 * hakios_dev_strict=1 (drivers/core/hakios.platform.c): /dev/hakios-camera is opened only by root and by
 * mediaserverd, the capture stack's host (libhakios.media.dylib)
 */
static const char *const s9_programs[] = { "/usr/sbin/mediaserverd", NULL };

static const struct cam_backend s9_backend = {
	.programs = s9_programs, .over = s9_over, .look = s9_look, .sensor = s9_sensor, .focus = s9_focus,
};

void
s9dev_make(void)
{
	int major = hakios_camera_node_make(&s9_backend);

	if (major < 0) {
		say("exynos_camera: 7: /dev/hakios-camera could not be made (%d)\n", major);
		return;
	}
	say("exynos_camera: 7: /dev/hakios-camera made (major %d): the frames as the POCO's driver gives them\n", major);
}

#endif /* HAKIOS_DEVICE_IS_STAR2LTE */
