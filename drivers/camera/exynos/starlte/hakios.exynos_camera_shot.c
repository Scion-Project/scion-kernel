#define HAKIOS_SOC_FIXED
/*
 * hakios.exynos_camera_shot.c: camshot: a frame demosaiced into a picture (black level, balance, saturation, gamma)
 * and handed to the USB console. One file of the Galaxy S9's camera driver: hakios.exynos_camera.c says what the
 * driver does, hakios.exynos_camera_internal.h what each file owns.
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

/*
 * ---- camshot: the frame taken as an RGB picture, for the USB console ----
 *
 * A bilinear demosaic of the whole frame, 1632 x 1224 (camshot N: every Nth pixel of it across and down): at a green
 * place the green as it is and the red and blue from the two neighbours on the line and the two above and below; at a
 * red (blue) place the green from its four neighbours and the blue (red) from its four diagonal ones. The pattern's
 * order is the sensor's GRBG (fimc-is-cis-3h1.c's cis->bayer_order, OTF_INPUT_ORDER_BAYER_GR_BG; cam_s9_bayer=0-3 for
 * RGGB, GRBG, GBRG, BGGR); the frame's edges mirrored. The black level, 64 of 1023, taken off; a grey-world white
 * balance from the meter's cells (red and blue to the green, each gain kept within 1/4x and 4x of the green's); the green brought to
 * the meter's aim if the exposure could not get it there (at most 4x more); a saturation of cam_s9_sat per cent about
 * the luminance (140 unless said: no colour matrix of the sensor's is in the GPL sources, whose setfile A is the
 * sensor's registers only; the ISP's tuning, setfile_3h1.bin, is a vendor binary and not read); then a gamma of about
 * 1/2.2 (a table of 4096). RAW10 as the WDMA writes it with PACK12 off: a pixel in 16 bits, little-endian, the value in
 * [9:0], 3264 bytes a line. The front camera's picture comes out as the sensor sees it (mirrored): no flip is made here.
 */
static const char *const bayer_name[4] = { "RGGB", "GRBG", "GBRG", "BGGR" };
static uint16_t rows[3][MAX_W];               /* three lines of the frame, the black level off */
static int32_t row_of[3] = { -1, -1, -1 };
static uint8_t raw_line[MAX_W * 2];            /* a line copied out of the uncached mapping */
static uint8_t out_row[MAX_W * 3];
static uint8_t gamma_lut[4096];
uint32_t cam_sat = 140;

static const uint16_t *
row_get(int32_t y, uint32_t stride)
{
	uint32_t i;

	y = y < 0 ? 1 : (y >= FRAME_H ? FRAME_H - 2 : y);         /* mirrored: the same colours */
	i = (uint32_t)y % 3;
	if (row_of[i] != y) {
		memcpy(raw_line, (const void *)(frame + (uint64_t)y * stride), LINE_BYTES);
		for (uint32_t x = 0; x < FRAME_W; x++) {
			uint32_t v = ((uint32_t)raw_line[2 * x] | ((uint32_t)raw_line[2 * x + 1] << 8)) & 0x3ff;

			rows[i][x] = (uint16_t)(v > BLACK_LEVEL ? v - BLACK_LEVEL : 0);
		}
		row_of[i] = y;
	}
	return rows[i];
}

/* the gamma (hakios.exynos_camera_math.h) */
static void
gamma_make(void)
{
	cam_gamma_fill(gamma_lut);
}

