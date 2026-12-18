#define HAKIOS_SOC_FIXED
/*
 * hakios.exynos_camera_stream.c: the stream's state machine: start and stop, a frame of the sensor, the switch between
 * the cameras (and kern.hakios.camera_switch), the session, the loop, everything down. One file of the Galaxy S9's
 * camera driver: hakios.exynos_camera.c says what the driver does, hakios.exynos_camera_internal.h what each file
 * owns.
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
bool hakios_ak737x_frame(vm_offset_t raw, uint32_t stride, uint32_t width, uint32_t height, uint64_t number, bool settled);
void hakios_ak737x_closed(void);
bool hakios_ak737x_searching(void);
void hakios_s9rear_poll(uint64_t frame);

void
stream_stop(void)
{
	if (!streaming) {
		return;
	}
	if (!cam_rear) {
		(void)sensor_put(0x0104, 0x00, 1);
		(void)sensor_put(0x6028, 0x4000, 2);
	}
	(void)sensor_put(0x0100, 0x00, 1);
	streaming = false;
	say("exynos_camera: the sensor told to stop streaming (0x0100 = 0)\n");
}
static uint32_t shot_slot;               /* the ring's slot of the frame taken */

/* the link up and the ring given to the WDMA, then the sensor streaming; false if a step failed */
static bool
stream_start(void)
{
	uint8_t frames = 0xff;
	uint64_t until;

	phy_setup();
	say("exynos_camera: 5: %s reset and set up again; the ring filled; VC0's WDMA on, its eight frame pointers on "
	    "the ring's %u slots of %u bytes\n", csis_name, RING_SLOTS, SLOT_BYTES);
	if (!link_setup()) {
		return false;
	}
	dma_common();
	buffer_fill();
	ring_written = 0;
	ring_checks = 0;
	wr(wdma, DMA_CTRL, rd(wdma, DMA_CTRL) & ~DMA_FRAMEPTR_MASK);
	for (uint32_t i = 0; i < 8; i++) {
		wr(wdma, DMA_ADDR(i), (uint32_t)(buffer_pa + (uint64_t)(i % RING_SLOTS) * SLOT_BYTES));
	}
	wr(wdma, VCMN + VCMN_INT_SRC, rd(wdma, VCMN + VCMN_INT_SRC));
	dma_on = true;
	wr(wdma, DMA_CTRL, rd(wdma, DMA_CTRL) | DMA_ON | DMA_UPDT_PTR_EN);
	say("exynos_camera: 5: the link on (UPDATE_SHADOW, D-PHY, clock lane, no Q-channel, CSI_EN)\n");
	wr(csis, CSIS_CMN_CTRL, rd(csis, CSIS_CMN_CTRL) | CMN_UPDATE_SHADOW);
	wr(csis, CSIS_CMN_CTRL, rd(csis, CSIS_CMN_CTRL) & ~CMN_PHY_SEL);
	wr(csis, CSIS_PHY_CMN_CTRL, rd(csis, CSIS_PHY_CMN_CTRL) | PHY_ENABLE_CLK);
	wr(csis, CSIS_CMN_CTRL, rd(csis, CSIS_CMN_CTRL) & ~CMN_QCHANNEL_EN);
	wr(csis, CSIS_CMN_CTRL, rd(csis, CSIS_CMN_CTRL) | CMN_CSI_EN);
	if (cam_rear) {
		say("exynos_camera: 5: STREAM ON: 0x0100 = 0x0103 (16 bits: mode_select 1, image_orientation 3)\n");
		streaming = true;
		if (!sensor_put(0x0100, 0x0103, 2)) {
			return false;
		}
	} else {
		say("exynos_camera: 5: STREAM ON: 0x0104 = 0, 8 ms, 0x6028 = 0x4000, 0x0100 = 1, 0x0216 = 0\n");
		if (!sensor_put(0x0104, 0x00, 1)) {
			return false;
		}
		delay_for_interval(8, NSEC_PER_MSEC);
		streaming = true;
		if (!sensor_put(0x6028, 0x4000, 2) || !sensor_put(0x0100, 0x01, 1) || !sensor_put(0x0216, 0x00, 1)) {
			return false;
		}
	}
	nanoseconds_to_absolutetime(300 * NSEC_PER_MSEC, &until);
	until += mach_absolute_time();
	while (mach_absolute_time() < until) {
		if (sensor_get(0x0005, &frames, 1) == 0 && frames != 0xff) {
			break;
		}
		delay_for_interval(2, NSEC_PER_MSEC);
	}
	say("exynos_camera: 5: the sensor's frame count %#x (0xff: not streaming); PHY_STATUS %#x\n", frames,
	    rd(csis, CSIS_PHY_STATUS));
	return true;
}

