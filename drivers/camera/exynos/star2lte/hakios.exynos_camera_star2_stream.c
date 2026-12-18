#define HAKIOS_SOC_FIXED
/*
 * hakios.exynos_camera_star2_stream.c: the stream's state machine: start and stop, a frame of the sensor, the session
 * (the path chosen per session), the loop (a failed rear or tele marked broken, the front instead), everything down.
 * One file of the Galaxy S9+'s camera driver (original port by Anan Jaser): hakios.exynos_camera_star2.c says what the
 * driver does, hakios.exynos_camera_star2_internal.h what each file owns.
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

void
stream_stop(void)
{
	if (!streaming) {
		return;
	}
	if (cur == &paths[REAR]) {
		(void)sensor_put(0x0100, 0x00, 1);      /* sensor_2l3_cis_stream_off */
		streaming = false;
		say("exynos_camera: rear: the sensor told to stop streaming (0x0100 = 0)\n");
		return;
	}
	if (cur == &paths[TELE]) {
		(void)sensor_put(0x0100, 0x0000, 2);    /* sensor_3m3_cis_stream_off: write16(0x0100, 0) */
		streaming = false;
		say("exynos_camera: tele: the sensor told to stop streaming (0x0100 = 0)\n");
		return;
	}
	(void)sensor_put(0x0104, 0x00, 1);
	(void)sensor_put(0x6028, 0x4000, 2);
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
	say("exynos_camera: 5: CSIS1 reset and set up again; the ring filled; VC0's WDMA on, its eight frame pointers on "
	    "the ring's %u slots\n", RING_SLOTS);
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
	if (cur == &paths[REAR]) {
		say("exynos_camera: rear: STREAM ON: 0x0100 = 0x0103 (16 bits: streaming, mirrored and flipped, as Android)\n");
		streaming = true;
		if (!sensor_put(0x0100, 0x0103, 2)) {
			return false;
		}
	} else if (cur == &paths[TELE]) {
		say("exynos_camera: tele: STREAM ON: 0x0100 = 0x0100 (16 bits: streaming, not mirrored or flipped, as Android)\n");
		streaming = true;
		if (!sensor_put(0x0100, 0x0100, 2)) {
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
	    cam_exposure_us(ae_lines, cur->line_ns), ae_again, ae_dgain);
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
	bool ok = false;
	int slot;

	/* the path the reader asked for (no reader holds a slot between sessions: stream_newest_slot is -1) */
	lck_mtx_lock(&s9cam_lock);
	cur = asked_sensor == 1 && cam_rear && !rear_broken ? &paths[REAR] :
	    asked_sensor == TELE_SENSOR && cam_tele && !tele_broken ? &paths[TELE] : &paths[FRONT];
	lck_mtx_unlock(&s9cam_lock);
	if ((uint64_t)RING_SLOTS * SLOT_BYTES + SLOT_BYTES > MEM_BYTES) {
		say("exynos_camera: 7: %s: its ring (%u x %u bytes) and still do not fit the camera's %u bytes\n", cur->name,
		    RING_SLOTS, SLOT_BYTES, MEM_BYTES);
		return false;
	}
	say("exynos_camera: 7: THE STREAM: %s up, %u x %u RAW10 at 30 frames a second into the ring (%u slots of %u MB at "
	    "%#llx), the auto-exposure %s\n", cur->name, FRAME_W, FRAME_H, RING_SLOTS, SLOT_BYTES >> 20, MEM_PA,
	    cam_ae ? "on" : "off");
	ae_lines = 0;
	ae_again = 0x20;
	ae_dgain = 0x100;
	dma_errors = 0;
	if (!sensor_up() || !isp_up() || mmu_translating()) {
		goto down;
	}
	phy_on();
	if (!buffer_get() || !mode_load() || !stream_start()) {
		goto down;
	}
	af_up();
	frm_base = rd(csis, CSIS_FRM_CNT_CH0);
	start = log_at = mach_absolute_time();
	nanoseconds_to_absolutetime(300 * NSEC_PER_MSEC, &wait);
	nanoseconds_to_absolutetime(10 * NSEC_PER_SEC, &ten);
	log_at += ten;
	lck_mtx_lock(&s9cam_lock);
	stream_running = true;
	lck_mtx_unlock(&s9cam_lock);
	while (!shots_closed && stream_wanted()) {
		if (__atomic_load_n(&asked_sensor, __ATOMIC_ACQUIRE) != cur->sensor) {
			say("exynos_camera: 7: the reader asks for the other camera: this stream ends, the next is that one's\n");
			break;
		}
		until = mach_absolute_time() + wait;
		slot = frame_wait(until, 1000);
		if (slot < 0) {
			say("exynos_camera: 7: no frame end in 300 ms (CSIS INT_SRC0 %#x, SRC1 %#x, FRM_CNT_CH0 %u, PHY_STATUS %#x; WDMA "
			    "ACT_CTRL %#x, its common INT_SRC %#x, ERR_CODE %#x)\n", rd(csis, CSIS_INT_SRC0), rd(csis, CSIS_INT_SRC1),
			    rd(csis, CSIS_FRM_CNT_CH0), rd(csis, CSIS_PHY_STATUS), rd(wdma, DMA_ACT_CTRL),
			    rd(wdma, VCMN + VCMN_INT_SRC), rd(wdma, VCMN + VCMN_ERR_CODE));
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
		if (seen == 2 || seen == 30 || seen % 300 == 0) {
			raw_look(slot, frm_now);
		}
		lck_mtx_lock(&s9cam_lock);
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
		if (af_ok && af_pending != ~0u) {
			uint32_t to = af_pending;

			af_pending = ~0u;
			if (af_move(to)) {
				af_at = to;
			}
		}
		if (manual && mach_absolute_time() > manual_until) {
			manual = false;         /* the reader that asked has gone quiet: the kernel's own exposure again */
			say("exynos_camera: 7: no exposure asked for two seconds: the auto-exposure again\n");
		}
		if (cam_ae && !manual && frm_now >= next_meter) {
			meter(buffer + (uint64_t)slot * SLOT_BYTES, &m);
			next_meter = frm_now + (ae_step(&m, true) ? 6 : 3);
		}
		if (__atomic_load_n(&shot_asked, __ATOMIC_ACQUIRE) && cur != &paths[FRONT]) {
			/* (camshot's picture is made at the front camera's size, and the rear's ring leaves no room for it) */
			shot_failed("camshot takes the front camera only; the stream is the rear camera's");
			__atomic_store_n(&shot_asked, 0, __ATOMIC_RELEASE);
			__atomic_store_n(&shot_ready, 1, __ATOMIC_RELEASE);
		}
		if (__atomic_load_n(&shot_asked, __ATOMIC_ACQUIRE) && (seen >= cam_ae_frames || !cam_ae)) {
			/* camshot: the newest frame out of the ring (the auto-exposure has had its frames), then the picture */
			memcpy((void *)(buffer + STILL_OFF), (const void *)(buffer + (uint64_t)slot * SLOT_BYTES), SLOT_BYTES);
			frame = buffer + STILL_OFF;
			frame_last = FRAME_H * LINE_BYTES;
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
			    "%#x, digital %#x%s; green %u (aim %u); CSIS INT_SRC0 %#x SRC1 %#x\n", frm_now, ms, frames / 10,
			    frames * 10 % 100, seen, lost, dma_errors, ae_lines, ae_again, ae_dgain, manual ? " (asked)" : "",
			    m.mean[1], AE_AIM, rd(csis, CSIS_INT_SRC0), rd(csis, CSIS_INT_SRC1));
			log_frames = frm_now;
			log_at += ten;
		}
	}
	ok = timeouts < 5;
	numbered += frm_last;
	dma_stop();
	frames_halt();
	say("exynos_camera: 7: the stream ends (%s): %llu frames, %llu seen, %llu lost, %u FIFO errors\n",
	    ok ? "nobody reads" : "no frames", frm_last, seen, lost, dma_errors);
down:
	af_down();
	all_down();
	lck_mtx_lock(&s9cam_lock);
	stream_running = false;
	stream_newest_slot = -1;        /* (the ring's frames are old by the next stream) */
	while (stream_readers != 0) {
		struct timespec ts = { 0, 10 * NSEC_PER_MSEC };

		(void)msleep(&stream_readers, &s9cam_lock, PZERO, "hakios-camera", &ts);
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
		if (cur == &paths[REAR]) {
			/* the rear camera failed: not again this run; the front camera stays usable (the readers are not failed) */
			lck_mtx_lock(&s9cam_lock);
			rear_broken = true;
			asked_sensor = 2;
			lck_mtx_unlock(&s9cam_lock);
			say("exynos_camera: 7: THE REAR CAMERA'S STREAM FAILED (the lines above): the front camera's frames only for "
			    "the rest of this run\n");
			cur = &paths[FRONT];
			continue;
		}
		if (cur == &paths[TELE]) {
			/*
			 * the telephoto failed: not again this run; the wide camera's frames in its place where there are some (user
			 * space sees kern.hakios.camera_tele = 0 and asks for them itself), else the front's
			 */
			lck_mtx_lock(&s9cam_lock);
			tele_broken = true;
			tele_state = 0;
			asked_sensor = cam_rear && !rear_broken ? 1 : 2;
			lck_mtx_unlock(&s9cam_lock);
			say("exynos_camera: 7: THE TELEPHOTO'S STREAM FAILED (the lines above): not tried again this run "
			    "(kern.hakios.camera_tele = 0); the %s camera's frames instead\n", asked_sensor == 1 ? "wide" : "front");
			cur = &paths[FRONT];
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
