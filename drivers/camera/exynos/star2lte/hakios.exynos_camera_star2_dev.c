#define HAKIOS_SOC_FIXED
/*
 * hakios.exynos_camera_star2_dev.c: /dev/hakios-camera (open, close, read: the newest frame of the path; write: the
 * commands, the camera asked for). One file of the Galaxy S9+'s camera driver (original port by Anan Jaser):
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
#include "hakios.dev_strict.h"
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
 * /dev/hakios-camera, as the POCO's driver makes it (bsd/sys/hakios.camera.h, the same structure, so that
 * libhakios.media's capture device and camera_test read either): read() waits (a second at the most) for the newest
 * frame not read yet and gives a struct hakios_camera_frame, then the frame as MIPI RAW10 (four pixels in five bytes,
 * 2040 a line: packed here from the WDMA's 16 bits a pixel, line by line, and turned half a turn), GBRG, black level
 * 64; a buffer of the header's size learns the size. write(): HAKIOS_CAMERA_EXPOSURE (a lines, b analog gain; the auto-exposure off while
 * they come, back on two seconds after the last, or at once with a = 0), HAKIOS_CAMERA_SENSOR (there is one camera here: taken, and the frames carry the
 * number asked for, so that a capture device that asks for its back camera gets these frames), HAKIOS_CAMERA_FOCUS
 * (no lens motor: taken, nothing done). EIO once the stream has failed.
 */
#define RAW10_LINE_MAX          (FRAME_W_MAX * 5 / 4)
#define LINE_NS                 (cur->line_ns)          /* front: 10608 clocks of 403.6 MHz */

static LCK_GRP_DECLARE(s9cam_grp, "hakios-exynos-camera");
LCK_MTX_DECLARE(s9cam_lock, &s9cam_grp);       /* the ring's frames' numbers and the commands */
static LCK_MTX_DECLARE(s9read_lock, &s9cam_grp);      /* a reader's copy (the line buffers): never the thread's */
struct slot_info slot_info[RING_SLOTS];
uint64_t stream_newest;          /* the newest frame's number (0: none yet) */
int32_t stream_newest_slot = -1;
static uint64_t stream_given;           /* the newest frame read */
bool stream_running, stream_failed;
uint32_t asked_sensor = 2;       /* the frames' "sensor": 2, the front camera, unless asked for another */
uint32_t manual_lines, manual_again;
bool manual, manual_pending;
uint64_t manual_until;            /* the reader's exposure holds until then: two seconds after its last */
uint32_t stream_readers;
uint32_t cam_always;             /* cam_s9_always */
volatile bool cam_open;          /* /dev/hakios-camera is open */
uint64_t last_read;              /* the time of the last read's start or wake (a reader waiting is a reader) */
static uint8_t pack_line[LINE_BYTES_MAX], packed[RAW10_LINE_MAX];

static int
s9dev_open(__unused dev_t dev, __unused int flags, __unused int type, __unused struct proc *p)
{
	if (shots_closed) {
		return EIO;
	}
	lck_mtx_lock(&s9cam_lock);
	stream_failed = false;  /* (a stream that failed is tried again by the next open) */
	cam_open = true;
	lck_mtx_unlock(&s9cam_lock);
	return 0;
}

static int
s9dev_close(__unused dev_t dev, __unused int flags, __unused int type, __unused struct proc *p)
{
	cam_open = false;       /* (the last close: the stream's thread sees it within a frame) */
	return 0;
}