/* the sensor stopped and seen to be (frame count 0xff), the WDMA's frame dropped, the link down, the WDMA idle */
static void
frames_halt(void)
{
	uint8_t frames = 0xff;
	uint64_t until;

	stream_stop();
	nanoseconds_to_absolutetime(300 * NSEC_PER_MSEC, &until);
	until += mach_absolute_time();
	while (mach_absolute_time() < until) {
		if (sensor_get(0x0005, &frames, 1) == 0 && frames == 0xff) {
			break;
		}
		delay_for_interval(2, NSEC_PER_MSEC);
	}
	say("exynos_camera: 5: the sensor's frame count %#x after the stop\n", frames);
	dma_abort();
	dma_log("5");
	link_stop();
	if (!dma_quiet()) {
		say("exynos_camera: 5: the WDMA still reads active (ACT_CTRL %#x): no more DMA into the buffer this run\n",
		    rd(wdma, DMA_ACT_CTRL));
		buffer_busy = true;
	}
}

/*
 * One frame of the sensor's: the mode, the ring, streaming; the auto-exposure over up to cam_s9_ae_frames frames
 * (measured on every third one); the frame where the green is at the aim (or the last) is the one taken: the WDMA
 * off, streaming off, `frame' the ring's slot that holds it.
 */
bool
sensor_frame(void)
{
	uint32_t ends = 0, last, stride, measure_at = 2, limit = cam_ae ? cam_ae_frames : 2;
	uint64_t until, start, per_frame;
	struct meter m = { { 0, 0, 0 }, 0, 0 };
	int slot = -1, taken = -1;

	frame_ends = 0;
	dma_errors = 0;
	if (mmu_translating()) {
		say("exynos_camera: 5: the SysMMU is on (MMU_CTRL %#x): no DMA\n", rd(mmu, MMU_CTRL));
		return false;
	}
	if (!buffer_get() || !mode_load() || !stream_start()) {
		return false;
	}
	start = mach_absolute_time();
	nanoseconds_to_absolutetime(200 * NSEC_PER_MSEC, &per_frame);
	until = start + per_frame * 3;          /* the first frame: the stream's start */
	while (ends < limit + 4) {
		slot = frame_wait(until, 0);
		if (slot < 0) {
			break;
		}
		ends++;
		until = mach_absolute_time() + per_frame;
		if (ends < measure_at) {
			continue;
		}
		meter(buffer + (uint64_t)slot * SLOT_BYTES, &m);
		if (ends <= 6 || ends >= limit) {
			say("exynos_camera: 5: frame %u (slot %d, CSIS1 FRM_CNT_CH0 %u): green %u, red %u, blue %u of %u (aim %u), "
			    "%u per mille clipped; exposure %u lines, gain %#x, digital %#x\n", ends, slot,
			    rd(csis, CSIS_FRM_CNT_CH0), m.mean[1], m.mean[0], m.mean[2], 1023 - BLACK_LEVEL, AE_AIM, m.clipped,
			    ae_lines, ae_again, ae_dgain);
		}
		if (!cam_ae || ends >= limit || ae_step(&m, false)) {
			taken = slot;
			break;
		}
		measure_at = ends + 3;
	}
	dma_stop();
	frame_ends = ends;
	say("exynos_camera: 5: %u frame end(s) in %llu ms, %u with the WDMA's FIFO error; the frame taken: %u (slot %d), "
	    "exposure %u lines (%u us), gain %#x, digital %#x; the WDMA off; streaming off\n", ends,
	    absolutetime_ms(mach_absolute_time() - start), dma_errors, ends, taken, ae_lines,
	    (uint32_t)((uint64_t)ae_lines * line_ns / 1000), ae_again, ae_dgain);
	frames_halt();
	if (taken < 0) {
		taken = slot;
	}
	if (taken < 0) {
		say("exynos_camera: 5: no frame end\n");
		return false;
	}
	shot_slot = (uint32_t)taken;
	frame = buffer + (uint64_t)shot_slot * SLOT_BYTES;
	last = buffer_report("5");
	if (last == 0) {
		say("exynos_camera: 5: nothing reached the buffer\n");
		return false;
	}
	stride = last / FRAME_H;
	patch_mean(stride < LINE_BYTES ? LINE_BYTES : stride);
	return ends > 0;
}

