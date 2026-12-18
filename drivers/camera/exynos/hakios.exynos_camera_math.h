// SPDX-License-Identifier: MIT-0
/*
 * The Exynos 9810 camera drivers' pure arithmetic, one copy for the S9's (starlte/hakios.exynos_camera.c) and the S9+'s
 * (star2lte/hakios.exynos_camera_star2.c): the auto-exposure's step and the split of an exposure into time, analog gain and
 * digital gain; the camshot picture's gamma table and the integer square and cube roots it is made of. Plain C without kernel
 * headers: tools/exynos_camera_math_test.c runs this same code on the build machine under the address and undefined-behaviour
 * sanitizers. Taken out of the two drivers, where it was the same character for character, with the drivers' state (the
 * gains' range, the mode's lines, the gamma table) passed in instead of read from file-scope variables.
 */
#ifndef HAKIOS_EXYNOS_CAMERA_MATH_H
#define HAKIOS_EXYNOS_CAMERA_MATH_H

#include <stdbool.h>
#include <stdint.h>

/* what an exposure may be: the mode's lines less the sensor's margin; analog gain (0x20 = 1x) and digital (0x100 = 1x) */
struct cam_exposure_range {
	uint32_t max_lines;
	uint32_t again_min, again_max, dgain_max;
};

/* the exposure for an amount (lines x gain x 256): time first, then analog gain, then digital gain */
static inline void
cam_exposure_split(uint64_t want, const struct cam_exposure_range *r, uint32_t *lines, uint32_t *again, uint32_t *dgain)
{
	uint32_t max_lines = r->max_lines, l, a, d;
	uint64_t g;

	l = (uint32_t)(want / 256 > max_lines ? max_lines : want / 256);
	l = l < 2 ? 2 : l;
	g = want / l;                                   /* the gain left, 256 = 1x */
	a = (uint32_t)(g * 32 / 256);
	a = a < r->again_min ? r->again_min : (a > r->again_max ? r->again_max : a);
	d = (uint32_t)(g * 32 / a);
	d = d < 0x100 ? 0x100 : (d > r->dgain_max ? r->dgain_max : d);
	*lines = l;
	*again = a;
	*dgain = d;
}

/* an exposure of `lines' lines of `line_ns' ns each, in microseconds (64-bit: 65535 lines of 100 us pass 2^32 ns) */
static inline uint32_t
cam_exposure_us(uint32_t lines, uint32_t line_ns)
{
	return (uint32_t)((uint64_t)lines * line_ns / 1000);
}

/*
 * One step of the meter's, from the exposure now (lines x analog x digital, 1/256 of a line at 1x), the green's mean (less the
 * black level), the per mille of green samples clipped and the aim: true when the green is near the aim (nothing to do), else
 * the exposure to go to in *want: down by half when highlights clip, else in proportion, never more than 8x either way, and
 * half of the way only when `half'.
 */
static inline bool
cam_ae_want(uint64_t now, uint32_t green, uint32_t clipped, uint32_t aim, bool half, uint64_t *want)
{
	uint32_t g = green + 1;
	bool near = g * 100 >= aim * 85 && g * 100 <= aim * 118;
	uint64_t w;

	if (clipped > 30 && g > aim / 2) {
		near = false;
		w = now / 2;                            /* highlights clipped: down, whatever the mean says */
	} else {
		w = now * aim / g;
	}
	if (near) {
		return true;
	}
	w = w > now * 8 ? now * 8 : (w < now / 8 ? now / 8 : w);
	if (half) {
		w = (w + now) / 2;
	}
	*want = w;
	return false;
}

/* camshot's picture, w x h of RGB (3 bytes a pixel) at `off' in the camera's `bytes': true when it fits (64-bit: no wrap) */
static inline bool
cam_picture_fits(uint32_t off, uint32_t w, uint32_t h, uint32_t bytes)
{
	return (uint64_t)off + (uint64_t)w * h * 3 <= bytes;
}

static inline uint32_t
cam_isqrt(uint64_t v)
{
	uint64_t r = 0, bit = 1ULL << 62;

	while (bit > v) {
		bit >>= 2;
	}
	while (bit != 0) {
		if (v >= r + bit) {
			v -= r + bit;
			r = (r >> 1) + bit;
		} else {
			r >>= 1;
		}
		bit >>= 2;
	}
	return (uint32_t)r;
}

static inline uint32_t
cam_icbrt(uint64_t v)
{
	uint32_t lo = 0, hi = 2097151;

	while (lo < hi) {
		uint32_t mid = (lo + hi + 1) / 2;

		if ((uint64_t)mid * mid * mid <= v) {
			lo = mid;
		} else {
			hi = mid - 1;
		}
	}
	return lo;
}

/* the gamma: about t^(1/2.2) as 0.73 sqrt(t) + 0.27 cbrt(t), with sRGB's straight foot (12.92 t) near black */
static inline void
cam_gamma_fill(uint8_t lut[4096])
{
	for (uint32_t i = 0; i < 4096; i++) {
		uint32_t s = cam_isqrt((uint64_t)i * (1u << 20) / 4095), c = cam_icbrt((uint64_t)i * (1u << 30) / 4095);
		uint32_t y = (73 * s + 27 * c) * 255 / (100 * 1024), foot = i * 1292 * 255 / (4095 * 100);

		y = foot < y ? foot : y;
		lut[i] = (uint8_t)(y > 255 ? 255 : y);
	}
}

/*
 * The first page of the camera's memory [pa, pa + bytes) that `vm_page' says the VM manages (asked by page number, pa >>
 * shift), or pa + bytes when none is: the DMA would write over the kernel's RAM there (a loader that hands the kernel more
 * of the lower bank than the camera's carve-out leaves)
 */
static inline uint64_t
cam_first_vm_page(uint64_t pa, uint64_t bytes, unsigned shift, bool (*vm_page)(uint64_t pn))
{
	for (uint64_t p = pa; p < pa + bytes; p += 1ULL << shift) {
		if (vm_page(p >> shift)) {
			return p;
		}
	}
	return pa + bytes;
}

#endif /* HAKIOS_EXYNOS_CAMERA_MATH_H */
