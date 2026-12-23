#define HAKIOS_SOC_FIXED
/*
 * hakios.exynos_camera_dev.c: what /dev/hakios-camera (drivers/camera/core) asks of this phone, and selfread, the
 * kernel's own reader for tests. One file of the Galaxy S9's camera driver: hakios.exynos_camera.c says
 * what the driver does, hakios.exynos_camera_internal.h what each file owns.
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
#include <sys/fcntl.h>
#include <sys/sysctl.h>
#include <sys/vnode.h>
#include <kern/kalloc.h>
#include <vm/vm_kern.h>
#include <sys/hakios.exynos_soc.h>
#include <sys/hakios.xnu.h>
#include "hakios.exynos_camera_switch.h"
#include "hakios.exynos_gpio.h"
#include "hakios.exynos_camera_hw.h"
#include "hakios.exynos_camera_math.h"
#ifndef HAKIOS_DEVICE_IS_STAR2LTE

#include "hakios.exynos_camera_internal.h"
uint32_t hakios_ak737x_focus(void);
void hakios_ak737x_ask(uint32_t a, uint32_t b, uint32_t c, uint32_t d);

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
 * /dev/hakios-camera is the camera core's (drivers/camera/core/hakios.camera_node.c). Its frames here: 1632 x 1224 of the
 * front camera, turned half a turn, or 2016 x 1512 of the rear one; black level 64. HAKIOS_CAMERA_SENSOR: with one camera in
 * the run it is taken, and the frames carry the number asked for, so that a capture device that asks for its back camera
 * gets these frames; with cam_switch=1 the other camera (THE SWITCH, above), and the frames carry the number of the camera
 * that took them. HAKIOS_CAMERA_FOCUS: taken, nothing done, and the frames say HAKIOS_CAMERA_NO_FOCUS; with cam_af=4 the
 * lens's driver, hakios.ak737x.c, takes it and the frames carry the lens's position.
 */
#define RAW10_LINE              (FRAME_W * 5 / 4)       /* 2040 */
#define LINE_NS                 line_ns                 /* 26283: 10608 clocks of 403.6 MHz (the front's) */

/* a slot's frame, as the core gives it (locked). It changes only between two streams, when no reader holds a slot */
static void
s9_look(int32_t slot, struct hakios_camera_frame *f, struct cam_pixels *px)
{
	px->base = (buffer_cached ? buffer_cached : buffer) + (vm_offset_t)((uint64_t)slot * SLOT_BYTES);
	px->line_bytes = LINE_BYTES;
	px->turn = frame_xform;
	px->cached = buffer_cached != 0;
	px->mark = camsw.generation;
	f->width = FRAME_W;
	f->height = FRAME_H;
	f->bayer = cam_bayer;
	f->black = BLACK_LEVEL;
	f->line_ns = LINE_NS;
	f->gain_unity = 0x20;
	f->gain_max = again_max;
	f->frame_lines = f->frame_lines_min = f->frame_lines_max = MODE_LINES;
	f->margin = MODE_MARGIN;
	f->sensor = cam_switch ? hakios_camera_ring.shot[slot].sensor : asked_sensor;
	f->focus = cam_af ? hakios_ak737x_focus() : HAKIOS_CAMERA_NO_FOCUS;
}

/* with cam_switch=1 the other camera may have been asked for while a frame was copied out: it is not given */
static bool
s9_still_good(uint64_t generation)
{
	return !cam_switch || camsw_reader_ok(&camsw, generation);
}

static void
s9_sensor(uint32_t which)
{
	if (cam_switch) {
		switch_ask(which, "the reader");        /* (the stream's thread does the change: THE SWITCH, above) */
	} else if (which <= 3) {
		asked_sensor = which;   /* one camera in the run: its frames carry the number asked for */
	}
}

static void
s9_focus(const struct hakios_camera_command *c)
{
	if (cam_af) {
		hakios_ak737x_ask(c->a, c->b, c->c, c->d);
	}
}