/* everything a run or a shot switched on, off again (the DMA first); the buffer is reused, never given back */
void
all_down(void)
{
	dma_stop();
	stream_stop();
	if (powered) {
		power_down();
	}
	isp_down();
	if (buffer != 0 && (dma_on || pattern_on || !dma_quiet())) {
		say("exynos_camera: the WDMA was not seen to stop: no more DMA into %#llx this run\n", buffer_pa);
		buffer_busy = true;
	}
}
#define STREAM_IDLE_MS          2000                    /* a stream goes down this long after the last read */

LCK_GRP_DECLARE(s9cam_grp, "hakios-exynos-camera");
LCK_MTX_DECLARE(s9cam_lock, &s9cam_grp);       /* the ring's frames' numbers and the commands */
struct slot_info slot_info[RING_SLOTS];
uint64_t stream_newest;          /* the newest frame's number (0: none yet) */
int32_t stream_newest_slot = -1;
bool stream_running, stream_failed;
uint32_t asked_sensor = 2;       /* the frames' "sensor": 2, the front camera, unless asked for another */
uint32_t manual_lines, manual_again;
bool manual, manual_pending;
uint64_t manual_until;            /* the reader's exposure holds until then: two seconds after its last */
uint32_t stream_readers;
uint32_t cam_always;             /* cam_s9_always */
volatile bool cam_open;          /* /dev/hakios-camera is open */
uint64_t last_read;              /* the time of the last read's start or wake (a reader waiting is a reader) */
static uint64_t switch_asked_at;        /* cam_switch=1: when the change of camera under way was asked */
static uint32_t switch_step, switch_ms; /* the switch's last step said (THE SWITCH, above), the last one's time in ms */

/* the switch: the other camera asked for (write()'s HAKIOS_CAMERA_SENSOR, the console's sysctl); s9cam_lock held */
void
switch_ask(uint32_t which, const char *who)
{
	enum camsw_answer answer = camsw_ask(&camsw, which);

	if (answer == CAMSW_ASKED) {
		stream_newest_slot = -1;        /* the ring's frames are the other camera's: none of them is given from now on */
		switch_asked_at = mach_absolute_time();
		switch_step = 1;
		say("exynos_camera: switch: 1: %s asks for %s (sensor %u)%s; changes asked %u\n", who, camsw_name(which), which,
		    stream_running ? ": no more frames of the stream that runs are given, it ends at its next frame" :
		    ": the next stream is its", camsw.asks);
	} else if (answer == CAMSW_REFUSED && camsw.refused <= 4) {
		say("exynos_camera: switch: %s asks for sensor %u: %s; the frames of %s go on\n", who, which,
		    which == CAMSW_REAR ? "the rear camera is not offered in this run (the lines at the start)" :
		    "no such camera on this phone", camsw_name(camsw.asked));
	}
}

/*
 * kern.hakios.camera_switch: the switch's counters, and `sensor' (write 1 or 2: the console's HAKIOS_CAMERA_SENSOR, as a
 * reader's; read: the camera asked for). Only with cam_switch=1 and once /dev/hakios-camera is there.
 */
