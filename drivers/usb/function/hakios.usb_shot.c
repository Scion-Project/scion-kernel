/* SPDX-License-Identifier: MIT-0 */
/*
 * Pictures out over the serial port, for the console's shot, camshot and irshot: framed as hakios.usb_console.c's head
 * says, between two parts of the log. The panel's is read here; a camera's is handed over by its driver.
 */
#include <mach/mach_time.h>
#include <kern/clock.h>
#include <kern/kalloc.h>
#include <libkern/libkern.h>
#include <os/atomic_private.h>
#include <pexpert/pexpert.h>
#include <sys/param.h>
#include <sys/systm.h>

#include "hakios.dwc3.h"
#include "hakios.usb_function.h"
#include "hakios.usb_peers.h"

/* the picture on its way out: the phase, and where in it */
static struct {
	int phase;                      /* SHOT_PREP: taken, being set up (nothing is sent meanwhile) */
	uint32_t mark;                  /* the log up to here goes out before the picture */
	uint32_t n, w, h, x, y, rowbytes, sent;
	uintptr_t base;
	bool rgb;                       /* base is w x h RGB888 as it goes out (a camshot), not the panel's BGRA */
	uint64_t start;
	uint8_t *copy;                  /* a shot's pixels as they were when it was asked for (shot_freeze()), or NULL */
	size_t copy_size;
} shot;
static uint64_t n_shots;

int
usb_shot_phase(void)
{
	return os_atomic_load(&shot.phase, acquire);
}

uint64_t
usb_shot_count(void)
{
	return n_shots;
}

void
usb_shot_drop(int phase)
{
	if (phase != SHOT_OFF && phase != SHOT_PREP) {
		os_atomic_store(&shot.phase, SHOT_OFF, release);
	}
}

/*
 * The console's shot, one bulk IN transfer at a time: first the log as far as it had got when the command came, then
 * the header line, the pixels (as many whole pixels as fit in a transfer), "END". The log that comes meanwhile waits
 * in the ring (1 MB; a shot at N=4 is 0.8 MB and takes some 0.1 s at high speed) and goes out after END.
 */
uint32_t
usb_shot_fill(void)
{
	volatile uint8_t *out = dwc3.dma + IN_OFF;
	uint32_t n = 0;

	if (shot.phase == SHOT_LOG) {
		uint32_t t = usb_fn.ring_tail;

		while (t != shot.mark && n + 2 <= IN_CHUNK) {
			char c = usb_fn.ring[t & (RING_SIZE - 1)];

			if (c == '\n' && usb_fn.crlf) {
				out[n++] = '\r';
			}
			out[n++] = (uint8_t)c;
			t++;
		}
		os_atomic_store(&usb_fn.ring_tail, t, release);
		if (t != shot.mark || n != 0) {
			if (t == shot.mark) {
				shot.phase = SHOT_HEAD;
			}
			return n;
		}
		shot.phase = SHOT_HEAD;
	}
	if (shot.phase == SHOT_HEAD) {
		shot.phase = SHOT_PIXELS;
		shot.x = shot.y = 0;
		shot.start = mach_absolute_time();
		return (uint32_t)snprintf((char *)(uintptr_t)out, 96, "SHOT %u %u %u rgb888 %u\n", shot.w, shot.h, shot.w * 3,
		           shot.w * shot.h * 3);
	}
	if (shot.phase == SHOT_PIXELS && shot.rgb) {
		uint32_t total = shot.w * shot.h * 3, take = total - shot.sent;

		take = take > IN_CHUNK ? IN_CHUNK : take;
		memcpy((void *)(uintptr_t)out, (const void *)(shot.base + shot.sent), take);
		shot.sent += take;
		if (shot.sent < total) {
			return take;
		}
		shot.y = shot.h;
		shot.phase = SHOT_END;
		if (take != 0) {
			return take;
		}
	}
	if (shot.phase == SHOT_PIXELS) {
		while (shot.y < shot.h && n + 3 <= IN_CHUNK) {
			const volatile uint32_t *row = (const volatile uint32_t *)(shot.base +
			    (size_t)(shot.y * shot.n + shot.n / 2) * shot.rowbytes);
			uint32_t px = row[shot.x * shot.n + shot.n / 2];      /* B G R A in memory */

			out[n++] = (uint8_t)(px >> 16);
			out[n++] = (uint8_t)(px >> 8);
			out[n++] = (uint8_t)px;
			if (++shot.x == shot.w) {
				shot.x = 0;
				shot.y++;
			}
		}
		shot.sent += n;
		if (shot.y < shot.h) {
			return n;
		}
		shot.phase = SHOT_END;
		if (n != 0) {
			return n;
		}
	}
	/* SHOT_END */
	out[0] = 'E';
	out[1] = 'N';
	out[2] = 'D';
	out[3] = '\n';
	{
		const char *what = shot.copy != NULL ? "shot" : shot.rgb ? "camshot" : "shot (read as it went out)";
		uint64_t ns;

		if (shot.copy != NULL) {
			kfree_data(shot.copy, shot.copy_size);
			shot.copy = NULL;
		}
		shot.phase = SHOT_OFF;
		n_shots++;
		absolutetime_to_nanoseconds(mach_absolute_time() - shot.start, &ns);
		usb_con("usb: %s %llu sent: %ux%u, %u bytes of pixels in %llu ms\n", what, n_shots, shot.w, shot.h, shot.sent,
		    ns / NSEC_PER_MSEC);
	}
	return 4;
}