/* the picture into RGB_OFF of MEM_PA's mapping, from `frame'; its width and height back */
static bool
picture(uint32_t n, uint32_t *wp, uint32_t *hp)
{
	const uint8_t *place = bayer_place[cam_bayer & 3];
	uint32_t stride = cam_stride, w = FRAME_W / n, h = FRAME_H / n, k[3];
	uint8_t *out = (uint8_t *)(buffer + RGB_OFF);
	struct meter m;
	uint64_t t0 = mach_absolute_time(), t1;

	if (stride == 0) {
		stride = LINE_BYTES;    /* the WDMA's RAW10 with PACK12 off: two bytes a pixel, 3264 a line */
	}
	if (stride < LINE_BYTES || (uint64_t)stride * FRAME_H > SLOT_BYTES) {
		say("usb: camshot failed: a stride of %u bytes does not hold %u pixels of RAW10 in 16 bits\n", stride, FRAME_W);
		return false;
	}
	if (frame_last != 0 && frame_last < (uint64_t)stride * (FRAME_H - 1)) {
		say("exynos_camera: camshot: the DMA wrote %u bytes, %u lines' worth at %u a line: the rest of the picture is "
		    "the buffer's fill (0xA5)\n", frame_last, frame_last / stride, stride);
	}
	if ((uint64_t)RGB_OFF + (uint64_t)w * h * 3 > MEM_BYTES) {
		say("usb: camshot failed: a picture of %u x %u does not fit the camera's memory after the ring and the still (%u "
		    "bytes left): ask for a larger N (camshot 2)\n", w, h, MEM_BYTES - RGB_OFF);
		return false;
	}
	gamma_make();
	meter(frame, &m);
	/*
	 * gains in 1/256: the green to the aim (1x to 4x more), red and blue to the green's mean, each kept within 1/4x
	 * and 4x of the green's (a warm lamp's red is well above the green in the raw frame: its gain goes below 1x)
	 */
	k[1] = AE_AIM * 256 / (m.mean[1] + 1);
	k[1] = k[1] < 256 ? 256 : (k[1] > 1024 ? 1024 : k[1]);
	for (uint32_t c = 0; c < 3; c += 2) {
		uint32_t g = (m.mean[1] + 1) * 256 / (m.mean[c] + 1);

		g = g < 64 ? 64 : (g > 1024 ? 1024 : g);
		k[c] = g * k[1] / 256;
	}
	row_of[0] = row_of[1] = row_of[2] = -1;
	for (uint32_t oy = 0; oy < h; oy++) {
		int32_t y = (int32_t)(oy * n);
		const uint16_t *up = row_get(y - 1, stride), *mid = row_get(y, stride), *dn = row_get(y + 1, stride);
		const uint8_t *pl = place + (y & 1) * 2, *pv = place + ((y + 1) & 1) * 2;
		uint8_t *o = out_row;

		for (uint32_t ox = 0; ox < w; ox++) {
			uint32_t x = ox * n, xl = x ? x - 1 : 1, xr = x + 1 < FRAME_W ? x + 1 : FRAME_W - 2, c = pl[x & 1];
			int32_t v[3], yl;

			if (c == 1) {
				v[1] = mid[x];
				v[pl[(x + 1) & 1]] = (mid[xl] + mid[xr]) / 2;
				v[pv[x & 1]] = (up[x] + dn[x]) / 2;
			} else {
				v[c] = mid[x];
				v[1] = (mid[xl] + mid[xr] + up[x] + dn[x]) / 4;
				v[2 - c] = (up[xl] + up[xr] + dn[xl] + dn[xr]) / 4;
			}
			for (uint32_t i = 0; i < 3; i++) {
				v[i] = (int32_t)(((uint32_t)v[i] * k[i]) >> 8);
			}
			yl = (77 * v[0] + 150 * v[1] + 29 * v[2]) >> 8;
			for (uint32_t i = 0; i < 3; i++) {
				int32_t s = yl + (v[i] - yl) * (int32_t)cam_sat / 100;

				s = s < 0 ? 0 : s * 4;
				*o++ = gamma_lut[s > 4095 ? 4095 : s];
			}
		}
		memcpy(out + (size_t)oy * w * 3, out_row, w * 3);
	}
	t1 = mach_absolute_time();
	say("exynos_camera: camshot: RAW10 %s at a stride of %u (%u bytes written); the meter's means less the black level "
	    "R %u G %u B %u of %u (aim %u, %u per mille clipped); gains R %u.%02u G %u.%02u B %u.%02u; saturation %u %%; "
	    "%u x %u RGB (N = %u: every Nth pixel of the demosaic), made in %llu ms\n", bayer_name[cam_bayer & 3], stride,
	    frame_last, m.mean[0], m.mean[1], m.mean[2], 1023 - BLACK_LEVEL, AE_AIM, m.clipped, k[0] / 256,
	    k[0] % 256 * 100 / 256, k[1] / 256, k[1] % 256 * 100 / 256, k[2] / 256, k[2] % 256 * 100 / 256, cam_sat, w, h,
	    n, absolutetime_ms(t1 - t0));
	*wp = w;
	*hp = h;
	return true;
}

extern int hakios_usb_picture(uintptr_t rgb, uint32_t width, uint32_t height, const char *what);   /* hakios.dwc3.c */