SYSCTL_DECL(_kern_hakios);
SYSCTL_NODE(_kern_hakios, OID_AUTO, camera_switch, CTLFLAG_RW | CTLFLAG_LOCKED, 0, "the Galaxy S9's two cameras in one run (hakios.exynos_camera.c, cam_switch=1)");
SYSCTL_UINT(_kern_hakios_camera_switch, OID_AUTO, asked, CTLFLAG_RD | CTLFLAG_KERN | CTLFLAG_LOCKED, &camsw.asks, 0, "changes of camera asked");
SYSCTL_UINT(_kern_hakios_camera_switch, OID_AUTO, done, CTLFLAG_RD | CTLFLAG_KERN | CTLFLAG_LOCKED, &camsw.done, 0, "changes that gave their first frame");
SYSCTL_UINT(_kern_hakios_camera_switch, OID_AUTO, failed, CTLFLAG_RD | CTLFLAG_KERN | CTLFLAG_LOCKED, &camsw.failed, 0, "changes whose camera did not come up: both cameras off, readers given EIO");
SYSCTL_UINT(_kern_hakios_camera_switch, OID_AUTO, superseded, CTLFLAG_RD | CTLFLAG_KERN | CTLFLAG_LOCKED, &camsw.superseded, 0, "changes whose stream ended before its first frame (another change, or no reader)");
SYSCTL_UINT(_kern_hakios_camera_switch, OID_AUTO, refused, CTLFLAG_RD | CTLFLAG_KERN | CTLFLAG_LOCKED, &camsw.refused, 0, "asks for a camera this run does not have");
SYSCTL_UINT(_kern_hakios_camera_switch, OID_AUTO, dropped, CTLFLAG_RD | CTLFLAG_KERN | CTLFLAG_LOCKED, &camsw.dropped, 0, "frames copied out by a reader and not given: a change was asked meanwhile");
SYSCTL_UINT(_kern_hakios_camera_switch, OID_AUTO, step, CTLFLAG_RD | CTLFLAG_KERN | CTLFLAG_LOCKED, &switch_step, 0, "the last step of a change said in the log (1 asked ... 8 done)");
SYSCTL_UINT(_kern_hakios_camera_switch, OID_AUTO, ms, CTLFLAG_RD | CTLFLAG_KERN | CTLFLAG_LOCKED, &switch_ms, 0, "the last change's time from the ask to the other camera's first frame, in ms");

static int
camera_switch_sensor_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1, arg2)
	int value = (int)camsw.asked, error = sysctl_handle_int(oidp, &value, 0, req);

	if (error != 0 || req->newptr == USER_ADDR_NULL) {
		return error;
	}
	if (!cam_switch || !stream_live) {
		return ENODEV;
	}
	lck_mtx_lock(&s9cam_lock);
	switch_ask((uint32_t)value, "the console (kern.hakios.camera_switch.sensor)");
	lck_mtx_unlock(&s9cam_lock);
	return 0;
}
SYSCTL_PROC(_kern_hakios_camera_switch, OID_AUTO, sensor, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_KERN | CTLFLAG_LOCKED, 0, 0,
    camera_switch_sensor_sysctl, "I", "write 1 (the rear camera) or 2 (the front): as a reader's HAKIOS_CAMERA_SENSOR; read: the camera asked for");

/* a stream is wanted: always (cam_s9_always), for a camshot, or by a reader that has read lately */
static bool
stream_wanted(void)
{
	uint64_t idle;

	nanoseconds_to_absolutetime(STREAM_IDLE_MS * NSEC_PER_MSEC, &idle);
	return __atomic_load_n(&shot_asked, __ATOMIC_ACQUIRE) || (!stream_failed && (cam_always ||
	       (cam_open && mach_absolute_time() - __atomic_load_n(&last_read, __ATOMIC_ACQUIRE) < idle)));
}

