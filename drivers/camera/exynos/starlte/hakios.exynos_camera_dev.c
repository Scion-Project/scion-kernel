#define HAKIOS_SOC_FIXED
/*
 * hakios.exynos_camera_dev.c: /dev/hakios-camera (open, close, read: the newest frame; write: the commands) and
 * selfread, the kernel's own reader for tests. One file of the Galaxy S9's camera driver: hakios.exynos_camera.c says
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
#include "hakios.dev_strict.h"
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
 * /dev/hakios-camera, as the POCO's driver makes it (bsd/sys/hakios.camera.h, the same structure, so that
 * libhakios.media's capture device and camera_test read either): read() waits (a second at the most) for the newest
 * frame not read yet and gives a struct hakios_camera_frame, then the frame as MIPI RAW10 (four pixels in five bytes,
 * 2040 a line: packed here from the WDMA's 16 bits a pixel, line by line, and turned half a turn), GBRG, black level
 * 64; a buffer of the header's size learns the size. write(): HAKIOS_CAMERA_EXPOSURE (a lines, b analog gain; the auto-exposure off while
 * they come, back on two seconds after the last, or at once with a = 0), HAKIOS_CAMERA_SENSOR (one camera in the run: taken, and the frames carry the
 * number asked for, so that a capture device that asks for its back camera gets these frames; with cam_switch=1 the other
 * camera: THE SWITCH, above, and the frames carry the number of the camera that took them), HAKIOS_CAMERA_FOCUS
 * (taken, nothing done, and the frames say HAKIOS_CAMERA_NO_FOCUS; with cam_af=4 the lens's driver, hakios.ak737x.c,
 * takes it and the frames carry the lens's position). EIO once the stream has failed.
 */
