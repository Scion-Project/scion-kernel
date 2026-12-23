// SPDX-License-Identifier: MIT-0
/*
 * hakios.camera_node.c: /dev/hakios-camera, as every phone's camera driver gives it (sys/hakios.camera.h is what a program
 * sees of it; hakios.camera_core.h, the back end behind it).
 *
 *   open()   a stream that failed is tried again
 *   read()   waits (a second at the most, five while the camera comes up) for the newest frame not read yet: a struct
 *            hakios_camera_frame, then the frame as MIPI RAW10. A buffer of the header's size learns the size. EAGAIN: no
 *            frame, or one that was overwritten or became another camera's while it was copied: read again. EIO: the
 *            stream has failed
 *   write()  a struct hakios_camera_command: the exposure (the auto-exposure is off while they come and for two seconds
 *            after the last, back on at once with no lines), the camera, the lens
 */
#include <kern/clock.h>
#include <kern/locks.h>
#include <libkern/libkern.h>
#include <mach/mach_time.h>
#include <miscfs/devfs/devfs.h>
#include <sys/conf.h>
#include <sys/systm.h>
#include <sys/uio.h>
#include "hakios.dev_strict.h"
#include "hakios.camera_core.h"

#define ring    hakios_camera_ring

static LCK_GRP_DECLARE(node_grp, "hakios-camera-node");
static LCK_MTX_DECLARE(node_copy_lock, &node_grp);     /* a reader's copy (the line buffers): never the back end's thread's */
static const struct cam_backend *backend;
static uint8_t line_in[CAM_LINE_PIXELS * 2], line_out[CAM_RAW10_BYTES(CAM_LINE_PIXELS)];

static int
node_open(dev_t dev, int flags, int type, struct proc *p)
{
#pragma unused(dev, flags, type, p)
	if (hakios_dev_open_check(HAKIOS_CAMERA_DEVICE, backend->programs) != 0) {
		return EPERM;
	}
	if (backend->over()) {
		return EIO;
	}
	lck_mtx_lock(&hakios_camera_lock);
	ring.failed = false;
	ring.open = true;
	lck_mtx_unlock(&hakios_camera_lock);
	return 0;
}

static int
node_close(dev_t dev, int flags, int type, struct proc *p)
{
#pragma unused(dev, flags, type, p)
	ring.open = false;      /* (the last close: the back end's thread sees it within a frame) */
	return 0;
}

/* locked: until there is a frame not read yet; 0, EAGAIN, EIO, or a signal's error */
static int
node_frame_wait(void)
{
	uint64_t since = mach_absolute_time(), up, running;

	nanoseconds_to_absolutetime(NSEC_PER_SEC, &running);
	nanoseconds_to_absolutetime(5 * NSEC_PER_SEC, &up);     /* (the camera's power-up, mode and first frames) */
	__atomic_store_n(&ring.last_read, since, __ATOMIC_RELEASE);
	if (!ring.running) {
		wakeup(&ring.last_read);
	}
	while (!ring.failed && (ring.newest_slot < 0 || ring.newest <= ring.given)) {
		struct timespec ts = { 0, 100 * NSEC_PER_MSEC };
		int error;

		if (mach_absolute_time() - since > (ring.running ? running : up)) {
			return EAGAIN;
		}
		error = msleep(&ring.newest, &hakios_camera_lock, PZERO | PCATCH, "hakios-camera", &ts);
		if (error != 0 && error != EWOULDBLOCK) {
			return error;
		}
		__atomic_store_n(&ring.last_read, mach_absolute_time(), __ATOMIC_RELEASE);
	}
	return ring.failed ? EIO : 0;
}

/* the newest frame's header, and where its pixels are, locked */
static void
node_header(struct hakios_camera_frame *f, struct cam_pixels *px)
{
	const struct cam_shot *shot = &ring.shot[ring.newest_slot];

	bzero(f, sizeof(*f));
	bzero(px, sizeof(*px));
	memcpy(f->magic, HAKIOS_CAMERA_MAGIC, 8);
	f->header_bytes = sizeof(*f);
	f->format = 1;
	f->sequence = shot->sequence;
	f->time = shot->time;
	f->exposure_lines = shot->lines;
	f->gain = shot->again * shot->dgain / 0x100;
	backend->look(ring.newest_slot, f, px);
	f->stride = CAM_RAW10_BYTES(f->width);
	f->bayer = cam_bayer_turn(f->bayer, px->turn);
}