/* one stream: the camera up, the frames coming until nobody wants them, everything down again; false if it failed */
static bool
stream_session(void)
{
	uint64_t start, until, wait, log_at, ten, frm_base, frm_last = 0, frm_now;
	uint64_t log_frames = 0, seen = 0, lost = 0, next_meter = 4;
	uint32_t timeouts = 0;
	struct meter m = { { 0, 0, 0 }, 0, 0 };
	static uint64_t numbered;       /* the frames of the earlier streams: the numbers go on */
	bool ok = false, ae_near = false, lens_holds, changing = false, change = false;
	int slot;

	if (cam_switch) {
		/* the camera asked for: nothing is powered and no reader holds a slot (the end of the last stream, below) */
		lck_mtx_lock(&s9cam_lock);
		change = camsw_session_begin(&camsw);
		if (change) {
			side_set(camsw.now == CAMSW_REAR);
			switch_step = 5;
			say("exynos_camera: switch: 5: %s's way in: %s, %u lanes, %u x %u (%llu ms since the ask)\n", cam_name,
			    csis_name, cam_lanes, FRAME_W, FRAME_H, absolutetime_ms(mach_absolute_time() - switch_asked_at));
		}
		lck_mtx_unlock(&s9cam_lock);
	}
	say("exynos_camera: 7: THE STREAM: %s up, %u x %u RAW10 at 30 frames a second into the ring (%u slots of %u bytes at "
	    "%#llx), the auto-exposure %s\n", cam_name, FRAME_W, FRAME_H, RING_SLOTS, SLOT_BYTES, MEM_PA, cam_ae ? "on" : "off");
	dma_errors = 0;
	if (change) {
		switch_step = 6;
		say("exynos_camera: switch: 6: %s's power-up, its ID, the ISPPRE domain, %s's D-PHY\n", cam_name, csis_name);
	}
	if (!sensor_up() || !isp_up() || mmu_translating()) {
		goto down;
	}
	phy_on();
	if (change) {
		switch_step = 7;
		say("exynos_camera: switch: 7: %s's mode, the link and the ring\n", cam_name);
	}
	if (!buffer_get() || !mode_load() || !stream_start()) {
		goto down;
	}
	frm_base = rd(csis, CSIS_FRM_CNT_CH0);
	start = log_at = mach_absolute_time();
	nanoseconds_to_absolutetime(300 * NSEC_PER_MSEC, &wait);
	nanoseconds_to_absolutetime(10 * NSEC_PER_SEC, &ten);
	log_at += ten;
	lck_mtx_lock(&s9cam_lock);
	stream_running = true;
	lck_mtx_unlock(&s9cam_lock);
	while (!shots_closed && stream_wanted()) {
		if (cam_switch && __atomic_load_n(&camsw.asked, __ATOMIC_ACQUIRE) != camsw.now) {
			changing = true;        /* the other camera: this stream ends (no frame of it given since the ask) */
			break;
		}
		until = mach_absolute_time() + wait;
		slot = frame_wait(until, 1000);
		if (slot < 0) {
			say("exynos_camera: 7: no frame end in 300 ms (CSIS1 INT_SRC0 %#x, FRM_CNT_CH0 %u; WDMA ACT_CTRL %#x)\n",
			    rd(csis, CSIS_INT_SRC0), rd(csis, CSIS_FRM_CNT_CH0), rd(wdma, DMA_ACT_CTRL));
			if (++timeouts >= 5) {
				break;
			}
			continue;
		}
		timeouts = 0;
		frm_now = (uint32_t)(rd(csis, CSIS_FRM_CNT_CH0) - (uint32_t)frm_base);
		frm_now = frm_now <= frm_last ? frm_last + 1 : frm_now;
		lost += frm_now - frm_last - 1;
		frm_last = frm_now;
		seen++;
		lck_mtx_lock(&s9cam_lock);
		if (cam_switch && !camsw_publish_ok(&camsw)) {
			lck_mtx_unlock(&s9cam_lock);
			changing = true;        /* asked while the frame came: not put in the ring */
			break;
		}
		if (cam_switch && camsw_published(&camsw)) {
			switch_ms = (uint32_t)absolutetime_ms(mach_absolute_time() - switch_asked_at);
			switch_step = 8;
			say("exynos_camera: switch: 8: %s'S FIRST FRAME (%u x %u, frame %llu) %u ms after the ask: the change is done "
			    "(%u done, %u failed)\n", camsw.now == CAMSW_REAR ? "THE REAR CAMERA" : "THE FRONT CAMERA", FRAME_W, FRAME_H,
			    numbered + frm_now, switch_ms, camsw.done, camsw.failed);
		}
		slot_info[slot].sensor = camsw.now;
		slot_info[slot].sequence = numbered + frm_now;
		slot_info[slot].time = mach_absolute_time();
		slot_info[slot].lines = ae_lines;
		slot_info[slot].again = ae_again;
		slot_info[slot].dgain = ae_dgain;
		stream_newest = numbered + frm_now;
		stream_newest_slot = slot;
		if (manual_pending) {
			uint32_t l = manual_lines, a = manual_again;

			manual_pending = false;
			lck_mtx_unlock(&s9cam_lock);
			l = l < 2 ? 2 : (l > MODE_LINES - MODE_MARGIN ? MODE_LINES - MODE_MARGIN : l);
			a = a < again_min ? again_min : (a > again_max ? again_max : a);
			(void)exposure_put(l, a, 0x100);
		} else {
			lck_mtx_unlock(&s9cam_lock);
		}
		wakeup(&stream_newest);
		if (manual && mach_absolute_time() > manual_until) {
			manual = false;         /* the reader that asked has gone quiet: the kernel's own exposure again */
			say("exynos_camera: 7: no exposure asked for two seconds: the auto-exposure again\n");
		}
		/* the lens's turn (cam_af): while it searches, the exposure is left as it is */
		lens_holds = cam_af && hakios_ak737x_frame(buffer + (uint64_t)slot * SLOT_BYTES, LINE_BYTES, FRAME_W, FRAME_H,
		    frm_now, ae_near);
		if (cam_rear) {
			hakios_s9rear_poll(frm_now);    /* the OIS's and the aperture's sysctls */
		}
		if (cam_ae && !manual && !lens_holds && frm_now >= next_meter) {
			meter(buffer + (uint64_t)slot * SLOT_BYTES, &m);
			ae_near = ae_step(&m, true);
			next_meter = frm_now + (ae_near ? 6 : 3);
		}
		if (__atomic_load_n(&shot_asked, __ATOMIC_ACQUIRE) && (seen >= cam_ae_frames || !cam_ae) &&
		    (!cam_af || seen >= cam_ae_frames + 240 || !hakios_ak737x_searching())) {
			/* camshot: the newest frame out of the ring (the auto-exposure has had its frames, and with cam_af the lens
			 * its search, eight seconds at the most), then the picture */
			memcpy((void *)(buffer + STILL_OFF), (const void *)(buffer + (uint64_t)slot * SLOT_BYTES), SLOT_BYTES);
			frame = buffer + STILL_OFF;
			frame_last = FRAME_H * LINE_BYTES;
			if (cam_af) {
				hakios_ak737x_shot(frame, LINE_BYTES, FRAME_W, FRAME_H);
			}
			say("exynos_camera: camshot %u: frame %llu of the stream (slot %d; exposure %u lines, gain %#x, digital "
			    "%#x)\n", ++n_camshots, frm_now, slot, ae_lines, ae_again, ae_dgain);
			shot_send(shot_n, false);
			__atomic_store_n(&shot_asked, 0, __ATOMIC_RELEASE);
			__atomic_store_n(&shot_ready, 1, __ATOMIC_RELEASE);
		}
		if (mach_absolute_time() >= log_at) {
			uint64_t ms = absolutetime_ms(mach_absolute_time() - start), frames = frm_now - log_frames;

			meter(buffer + (uint64_t)slot * SLOT_BYTES, &m);

			say("exynos_camera: 7: the stream: frame %llu after %llu ms, %llu.%02llu frames a second over the last ten "
			    "seconds; %llu seen, %llu lost (the thread busy), %u with the WDMA's FIFO error; exposure %u lines, gain "
			    "%#x, digital %#x%s; green %u (aim %u)\n", frm_now, ms, frames / 10, frames * 10 % 100, seen, lost,
			    dma_errors, ae_lines, ae_again, ae_dgain, manual ? " (asked)" : "", m.mean[1], AE_AIM);
			log_frames = frm_now;
			log_at += ten;
		}
	}
	ok = timeouts < 5;
	numbered += frm_last;
	if (changing) {
		switch_step = 2;
		say("exynos_camera: switch: 2: %s's stream stops: no more frames into the ring, the sensor stopped, the WDMA's "
		    "frame aborted, %s down\n", cam_name, csis_name);
	}
	dma_stop();
	frames_halt();
	say("exynos_camera: 7: the stream ends (%s): %llu frames, %llu seen, %llu lost, %u FIFO errors\n",
	    changing ? "the other camera is asked for" : ok ? "nobody reads" : "no frames", frm_last, seen, lost, dma_errors);
down:
	if (cam_af) {
		hakios_ak737x_closed();
	}
	if (changing) {
		switch_step = 3;
		say("exynos_camera: switch: 3: %s powered down in its own order, then %s's D-PHY and the ISPPRE domain\n",
		    cam_name, csis_name);
	}
	all_down();
	lck_mtx_lock(&s9cam_lock);
	stream_running = false;
	stream_newest_slot = -1;        /* (the ring's frames are old by the next stream) */
	while (stream_readers != 0) {
		struct timespec ts = { 0, 10 * NSEC_PER_MSEC };

		(void)msleep(&stream_readers, &s9cam_lock, PZERO, "hakios-camera", &ts);
	}
	if (cam_switch) {
		if (changing) {
			switch_step = 4;
			say("exynos_camera: switch: 4: %s is off and no reader holds a frame of it (%s: %s, %s)\n", cam_name,
			    powered ? "NOT POWERED DOWN" : "powered down", domain_up ? "the ISPPRE domain left on (found on, or the "
			    "lines above)" : "the ISPPRE domain off",
			    broken ? "a supply's write did not read back: no more writing in this run" : "every write read back");
		}
		if (camsw_session_end(&camsw, ok)) {
			say("exynos_camera: switch: FAILED at step %u (%s): everything is down again, BOTH cameras are off; readers get "
			    "EIO until the next open (%u failed of %u asked)\n", switch_step, cam_name, camsw.failed, camsw.asks);
		}
	}
	lck_mtx_unlock(&s9cam_lock);
	return ok;
}