void
shot_failed(const char *why)
{
	if (snap.taken) {
		say("usb: camshot failed: %s; CSIS1 INT_SRC0 %#x INT_SRC1 %#x FRM_CNT_CH0 %u PHY_STATUS %#x; WDMA CTRL %#x "
		    "ACT_CTRL %#x FCNTSEQ_STAT %#x INT_SRC %#x ERR_CODE %#x; %u frame end(s), %u bytes written\n", why, snap.src0,
		    snap.src1, snap.frm, snap.phy, snap.ctrl, snap.act, snap.fcnt, snap.isrc, snap.err, frame_ends, frame_last);
	} else {
		say("usb: camshot failed: %s (no CSIS1/WDMA status: the shot stopped before its DMA; the lines above say "
		    "where)\n", why);
	}
}

/* the picture made from `frame' and handed to the USB link */
void
shot_send(uint32_t n, bool pattern)
{
	uint32_t w = 0, h = 0;

	if (!picture(n, &w, &h)) {
		return;
	}
	if (hakios_usb_picture(buffer + RGB_OFF, w, h, pattern ? "the test pattern" : cam_name) != 0) {
		say("usb: camshot failed: the USB link is not up, or is sending another picture\n");
	}
}

/* one camshot: steps 2 to 5 again (or 3 and 4: the test pattern), everything off again, the picture to the USB link */
void
shot_run(uint32_t n, bool pattern)
{
	const char *why = NULL;
	bool got;

	n_camshots++;
	snap.taken = false;
	frame_last = 0;
	frame_ends = 0;
	sensor_broken = false;
	say("exynos_camera: camshot %u: %s, then the debayered frame (N = %u) to the USB console\n", n_camshots,
	    pattern ? "one frame of CSIS1's test pattern (steps 3 and 4 again)" : "one frame of the sensor's (steps 2 to 5 "
	    "again)", n);
	if (pattern) {
		got = isp_up() && pattern_frame();
		why = got ? NULL : "no frame of the test pattern";
	} else if (!sensor_up()) {
		got = false;
		why = "the sensor did not come up (its supplies or its ID: the lines above)";
	} else if (!isp_up()) {
		got = false;
		why = "the ISPPRE domain or its blocks (step 3)";
	} else {
		if (mmu_translating()) {
			got = false;
			why = "the SysMMU is on";
		} else {
			phy_on();
			got = sensor_frame() && frame_last != 0;
			why = got ? NULL : (frame_last == 0 ? "no byte of the frame reached the buffer" : "no frame end");
		}
	}
	if (!snap.taken) {
		snap_take();
	}
	all_down();
	if (!got) {
		shot_failed(why);
		return;
	}
	if (cam_af && !pattern) {
		/* (cam_s9_stride held to the slot as picture() holds it: the lens's measure reads height lines of it) */
		hakios_ak737x_shot(frame, cam_stride >= LINE_BYTES && (uint64_t)cam_stride * FRAME_H <= SLOT_BYTES ? cam_stride :
		    LINE_BYTES, FRAME_W, FRAME_H);
	}
	shot_send(n, pattern);
}

const char *hakios_exynos_camera_shot(uint32_t n, int pattern);

/* asked by the USB console's "camshot [N] [tp]" (hakios.dwc3.c), from its thread call: never waits. NULL: taken */
const char *
hakios_exynos_camera_shot(uint32_t n, int pattern)
{
	uint32_t ready = 1;

	if (shots_closed) {
		return "the run is ending";
	}
	if (n == 0 || n > 16) {
		return "N is a number from 1 to 16 (camshot 1: the whole frame, 1632 x 1224; 2: every second pixel, 816 x 612)";
	}
	if (!shots_enabled) {
		return "not in this run: boot-arg cam_s9=6 (and a kernel with the S9's camera driver)";
	}
	if (!__atomic_compare_exchange_n(&shot_ready, &ready, 0, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
		return "the camera is busy: the boot's camera run (steps 1 to 5) or the last camshot is not finished, or a step "
		       "failed for good (the log says)";
	}
	shot_n = n;
	shot_pattern = pattern ? 1 : 0;
	__atomic_store_n(&shot_asked, 1, __ATOMIC_RELEASE);
	return NULL;
}

#endif /* HAKIOS_DEVICE_IS_STAR2LTE */