static bool
s9_over(void)
{
	return shots_closed != 0;
}

/*
 * hakios_dev_strict=1 (drivers/core/hakios.platform.c): /dev/hakios-camera is opened only by root and by the capture
 * stack's host: mediaserverd on iOS 16.5 (libhakios.media.dylib), cameracaptured on iOS 27 (tools/ios27/camera, cam.dylib)
 */
static const char *const s9_programs[] = { "/usr/sbin/mediaserverd", "/usr/libexec/cameracaptured", NULL };

static const struct cam_backend s9_backend = {
	.programs = s9_programs, .over = s9_over, .look = s9_look, .still_good = s9_still_good, .sensor = s9_sensor, .focus = s9_focus,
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

/*
 * ---- cam_s9_selfread=N: the device read from inside the kernel, as a program would read it ----
 *
 * /dev/hakios-camera opened by its path and read through VFS (vnode_open, vn_rdwr into kernel memory, vnode_close):
 * the same open(), read() and close() of this file as a process's. For a kernel whose user space has no reader yet.
 */
static int selfread_ask;        /* frames asked for (the boot-arg's, then the sysctl's) */
uint32_t selfread_focus, selfread_x = 512, selfread_y = 512, selfread_switch;
SYSCTL_DECL(_kern_hakios);
SYSCTL_INT(_kern_hakios, OID_AUTO, camera_selfread, CTLFLAG_RW | CTLFLAG_KERN | CTLFLAG_LOCKED, &selfread_ask, 0, "set to N in a run with cam_s9_selfread=: N frames of /dev/hakios-camera read from inside the kernel (hakios.exynos_camera.c)");

static void
selfread_command(vnode_t vp, vfs_context_t ctx, uint32_t command, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
	struct hakios_camera_command cmd = { .command = command, .bytes = 0, .a = a, .b = b, .c = c, .d = d };
	int resid = 0, error;

	error = vn_rdwr(UIO_WRITE, vp, (caddr_t)&cmd, (int)sizeof(cmd), 0, UIO_SYSSPACE, 0, vfs_context_ucred(ctx), &resid,
	    vfs_context_proc(ctx));
	say("exynos_camera: selfread: %s written to the device (a %#x, b %u, c %u, d %u): %s (%d)\n",
	    command == HAKIOS_CAMERA_SENSOR ? "HAKIOS_CAMERA_SENSOR" : "HAKIOS_CAMERA_FOCUS", a, b, c, d,
	    error == 0 ? "taken" : "refused", error);
}

/* the size a frame of this sensor has (cam_switch=1's check of every header): 0 for no camera of this phone */
static bool
selfread_size_ok(const struct hakios_camera_frame *f)
{
	uint32_t w = f->sensor == CAMSW_REAR ? 2016 : f->sensor == CAMSW_FRONT ? 1632 : 0;
	uint32_t h = f->sensor == CAMSW_REAR ? 1512 : 1224;

	return w != 0 && f->width == w && f->height == h && f->stride == w * 5 / 4;
}

static void
selfread_run(uint32_t frames)
{
	/* (with cam_switch=1 room for the larger camera's frame, the rear one's: either may come) */
	const int bytes = (int)(sizeof(struct hakios_camera_frame) + (cam_switch ? (size_t)2016 * 5 / 4 * 1512 :
	    (size_t)RAW10_LINE * FRAME_H));
	uint32_t expect = 0, wrong = 0, switches = 0, first_of_new = 0;
	uint64_t switch_at = 0;
	vfs_context_t ctx = vfs_context_kernel();
	struct hakios_camera_frame *f;
	uint64_t start, first = 0, last = 0, gaps = 0, ms;
	uint32_t got = 0, again = 0, bad = 0, overtaken0 = hakios_camera_ring.lapped, overtaken = hakios_camera_ring.lapped;
	uint64_t wc0 = hakios_camera_ring.t_copy, pack0 = hakios_camera_ring.t_pack, out0 = hakios_camera_ring.t_out, n0 = hakios_camera_ring.reads, reads;
	vnode_t vp = NULLVP;
	uint8_t *data;
	int error;

	data = kalloc_data((vm_size_t)bytes, Z_WAITOK);
	if (data == NULL) {
		say("exynos_camera: selfread: no memory for a frame (%d bytes)\n", bytes);
		return;
	}
	error = vnode_open(HAKIOS_CAMERA_DEVICE, FREAD | FWRITE, 0, 0, &vp, ctx);
	if (error != 0) {
		say("exynos_camera: selfread: %s cannot be opened (%d)\n", HAKIOS_CAMERA_DEVICE, error);
		kfree_data(data, (vm_size_t)bytes);
		return;
	}
	say("exynos_camera: selfread: %s opened from inside the kernel; %u frames to read, %d bytes each (the header, then "
	    "%u x %u MIPI RAW10)\n", HAKIOS_CAMERA_DEVICE, frames, bytes, FRAME_W, FRAME_H);
	f = (struct hakios_camera_frame *)(void *)data;
	start = mach_absolute_time();
	while (got < frames && again < (switch_at != 0 ? 8u : 4u) && !shots_closed) {
		int resid = bytes;

		error = vn_rdwr(UIO_READ, vp, (caddr_t)data, bytes, 0, UIO_SYSSPACE, 0, vfs_context_ucred(ctx), &resid,
		    vfs_context_proc(ctx));
		if (error == EAGAIN && hakios_camera_ring.lapped != overtaken) {
			overtaken = hakios_camera_ring.lapped;   /* (a frame the WDMA overtook: not a frame, read again) */
			continue;
		}
		if (error == EAGAIN) {
			again++;                /* (no frame in the read's own wait: the camera coming up) */
			continue;
		}
		if (error != 0) {
			say("exynos_camera: selfread: read failed (%d) after %u frames\n", error, got);
			break;
		}
		again = 0;
		if (cam_switch) {
			/* a frame is the camera asked for, of that camera's size, and as long as its header says */
			bool size_ok = selfread_size_ok(f) && resid == bytes - (int)(sizeof(*f) + (size_t)f->stride * f->height);

			bad += memcmp(f->magic, HAKIOS_CAMERA_MAGIC, 8) != 0 || !size_ok;
			if (expect == 0) {
				expect = f->sensor;
			} else if (f->sensor != expect) {
				if (wrong++ < 8) {
					say("exynos_camera: selfread: WRONG: frame %u (sequence %llu) is sensor %u's (%u x %u) after sensor %u "
					    "was asked for\n", got + 1, f->sequence, f->sensor, f->width, f->height, expect);
				}
			} else if (switch_at != 0) {
				say("exynos_camera: selfread: the first frame of sensor %u (%u x %u, sequence %llu) %llu ms after the ask\n",
				    f->sensor, f->width, f->height, f->sequence, absolutetime_ms(mach_absolute_time() - switch_at));
				switch_at = 0;
				first_of_new++;
			}
		} else {
			bad += memcmp(f->magic, HAKIOS_CAMERA_MAGIC, 8) != 0 || f->width != FRAME_W || f->height != FRAME_H ||
			    resid != 0;
		}
		if (got == 0) {
			first = f->sequence;
		} else {
			gaps += f->sequence > last ? f->sequence - last - 1 : 0;
		}
		last = f->sequence;
		got++;
		if (selfread_focus && got == 150) {
			selfread_command(vp, ctx, HAKIOS_CAMERA_FOCUS, 600, 0, 0, 0);
		} else if (selfread_focus && got == 200) {
			selfread_command(vp, ctx, HAKIOS_CAMERA_FOCUS, HAKIOS_CAMERA_NO_FOCUS, 1, selfread_x, selfread_y);
		}
		if (cam_switch && selfread_switch != 0 && got % selfread_switch == 0 && got < frames && expect != 0) {
			/* the Camera app's button: the other camera */
			expect = expect == CAMSW_REAR ? CAMSW_FRONT : CAMSW_REAR;
			switches++;
			switch_at = mach_absolute_time();
			selfread_command(vp, ctx, HAKIOS_CAMERA_SENSOR, expect, ~0u, 0, 0);
		}
		if (got == 1 || got % 30 == 0 || got == frames || (selfread_focus && got >= 150 && got < 290 && got % 10 == 0)) {
			uint32_t sum = 0;

			for (int i = (int)sizeof(*f); i < bytes; i += 4099) {
				sum += data[i];
			}
			say("exynos_camera: selfread: frame %u: sequence %llu, %d bytes, %u x %u, exposure %u lines, gain %u, focus %d, "
			    "a sum over its bytes %u; %llu ms since the open\n", got, f->sequence, bytes - resid, f->width, f->height,
			    f->exposure_lines, f->gain, (int)f->focus, sum, absolutetime_ms(mach_absolute_time() - start));
		}
	}
	ms = absolutetime_ms(mach_absolute_time() - start);
	say("exynos_camera: selfread: %u FRAMES READ THROUGH %s in %llu ms (%llu.%llu a second, the camera's power-up "
	    "counted), sequence %llu to %llu, %llu of the stream's not read in between, %u with a bad header or short, %u "
	    "reads refused because the WDMA overtook them\n", got,
	    HAKIOS_CAMERA_DEVICE, ms, ms ? (uint64_t)got * 1000 / ms : 0, ms ? (uint64_t)got * 10000 / ms % 10 : 0, first, last,
	    gaps, bad, overtaken - overtaken0);
	if (cam_switch) {
		say("exynos_camera: selfread: the switch: %u change(s) asked, %u gave the other camera's frames, %u frame(s) WRONG "
		    "(another camera's after the ask); the driver's counters: %u asked, %u done, %u failed, %u frames dropped\n",
		    switches, first_of_new, wrong, camsw.asks, camsw.done, camsw.failed, camsw.dropped);
	}
	reads = hakios_camera_ring.reads - n0;
	if (reads != 0) {
		say("exynos_camera: selfread: where a read's time went, a frame, over %llu reads: %llu ms copying the lines out of "
		    "the frame's %s mapping (%u bytes a frame), %llu ms packing them to RAW10, %llu ms handing %u bytes to "
		    "the reader; no conversion besides\n", reads, absolutetime_ms(hakios_camera_ring.t_copy - wc0) / reads,
		    buffer_cached ? "cached" : "uncached", FRAME_W * 2 * FRAME_H,
		    absolutetime_ms(hakios_camera_ring.t_pack - pack0) / reads, absolutetime_ms(hakios_camera_ring.t_out - out0) / reads, RAW10_LINE * FRAME_H);
	}
	(void)vnode_close(vp, FREAD | FWRITE, ctx);
	kfree_data(data, (vm_size_t)bytes);
}

void
selfread_thread(void *arg, __unused wait_result_t result)
{
	delay_for_interval(30, NSEC_PER_SEC);           /* the boot's rush over, /dev there */
	__atomic_store_n(&selfread_ask, (int)(uintptr_t)arg, __ATOMIC_RELEASE);
	while (!shots_closed) {
		int n = __atomic_exchange_n(&selfread_ask, 0, __ATOMIC_ACQ_REL);

		if (n > 0) {
			selfread_run(n > 3000 ? 3000 : (uint32_t)n);
		} else {
			delay_for_interval(250, NSEC_PER_MSEC);
		}
	}
	thread_terminate(current_thread());
}

#endif /* HAKIOS_DEVICE_IS_STAR2LTE */