/*
 * A shot's pixels taken now, into memory of its own, and sent from there (as a camshot's are). Read while they went out,
 * after the log before them, the pixels were those of a surface the window server may already be drawing its next frame
 * into: with fb_zc the buffer VGF0 scans out is one of backboardd's two surfaces, drawn into again as soon as the flip
 * after it is taken (fb_swapwait), and 0.1 s of sending spans several. The shot then showed a band of the GPU's tiles of
 * a later frame across the whole width over the earlier one (the "band of white blocks" of the zoom that opens an
 * application, docs/metal.md): the shot's, not the panel's. Without the memory the pixels are read as they go out.
 */
static void
shot_freeze(void)
{
	size_t size = (size_t)shot.w * shot.h * 3;
	uint8_t *copy = kalloc_data(size, Z_NOWAIT);

	if (copy == NULL) {
		return;
	}
	for (uint32_t y = 0, at = 0; y < shot.h; y++) {
		const volatile uint32_t *row = (const volatile uint32_t *)(shot.base + (size_t)(y * shot.n + shot.n / 2) * shot.rowbytes);

		for (uint32_t x = 0; x < shot.w; x++, at += 3) {
			uint32_t px = row[x * shot.n + shot.n / 2];      /* B G R A in memory */

			copy[at] = (uint8_t)(px >> 16);
			copy[at + 1] = (uint8_t)(px >> 8);
			copy[at + 2] = (uint8_t)px;
		}
	}
	shot.copy = copy;
	shot.copy_size = size;
	shot.base = (uintptr_t)copy;
	shot.rgb = true;
}

/* the console's "shot [N]": the panel's picture, every Nth pixel, queued behind what the log has already said */
void
usb_shot_begin(const char *arg)
{
	uint32_t n = 0;

	for (; *arg >= '0' && *arg <= '9' && n < 1000; arg++) {
		n = n * 10 + (uint32_t)(*arg - '0');
	}
	if (n == 0) {
		n = 4;
	}
	if (n > 16 || *arg != 0) {
		usb_con("usb: shot failed: N is a number from 1 to 16 (shot 4: a quarter of the panel's width and height)\n");
		return;
	}
	/*
	 * With fb_dpp=1 the boot framebuffer is no longer shown (it keeps the boot logo): the buffer VGF0 scans out is the
	 * presenter's, the display's own size (1125x2436), and the shot is of that; with fb_flip=1 the flip buffer shown.
	 */
	uintptr_t base = (uintptr_t)vinfo.v_baseaddr;
	uint32_t width = vinfo.v_width, height = vinfo.v_height, rowbytes = vinfo.v_rowbytes;
	unsigned index = 0;
	int scanned = hakios_fb_scanned(&base, &width, &height, &rowbytes, &index);

	if (scanned == 0 && (vinfo.v_baseaddr == 0 || vinfo.v_depth != 32)) {
		usb_con("usb: shot failed: no 32-bit panel framebuffer (%ux%u, depth %u)\n", vinfo.v_width, vinfo.v_height, vinfo.v_depth);
		return;
	}
	if (width < n || height < n) {
		usb_con("usb: shot failed: a picture of %ux%u, smaller than every %uth pixel\n", width, height, n);
		return;
	}
	if (!os_atomic_cmpxchg(&shot.phase, SHOT_OFF, SHOT_PREP, acq_rel)) {
		usb_con("usb: shot failed: one is on its way already\n");
		return;
	}
	if (shot.copy != NULL) {                /* (a shot the link dropped on its way) */
		kfree_data(shot.copy, shot.copy_size);
		shot.copy = NULL;
	}
	shot.rgb = false;
	shot.n = n;
	shot.w = width / n;
	shot.h = height / n;
	shot.rowbytes = rowbytes;
	shot.base = base;
	shot.sent = 0;
	shot_freeze();
	if (scanned != 0) {
		usb_con("usb: shot: %s buffer %u (%ux%u, %u bytes a row), every %uth pixel: %ux%u RGB, %u bytes, after this line\n",
		    scanned == 2 ? "fb_dpp: VGF0's" : "fb_flip: the shown", index, width, height, rowbytes, n, shot.w, shot.h,
		    shot.w * shot.h * 3);
	} else {
		usb_con("usb: shot: the panel (%ux%u, %u bytes a row), every %uth pixel: %ux%u RGB, %u bytes, after this line\n",
		    width, height, rowbytes, n, shot.w, shot.h, shot.w * shot.h * 3);
	}
	shot.mark = os_atomic_load(&usb_fn.ring_head, acquire);
	os_atomic_store(&shot.phase, SHOT_LOG, release);
}