static int
s9dev_read(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	struct hakios_camera_frame f;
	const struct cam_path *p;
	uint64_t since = mach_absolute_time(), up, running;
	uint32_t w, h;
	int32_t slot;
	int error = 0;

	nanoseconds_to_absolutetime(NSEC_PER_SEC, &running);
	nanoseconds_to_absolutetime(5 * NSEC_PER_SEC, &up);     /* (the camera's power-up, mode and first frames) */
	lck_mtx_lock(&s9cam_lock);
	__atomic_store_n(&last_read, since, __ATOMIC_RELEASE);
	if (!stream_running) {
		wakeup(&last_read);
	}
	while (!stream_failed && (stream_newest_slot < 0 || stream_newest <= stream_given)) {
		struct timespec ts = { 0, 100 * NSEC_PER_MSEC };

		if (mach_absolute_time() - since > (stream_running ? running : up)) {
			lck_mtx_unlock(&s9cam_lock);
			return EAGAIN;
		}
		error = msleep(&stream_newest, &s9cam_lock, PZERO | PCATCH, "hakios-camera", &ts);
		if (error != 0 && error != EWOULDBLOCK) {
			lck_mtx_unlock(&s9cam_lock);
			return error;
		}
		__atomic_store_n(&last_read, mach_absolute_time(), __ATOMIC_RELEASE);
	}
	if (stream_failed) {
		lck_mtx_unlock(&s9cam_lock);
		return EIO;
	}
	slot = stream_newest_slot;
	stream_given = stream_newest;
	/* the stream's path stays as it is while a reader holds a slot (a session ends only when readers are done) */
	p = cur;
	w = p->w;
	h = p->h;
	bzero(&f, sizeof(f));
	memcpy(f.magic, HAKIOS_CAMERA_MAGIC, 8);
	f.header_bytes = sizeof(f);
	f.width = w;
	f.height = h;
	f.stride = w * 5 / 4;
	f.format = 1;
	f.bayer = p->turn ? 3 - (p->bayer & 3) : (p->bayer & 3);       /* (a half turn reverses the pattern's order) */
	f.black = BLACK_LEVEL;
	f.sequence = slot_info[slot].sequence;
	f.time = slot_info[slot].time;
	f.exposure_lines = slot_info[slot].lines;
	f.line_ns = LINE_NS;
	f.gain = slot_info[slot].again * slot_info[slot].dgain / 0x100;
	f.gain_unity = 0x20;
	f.gain_max = again_max;
	f.frame_lines = MODE_LINES;
	f.frame_lines_min = MODE_LINES;
	f.frame_lines_max = MODE_LINES;
	f.margin = MODE_MARGIN;
	f.sensor = p->sensor;           /* the frames' own sensor: a reader that asked for another sees it is not yet */
	f.focus = af_ok ? af_at : HAKIOS_CAMERA_NO_FOCUS;
	stream_readers++;
	lck_mtx_unlock(&s9cam_lock);

	error = uiomove((caddr_t)&f, (int)MIN((user_ssize_t)sizeof(f), uio_resid(uio)), uio);
	/*
	 * the frame, packed a line at a time (one reader at a time: the line buffers are shared); the front camera's turned
	 * half a turn (the S9's front sensor sits a half turn from the iPhone's, and the Camera app showed its frames upside
	 * down); the rear's as the sensor sends it (0x0101 = 3: it mirrors and flips itself, as on Android)
	 */
	lck_mtx_lock(&s9read_lock);
	for (uint32_t y = 0; error == 0 && y < h && uio_resid(uio) > 0; y++) {
		uint32_t row = p->turn ? h - 1 - y : y;

		memcpy(pack_line, (const void *)(buffer + (uint64_t)slot * p->slot_bytes + (uint64_t)row * w * 2), w * 2);
		for (uint32_t x = 0, o = 0; x < w; x += 4, o += 5) {
			uint32_t v[4];

			for (uint32_t k = 0; k < 4; k++) {
				uint32_t q = p->turn ? w - 1 - (x + k) : x + k;

				v[k] = ((uint32_t)pack_line[2 * q] | ((uint32_t)pack_line[2 * q + 1] << 8)) & 0x3ff;
				packed[o + k] = (uint8_t)(v[k] >> 2);
			}
			packed[o + 4] = (uint8_t)((v[0] & 3) | ((v[1] & 3) << 2) | ((v[2] & 3) << 4) | ((v[3] & 3) << 6));
		}
		error = uiomove((caddr_t)packed, (int)MIN((user_ssize_t)(w * 5 / 4), uio_resid(uio)), uio);
	}
	lck_mtx_unlock(&s9read_lock);
	lck_mtx_lock(&s9cam_lock);
	stream_readers--;
	/*
	 * As the S9's read (hakios.exynos_camera_dev.c): the ring is four frames long, the WDMA starts on this frame's slot
	 * again when the third frame after it has ended, and it writes a frame faster than a reader packs one. If it has
	 * finished the slot (the fourth frame after ours has ended, or the third did a whole frame's time ago), the lines
	 * below the point it passed the reader at are the newer frame's: EAGAIN (read again), never given as a frame. (cur
	 * is still this frame's path: a session ends only when its readers are done, and this one is counted until here.)
	 */
	if (error == 0 && stream_running) {
		uint64_t frame_time;

		nanoseconds_to_absolutetime((uint64_t)p->mode_lines * p->line_ns * 15 / 16, &frame_time);
		if (stream_newest >= f.sequence + RING_SLOTS || (stream_newest == f.sequence + RING_SLOTS - 1 &&
		    stream_newest_slot >= 0 && mach_absolute_time() - slot_info[stream_newest_slot].time > frame_time)) {
			error = EAGAIN;
		}
	}
	lck_mtx_unlock(&s9cam_lock);
	wakeup(&stream_readers);
	return error;
}