/* the frame, a line at a time (one reader at a time: the line buffers are shared) */
static int
node_copy(const struct hakios_camera_frame *f, const struct cam_pixels *px, struct uio *uio)
{
	const uint32_t w = f->width, h = f->height;
	int error = 0;

	lck_mtx_lock(&node_copy_lock);
#if defined(__arm64__) || defined(__aarch64__)
	if (px->cached && uio_resid(uio) > 0) {
		/* what the caches hold of the slot is older than what the DMA wrote */
		for (vm_offset_t at = px->base; at < px->base + (uint64_t)h * px->line_bytes; at += 64) {
			__asm__ volatile ("dc ivac, %0" : : "r" (at) : "memory");
		}
		__asm__ volatile ("dsb sy" : : : "memory");
	}
#endif
	for (uint32_t y = 0; error == 0 && y < h && uio_resid(uio) > 0; y++) {
		uint32_t row = px->turn & CAM_TURN_FLIP ? h - 1 - y : y;
		uint64_t t0 = mach_absolute_time(), t1, t2;

		memcpy(line_in, (const void *)(px->base + (uint64_t)row * px->line_bytes), (size_t)w * 2);
		t1 = mach_absolute_time();
		cam_raw10_line(line_out, line_in, w, px->turn & CAM_TURN_MIRROR);
		t2 = mach_absolute_time();
		error = uiomove((caddr_t)line_out, (int)MIN((user_ssize_t)f->stride, uio_resid(uio)), uio);
		ring.t_copy += t1 - t0;
		ring.t_pack += t2 - t1;
		ring.t_out += mach_absolute_time() - t2;
	}
	ring.reads++;
	lck_mtx_unlock(&node_copy_lock);
	return error;
}

/* the hardware came round to this frame's slot before it was all copied, locked */
static bool
node_lapped(const struct hakios_camera_frame *f)
{
	uint64_t frame_time, since;

	if (!ring.running) {
		return false;
	}
	nanoseconds_to_absolutetime((uint64_t)f->frame_lines_min * f->line_ns * 15 / 16, &frame_time);
	since = ring.newest_slot >= 0 ? mach_absolute_time() - ring.shot[ring.newest_slot].time : 0;
	return cam_lapped(f->sequence, ring.newest, CAM_RING_SLOTS, since, frame_time);
}

static int
node_read(dev_t dev, struct uio *uio, int ioflag)
{
#pragma unused(dev, ioflag)
	struct hakios_camera_frame f;
	struct cam_pixels px;
	int error;

	lck_mtx_lock(&hakios_camera_lock);
	error = node_frame_wait();
	if (error != 0) {
		lck_mtx_unlock(&hakios_camera_lock);
		return error;
	}
	ring.given = ring.newest;
	node_header(&f, &px);
	if (f.width > CAM_LINE_PIXELS) {
		lck_mtx_unlock(&hakios_camera_lock);
		return EIO;
	}
	ring.readers++;
	lck_mtx_unlock(&hakios_camera_lock);

	error = uiomove((caddr_t)&f, (int)MIN((user_ssize_t)sizeof(f), uio_resid(uio)), uio);
	if (error == 0) {
		error = node_copy(&f, &px, uio);
	}

	lck_mtx_lock(&hakios_camera_lock);
	ring.readers--;
	if (error == 0 && node_lapped(&f)) {
		ring.lapped++;
		error = EAGAIN;
	}
	if (error == 0 && backend->still_good != NULL && !backend->still_good(px.mark)) {
		error = EAGAIN;
	}
	lck_mtx_unlock(&hakios_camera_lock);
	wakeup(&ring.readers);
	return error;
}

static int
node_write(dev_t dev, struct uio *uio, int ioflag)
{
#pragma unused(dev, ioflag)
	struct hakios_camera_command c;
	int error = 0;

	if (uio_resid(uio) < (user_ssize_t)sizeof(c) || uiomove((caddr_t)&c, sizeof(c), uio) != 0) {
		return EINVAL;
	}
	lck_mtx_lock(&hakios_camera_lock);
	switch (c.command) {
	case HAKIOS_CAMERA_EXPOSURE:
		nanoseconds_to_absolutetime(CAM_MANUAL_MS * NSEC_PER_MSEC, &ring.manual_until);
		ring.manual_until += mach_absolute_time();
		ring.manual = c.a != 0;
		ring.manual_lines = c.a;
		ring.manual_again = c.b;
		ring.manual_pending = ring.manual;
		break;
	case HAKIOS_CAMERA_SENSOR:
		backend->sensor(c.a);
		break;
	case HAKIOS_CAMERA_FOCUS:
		backend->focus(&c);
		break;
	case HAKIOS_CAMERA_KEEP:
		break;
	default:
		error = EINVAL;
		break;
	}
	lck_mtx_unlock(&hakios_camera_lock);
	return error;
}

static const struct cdevsw node_cdevsw = {
	.d_open = node_open, .d_close = node_close, .d_read = node_read, .d_write = node_write,
	.d_ioctl = eno_ioctl, .d_stop = eno_stop, .d_reset = eno_reset, .d_select = eno_select,
	.d_mmap = eno_mmap, .d_strategy = eno_strat, .d_type = 0
};

int
hakios_camera_node_make(const struct cam_backend *b)
{
	int major;

	backend = b;
	major = cdevsw_add(-1, &node_cdevsw);
	if (major < 0 || devfs_make_node(makedev(major, 0), DEVFS_CHAR, UID_ROOT, GID_WHEEL, 0666, "hakios-camera") == NULL) {
		return -1;
	}
	return major;
}