/*
 * A picture someone else made, w x h RGB888 at rgb (the camera's camshot, from its own thread): sent as a shot is, after
 * what the log has said so far. The memory must stay as it is until "camshot ... sent" (the camera takes no new picture
 * before the console asks for one, and the console asks none while this one is on its way). 0: on its way.
 */
int
hakios_usb_picture(uintptr_t rgb, uint32_t width, uint32_t height, const char *what)
{
	if (dwc3.steps < 5 || usb_fn.acm.config == 0 || rgb == 0 || width == 0 || height == 0) {
		return -1;
	}
	if (!os_atomic_cmpxchg(&shot.phase, SHOT_OFF, SHOT_PREP, acq_rel)) {
		return -1;
	}
	if (shot.copy != NULL) {
		kfree_data(shot.copy, shot.copy_size);
		shot.copy = NULL;
	}
	shot.rgb = true;
	shot.n = 1;
	shot.w = width;
	shot.h = height;
	shot.rowbytes = width * 3;
	shot.base = rgb;
	shot.sent = 0;
	usb_con("usb: camshot: %s, %ux%u RGB, %u bytes, after this line\n", what, width, height, width * height * 3);
	shot.mark = os_atomic_load(&usb_fn.ring_head, acquire);
	os_atomic_store(&shot.phase, SHOT_LOG, release);
	return 0;
}

/* the console's "irshot [N]": asked of the iris camera's thread, which sends the picture when it has one */
void
usb_irshot_begin(const char *arg)
{
	uint32_t n = 0;
	const char *no;

	for (; *arg >= '0' && *arg <= '9' && n < 1000; arg++) {
		n = n * 10 + (uint32_t)(*arg - '0');
	}
	if (n == 0) {
		n = 2;
	}
	if (n < 2 || n > 8 || *arg != 0) {
		usb_con("usb: irshot failed: irshot [N]: N from 2 to 8 (2: 1200 x 1200)\n");
		return;
	}
	if (os_atomic_load(&shot.phase, acquire) != SHOT_OFF) {
		usb_con("usb: irshot failed: a picture is on its way already\n");
		return;
	}
	no = hakios_exynos_iris_shot(n);
	if (no != NULL) {
		usb_con("usb: irshot failed: %s\n", no);
		return;
	}
	usb_con("usb: irshot: asked of the iris camera (N = %u); its log, then the picture\n", n);
}

/* the console's "camshot [N] [tp]": asked of the camera's thread, which sends the picture when it has one */
void
usb_camshot_begin(const char *arg)
{
	uint32_t n = 0;
	int pattern = 0;
	const char *no;

	for (; *arg >= '0' && *arg <= '9' && n < 1000; arg++) {
		n = n * 10 + (uint32_t)(*arg - '0');
	}
	while (*arg == ' ') {
		arg++;
	}
	if (strcmp(arg, "tp") == 0) {
		pattern = 1;
		arg += 2;
	}
	if (n == 0) {
		n = 1;
	}
	if (n > 16 || *arg != 0) {
		usb_con("usb: camshot failed: camshot [N] [tp]: N from 1 to 16 (1: the whole 1632 x 1224, 2: 816 x 612), tp the test pattern\n");
		return;
	}
	if (os_atomic_load(&shot.phase, acquire) != SHOT_OFF) {
		usb_con("usb: camshot failed: a picture is on its way already\n");
		return;
	}
	no = hakios_exynos_camera_shot(n, pattern);
	if (no != NULL) {
		usb_con("usb: camshot failed: %s\n", no);
		return;
	}
	usb_con("usb: camshot: asked of the camera (%s, N = %u); its log, then the picture\n",
	    pattern ? "the test pattern" : "the sensor", n);
}