#define RAW10_LINE              (FRAME_W * 5 / 4)       /* 2040 */
#define LINE_NS                 line_ns                 /* 26283: 10608 clocks of 403.6 MHz (the front's) */
static LCK_MTX_DECLARE(s9read_lock, &s9cam_grp);      /* a reader's copy (the line buffers): never the thread's */
static uint64_t stream_given;           /* the newest frame read */
static uint64_t read_wc, read_pack, read_out, read_n;     /* where a read()'s time goes (selfread says) */
static uint32_t stream_overtaken;       /* reads refused: the WDMA came round to the frame's slot before it was read out */
static uint8_t pack_line[MAX_W * 2], packed[MAX_W * 5 / 4];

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
	uint64_t since = mach_absolute_time(), up, running, generation;
	uint32_t w, h, line_bytes, raw10_line;
	vm_offset_t slot_off;
	uint32_t xform;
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
	/*
	 * The frame's geometry as it is now, for the copy below (outside the lock): it changes only between two streams, when
	 * no reader holds a slot (stream_session()'s end), and with cam_switch=1 a change asked while this one copies makes the
	 * read EAGAIN (camsw_reader_ok() below)
	 */
	w = FRAME_W;
	h = FRAME_H;
	xform = frame_xform;
	line_bytes = LINE_BYTES;
	raw10_line = RAW10_LINE;
	slot_off = (vm_offset_t)((uint64_t)slot * SLOT_BYTES);
	generation = camsw.generation;
	bzero(&f, sizeof(f));
	memcpy(f.magic, HAKIOS_CAMERA_MAGIC, 8);
	f.header_bytes = sizeof(f);
	f.width = FRAME_W;
	f.height = FRAME_H;
	f.stride = RAW10_LINE;
	f.format = 1;
	f.bayer = (cam_bayer & 3) ^ (xform & 3);        /* (reversed below: half a turn, 3, reverses the pattern's order) */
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
	f.sensor = cam_switch ? slot_info[slot].sensor : asked_sensor;
	f.focus = cam_af ? hakios_ak737x_focus() : HAKIOS_CAMERA_NO_FOCUS;
	stream_readers++;
	lck_mtx_unlock(&s9cam_lock);

	error = uiomove((caddr_t)&f, (int)MIN((user_ssize_t)sizeof(f), uio_resid(uio)), uio);
	/*
	 * the frame, packed a line at a time (one reader at a time: the line buffers are shared), turned half a turn: the
	 * S9's front sensor sits a half turn from the iPhone's, and the Camera app showed its frames upside down
	 */
	lck_mtx_lock(&s9read_lock);
	if (buffer_cached != 0 && uio_resid(uio) > 0) {
		vm_offset_t start = buffer_cached + slot_off;

		for (vm_offset_t line = start; line < start + (uint64_t)h * line_bytes; line += 64) {
			__asm__ volatile ("dc ivac, %0" : : "r" (line) : "memory");
		}
		__asm__ volatile ("dsb sy" : : : "memory");
	}
	for (uint32_t y = 0; error == 0 && y < h && uio_resid(uio) > 0; y++) {
		uint64_t t0 = mach_absolute_time(), t1, t2;

		memcpy(pack_line, (const void *)((buffer_cached ? buffer_cached : buffer) + slot_off +
		    (uint64_t)(xform & 2 ? h - 1 - y : y) * line_bytes), line_bytes);
		t1 = mach_absolute_time();
		for (uint32_t x = 0, o = 0; x < w; x += 4, o += 5) {
			uint32_t v[4];

			for (uint32_t k = 0; k < 4; k++) {
				uint32_t p = xform & 1 ? w - 1 - (x + k) : x + k;

				v[k] = ((uint32_t)pack_line[2 * p] | ((uint32_t)pack_line[2 * p + 1] << 8)) & 0x3ff;
				packed[o + k] = (uint8_t)(v[k] >> 2);
			}
			packed[o + 4] = (uint8_t)((v[0] & 3) | ((v[1] & 3) << 2) | ((v[2] & 3) << 4) | ((v[3] & 3) << 6));
		}
		t2 = mach_absolute_time();
		error = uiomove((caddr_t)packed, (int)MIN((user_ssize_t)raw10_line, uio_resid(uio)), uio);
		read_wc += t1 - t0;
		read_pack += t2 - t1;
		read_out += mach_absolute_time() - t2;
	}
	read_n++;
	lck_mtx_unlock(&s9read_lock);
	lck_mtx_lock(&s9cam_lock);
	stream_readers--;
	/*
	 * The ring is four frames long: the WDMA starts on this frame's slot again when the third frame after it has ended,
	 * and it writes a frame faster than a reader packs one. If it has finished the slot (the fourth frame after ours has
	 * ended, or the third did a whole frame's time ago), it passed the reader on the way down and the lines below that
	 * point are the newer frame's: the read is refused (EAGAIN: read again), never given as a frame.
	 */
	if (error == 0 && stream_running) {
		uint64_t frame_time;

		nanoseconds_to_absolutetime((uint64_t)MODE_LINES * LINE_NS * 15 / 16, &frame_time);
		if (stream_newest >= f.sequence + RING_SLOTS || (stream_newest == f.sequence + RING_SLOTS - 1 &&
		    stream_newest_slot >= 0 && mach_absolute_time() - slot_info[stream_newest_slot].time > frame_time)) {
			stream_overtaken++;
			error = EAGAIN;
		}
	}
	if (error == 0 && cam_switch && !camsw_reader_ok(&camsw, generation)) {
		error = EAGAIN;         /* the other camera was asked for while this frame was copied out: not given */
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
		if (cam_switch) {
			switch_ask(c.a, "the reader");  /* (the stream's thread does the change: THE SWITCH, above) */
		} else if (c.a <= 3) {
			asked_sensor = c.a;     /* one camera in the run: its frames carry the number asked for */
		}
		break;
	case HAKIOS_CAMERA_FOCUS:
		if (cam_af) {
			hakios_ak737x_ask(c.a, c.b, c.c, c.d);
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
 * hakios_dev_strict=1 (drivers/core/hakios.platform.c): /dev/hakios-camera is opened only by root and by the capture
 * stack's host: mediaserverd on iOS 16.5 (libhakios.media.dylib), cameracaptured on iOS 27 (tools/ios27/camera, cam.dylib)
 */
static const char *const s9dev_open_programs[] = { "/usr/sbin/mediaserverd", "/usr/libexec/cameracaptured", NULL };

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
	uint32_t got = 0, again = 0, bad = 0, overtaken0 = stream_overtaken, overtaken = stream_overtaken;
	uint64_t wc0 = read_wc, pack0 = read_pack, out0 = read_out, n0 = read_n, reads;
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
		if (error == EAGAIN && stream_overtaken != overtaken) {
			overtaken = stream_overtaken;   /* (a frame the WDMA overtook: not a frame, read again) */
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
	reads = read_n - n0;
	if (reads != 0) {
		say("exynos_camera: selfread: where a read's time went, a frame, over %llu reads: %llu ms copying the lines out of "
		    "the frame's %s mapping (%u bytes a frame), %llu ms packing them to RAW10, %llu ms handing %u bytes to "
		    "the reader; no conversion besides\n", reads, absolutetime_ms(read_wc - wc0) / reads,
		    buffer_cached ? "cached" : "uncached", FRAME_W * 2 * FRAME_H,
		    absolutetime_ms(read_pack - pack0) / reads, absolutetime_ms(read_out - out0) / reads, RAW10_LINE * FRAME_H);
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