static int
s9dev_write(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	struct hakios_camera_command c;

	if (uio_resid(uio) < (user_ssize_t)sizeof(c) || uiomove((caddr_t)&c, sizeof(c), uio) != 0) {
		return EINVAL;
	}
	lck_mtx_lock(&s9cam_lock);
	switch (c.command) {
	case HAKIOS_CAMERA_EXPOSURE:
		nanoseconds_to_absolutetime(2 * NSEC_PER_SEC, &manual_until);
		manual_until += mach_absolute_time();
		manual = c.a != 0;
		manual_lines = c.a;
		manual_again = c.b;
		manual_pending = manual;
		break;
	case HAKIOS_CAMERA_SENSOR:
		/*
		 * the front camera (2), the rear one (1) where it is (cam_s9_rear=1), the telephoto (4) where it is (cam_s9_tele=1),
		 * each only if it has not failed this run
		 */
		if (c.a == 2 || (c.a == 1 && cam_rear && !rear_broken) || (c.a == TELE_SENSOR && cam_tele && !tele_broken)) {
			if (c.a != asked_sensor) {
				say("exynos_camera: 7: the reader asks for %s\n", paths[c.a == 1 ? REAR : c.a == TELE_SENSOR ? TELE :
				    FRONT].name);
			}
			asked_sensor = c.a;
		} else {
			static uint32_t refused;

			if (refused++ < 4) {
				say("exynos_camera: 7: sensor %u asked for: not in this run (%s); the frames of sensor %u go on\n", c.a,
				    c.a == 1 ? (rear_broken ? "the rear camera failed earlier" : "cam_s9_rear=0") :
				    c.a == TELE_SENSOR ? (tele_broken ? "the telephoto failed earlier" : "cam_s9_tele=0") :
				    "no such camera", asked_sensor);
			}
		}
		break;
	case HAKIOS_CAMERA_FOCUS:
		/* the lens to c.a (0-1023): written by the stream's thread at the next frame (af_move) */
		/* (HAKIOS_CAMERA_NO_FOCUS is no position: it would clamp to 1023, the macro end) */
		if (c.a != HAKIOS_CAMERA_NO_FOCUS) {
			af_pending = c.a > 1023 ? 1023 : c.a;
		}
		break;
	case HAKIOS_CAMERA_KEEP:
		break;
	default:
		lck_mtx_unlock(&s9cam_lock);
		return EINVAL;
	}
	lck_mtx_unlock(&s9cam_lock);
	return 0;
}

/*
 * hakios_dev_strict=1 (drivers/core/hakios.platform.c): /dev/hakios-camera is opened only by root and by
 * mediaserverd, the capture stack's host (libhakios.media.dylib)
 */
static const char *const s9dev_open_programs[] = { "/usr/sbin/mediaserverd", NULL };

static int
s9dev_open_strict(dev_t dev, int flags, int type, struct proc *p)
{
	if (hakios_dev_open_check("/dev/hakios-camera", s9dev_open_programs) != 0) {
		return EPERM;
	}
	return s9dev_open(dev, flags, type, p);
}

static const struct cdevsw s9dev_cdevsw = {
	.d_open = s9dev_open_strict, .d_close = s9dev_close, .d_read = s9dev_read, .d_write = s9dev_write,
	.d_ioctl = eno_ioctl, .d_stop = eno_stop, .d_reset = eno_reset, .d_select = eno_select,
	.d_mmap = eno_mmap, .d_strategy = eno_strat, .d_type = 0
};

void
s9dev_make(void)
{
	int major = cdevsw_add(-1, &s9dev_cdevsw);

	if (major < 0 || devfs_make_node(makedev(major, 0), DEVFS_CHAR, UID_ROOT, GID_WHEEL, 0666, "hakios-camera") == NULL) {
		say("exynos_camera: 7: /dev/hakios-camera could not be made (%d)\n", major);
		return;
	}
	say("exynos_camera: 7: /dev/hakios-camera made (major %d): the frames as the POCO's driver gives them\n", major);
}

#endif /* HAKIOS_DEVICE_IS_STAR2LTE */