/* the thread's wait for a stream to be wanted: a read wakes it, a camshot (or the run's end) is seen within 50 ms */
static void
stream_wait(void)
{
	lck_mtx_lock(&s9cam_lock);
	while (!shots_closed && !stream_wanted()) {
		struct timespec ts = { 0, 50 * NSEC_PER_MSEC };

		(void)msleep(&last_read, &s9cam_lock, PZERO, "hakios-camera-idle", &ts);
	}
	lck_mtx_unlock(&s9cam_lock);
}

/* the streams, one after another as they are wanted, until the run ends; readers get EIO from one that failed */
void
stream_loop(void)
{
	for (stream_wait(); !shots_closed; stream_wait()) {
		if (stream_session()) {
			continue;
		}
		lck_mtx_lock(&s9cam_lock);
		stream_failed = true;
		lck_mtx_unlock(&s9cam_lock);
		wakeup(&stream_newest);
		if (__atomic_load_n(&shot_asked, __ATOMIC_ACQUIRE)) {
			shot_failed("the stream did not come up (the lines above)");
			__atomic_store_n(&shot_asked, 0, __ATOMIC_RELEASE);
			__atomic_store_n(&shot_ready, 1, __ATOMIC_RELEASE);
		}
	}
	lck_mtx_lock(&s9cam_lock);
	stream_failed = true;
	lck_mtx_unlock(&s9cam_lock);
	wakeup(&stream_newest);
	__atomic_store_n(&stream_done, 1, __ATOMIC_RELEASE);
}

void
shot_loop(void)
{
	if (broken) {
		say("exynos_camera: camshot: not taken in this run (a write to the S2MPB02 did not read back)\n");
		return;
	}
	say("exynos_camera: 6: CAMSHOT READY: the USB console's \"camshot [N]\" (tools/usb-shot.py --cam) powers the front "
	    "camera up, takes one frame and powers it down again; \"camshot N tp\": CSIS1's test pattern instead\n");
	__atomic_store_n(&shot_ready, 1, __ATOMIC_RELEASE);
	while (!shots_closed) {
		if (!__atomic_load_n(&shot_asked, __ATOMIC_ACQUIRE)) {
			delay_for_interval(20, NSEC_PER_MSEC);
			continue;
		}
		if (broken || buffer_busy) {
			say("usb: camshot failed: %s\n", broken ? "a write to the S2MPB02 did not read back earlier in this run" :
			    "the WDMA was not seen to stop earlier in this run");
		} else {
			shot_run(shot_n, shot_pattern != 0);
		}
		__atomic_store_n(&shot_asked, 0, __ATOMIC_RELEASE);
		__atomic_store_n(&shot_ready, 1, __ATOMIC_RELEASE);
	}
}

#endif /* HAKIOS_DEVICE_IS_STAR2LTE */
