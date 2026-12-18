// SPDX-License-Identifier: MIT-0
/*
 * The Exynos 9810 camera drivers' arithmetic (drivers/camera/exynos/hakios.exynos_camera_math.h) on the build machine, under
 * the address and undefined-behaviour sanitizers (tools/exynos-camera-math-test.sh, which also builds broken copies of the
 * header and wants each of them to fail here). Two kinds of check:
 *   - the same as before: the drivers' code as it was before it moved into the header (kept below, verbatim but for the
 *     drivers' file-scope variables made parameters) gives the same answer for every gamma entry and for a million random
 *     exposures and meter readings;
 *   - what it must be: the roots are the floor roots, the gamma rises from 0 to 255 and never falls, an exposure split stays
 *     in its range and multiplies back to about what was asked, the meter's step never asks more than 8x either way.
 */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "hakios.exynos_camera_math.h"

static int failures;

#define CHECK(cond, ...) do { \
	if (!(cond)) { \
		failures++; \
		fprintf(stderr, "FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); \
		fprintf(stderr, __VA_ARGS__); \
		fputc('\n', stderr); \
		if (failures > 20) { \
			exit(1); \
		} \
	} \
} while (0)

/* ---- the drivers' code before the move (drivers/camera/exynos/hakios.exynos_camera.c at 5ed59326, the same in the S9+'s) ---- */

static uint32_t mode_lines, mode_margin, again_min, again_max, dgain_max, ae_lines, ae_again, ae_dgain;
#define MODE_LINES      mode_lines
#define MODE_MARGIN     mode_margin
#define BLACK_LEVEL     64
#define AE_AIM          ((1023 - BLACK_LEVEL) * 18 / 100)

static uint32_t
old_isqrt(uint64_t v)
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

static uint32_t
old_icbrt(uint64_t v)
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

static void
old_gamma_make(uint8_t gamma_lut[4096])
{
	for (uint32_t i = 0; i < 4096; i++) {
		uint32_t s = old_isqrt((uint64_t)i * (1u << 20) / 4095), c = old_icbrt((uint64_t)i * (1u << 30) / 4095);
		uint32_t y = (73 * s + 27 * c) * 255 / (100 * 1024), foot = i * 1292 * 255 / (4095 * 100);

		y = foot < y ? foot : y;
		gamma_lut[i] = (uint8_t)(y > 255 ? 255 : y);
	}
}

static void
old_exposure_split(uint64_t want, uint32_t *lines, uint32_t *again, uint32_t *dgain)
{
	uint32_t max_lines = MODE_LINES - MODE_MARGIN, l, a, d;
	uint64_t g;

	l = (uint32_t)(want / 256 > max_lines ? max_lines : want / 256);
	l = l < 2 ? 2 : l;
	g = want / l;                                   /* the gain left, 256 = 1x */
	a = (uint32_t)(g * 32 / 256);
	a = a < again_min ? again_min : (a > again_max ? again_max : a);
	d = (uint32_t)(g * 32 / a);
	d = d < 0x100 ? 0x100 : (d > dgain_max ? dgain_max : d);
	*lines = l;
	*again = a;
	*dgain = d;
}

struct meter {
	uint32_t mean[3];
	uint32_t clipped;
	uint32_t cells;
};

/* ae_step() up to its exposure_put(): 1 near (nothing written), 2 at an end of the range, 0 the split to write */
static int
old_ae_step(const struct meter *m, bool half, uint32_t *ol, uint32_t *oa, uint32_t *od)
{
	uint64_t now = (uint64_t)ae_lines * ae_again * ae_dgain / 32, want;
	uint32_t g = m->mean[1] + 1, l, a, d;
	bool near = g * 100 >= AE_AIM * 85 && g * 100 <= AE_AIM * 118;

	if (m->clipped > 30 && g > AE_AIM / 2) {
		near = false;
		want = now / 2;
	} else {
		want = now * AE_AIM / g;
	}
	if (near) {
		return 1;
	}
	want = want > now * 8 ? now * 8 : (want < now / 8 ? now / 8 : want);
	if (half) {
		want = (want + now) / 2;
	}
	old_exposure_split(want, &l, &a, &d);
	if (l == ae_lines && a == ae_again && d == ae_dgain) {
		return 2;
	}
	*ol = l;
	*oa = a;
	*od = d;
	return 0;
}

/* ae_step() as the drivers have it now, on the header */
static int
new_ae_step(const struct meter *m, bool half, uint32_t *ol, uint32_t *oa, uint32_t *od)
{
	const struct cam_exposure_range range = { MODE_LINES - MODE_MARGIN, again_min, again_max, dgain_max };
	uint64_t now = (uint64_t)ae_lines * ae_again * ae_dgain / 32, want;
	uint32_t l, a, d;

	if (cam_ae_want(now, m->mean[1], m->clipped, AE_AIM, half, &want)) {
		return 1;
	}
	cam_exposure_split(want, &range, &l, &a, &d);
	if (l == ae_lines && a == ae_again && d == ae_dgain) {
		return 2;
	}
	*ol = l;
	*oa = a;
	*od = d;
	return 0;
}

/* ---- random numbers of our own: the same run on every machine ---- */

static uint64_t rng = 0x9E3779B97F4A7C15ULL;

static uint64_t
next(void)
{
	rng ^= rng << 13;
	rng ^= rng >> 7;
	rng ^= rng << 17;
	return rng;
}

static uint32_t
between(uint32_t lo, uint32_t hi)
{
	return lo + (uint32_t)(next() % ((uint64_t)hi - lo + 1));
}

/* the camera's memory against the VM's pages: a fake VM of pages [vm_lo, vm_hi), and the plain loop over every page */
static uint64_t vm_lo, vm_hi;

static bool
fake_vm_page(uint64_t pn)
{
	return pn >= vm_lo && pn < vm_hi;
}

static void
vm_range(void)
{
	const uint64_t pa = 0xD8000000ULL, bytes = 32u << 20;   /* the camera's 32 MB (EXYNOS9810_MEM_CAMERA) */

	for (unsigned shift = 12; shift <= 14; shift += 2) {    /* 4 KB and 16 KB pages */
		uint64_t first = pa >> shift, last = (pa + bytes) >> shift;

		for (int i = 0; i < 20000; i++) {
			uint64_t want = pa + bytes, got;

			vm_lo = first - 4 + next() % (last - first + 8);
			vm_hi = i % 3 == 0 ? vm_lo : vm_lo + 1 + next() % 64;
			for (uint64_t pn = first; pn < last; pn++) {
				if (fake_vm_page(pn)) {
					want = pn << shift;
					break;
				}
			}
			got = cam_first_vm_page(pa, bytes, shift, fake_vm_page);
			CHECK(got == want, "VM pages %#llx-%#llx, %u-bit pages: %#llx, want %#llx", (unsigned long long)vm_lo,
			    (unsigned long long)vm_hi, shift, (unsigned long long)got, (unsigned long long)want);
		}
		/* the edges: the VM's last page just before the camera's, its first just after; the camera's first and last */
		vm_lo = first - 1, vm_hi = first;
		CHECK(cam_first_vm_page(pa, bytes, shift, fake_vm_page) == pa + bytes, "a VM page just before");
		vm_lo = last, vm_hi = last + 1;
		CHECK(cam_first_vm_page(pa, bytes, shift, fake_vm_page) == pa + bytes, "a VM page just after");
		vm_lo = first, vm_hi = first + 1;
		CHECK(cam_first_vm_page(pa, bytes, shift, fake_vm_page) == pa, "the first page the VM's");
		vm_lo = last - 1, vm_hi = last;
		CHECK(cam_first_vm_page(pa, bytes, shift, fake_vm_page) == pa + bytes - (1ULL << shift), "the last page the VM's");
	}
}

static void
roots(void)
{
	for (uint64_t v = 0; v < 2000000; v++) {
		uint32_t s = cam_isqrt(v), c = cam_icbrt(v);

		CHECK((uint64_t)s * s <= v && ((uint64_t)s + 1) * (s + 1) > v, "isqrt(%llu) = %u", (unsigned long long)v, s);
		CHECK((uint64_t)c * c * c <= v && ((uint64_t)c + 1) * (c + 1) * (c + 1) > v, "icbrt(%llu) = %u",
		    (unsigned long long)v, c);
	}
	for (int i = 0; i < 1000000; i++) {
		uint64_t v = next() >> (next() % 64);
		uint32_t s = cam_isqrt(v), c = cam_icbrt(v);

		CHECK(s == old_isqrt(v) && c == old_icbrt(v), "%llu: %u %u, before %u %u", (unsigned long long)v, s, c,
		    old_isqrt(v), old_icbrt(v));
		CHECK((uint64_t)s * s <= v && ((uint64_t)s + 1) * (s + 1) > v, "isqrt(%llu) = %u", (unsigned long long)v, s);
		if (v < (1ULL << 62)) {         /* the cube root's search ends at 2^21 - 1 (the drivers ask at most 2^30) */
			CHECK((uint64_t)c * c * c <= v && ((uint64_t)c + 1) * (c + 1) * (c + 1) > v, "icbrt(%llu) = %u",
			    (unsigned long long)v, c);
		}
	}
}

static void
gamma_table(void)
{
	uint8_t now[4096], before[4096];

	cam_gamma_fill(now);
	old_gamma_make(before);
	for (int i = 0; i < 4096; i++) {
		CHECK(now[i] == before[i], "gamma[%d] %u, before %u", i, now[i], before[i]);
		CHECK(i == 0 || now[i] >= now[i - 1], "gamma falls at %d: %u after %u", i, now[i], now[i - 1]);
		/* within 2 of 255 (t^(1/2.2)) above the foot, the foot itself below */
		double want = 255.0 * pow(i / 4095.0, 1 / 2.2), foot = i * 12.92 * 255 / 4095;
		double ideal = foot < want ? foot : want;
		CHECK(fabs(now[i] - ideal) <= 4, "gamma[%d] %u, t^(1/2.2) %.1f", i, now[i], ideal);
	}
	CHECK(now[0] == 0 && now[4095] == 255, "the ends: %u %u", now[0], now[4095]);
}

/* camshot's picture: fits exactly when off + w x h x 3 is at most the memory, in 64 bits (the S9's check, now the S9+'s too) */
static void
picture_fit(void)
{
	for (int i = 0; i < 1000000; i++) {
		uint32_t bytes = (uint32_t)next(), off = between(0, bytes), w = (uint32_t)(next() % 70000),
		    h = (uint32_t)(next() % 70000);
		bool fits = (uint64_t)off + (uint64_t)w * h * 3 <= bytes;

		CHECK(cam_picture_fits(off, w, h, bytes) == fits, "%u x %u at %u in %u: %d", w, h, off, bytes, !fits);
	}
	/* a 32 MB memory with 20 MB before the picture: a full 3264 x 2448 (n = 1) does not fit, n = 2 does */
	CHECK(cam_picture_fits(0, 1, 1, 3) && !cam_picture_fits(0, 1, 1, 2) && !cam_picture_fits(1, 1, 1, 3), "the edge");
	CHECK(!cam_picture_fits(20u << 20, 3264, 2448, 32u << 20) && cam_picture_fits(20u << 20, 1632, 1224, 32u << 20),
	    "the 32 MB");
	/* where 32 bits would wrap: 65536 x 21846 x 3 is 2^32 + 131072 */
	CHECK(!cam_picture_fits(0, 65536, 21846, 0xFFFFFFFFu), "a product past 2^32");
	CHECK(!cam_picture_fits(0xFFFFFFF0u, 6, 1, 0xFFFFFFFFu) && cam_picture_fits(0xFFFFFFF0u, 5, 1, 0xFFFFFFFFu),
	    "an offset near 2^32");
}

static void
exposure(void)
{
	for (int i = 0; i < 1000000; i++) {
		struct meter m = { { 0 }, 0, 0 };
		uint32_t l1 = 0, a1 = 0, d1 = 0, l2 = 0, a2 = 0, d2 = 0, l, a, d;
		bool half = next() & 1;
		uint64_t want;
		int r1, r2;

		/* the ranges the drivers allow (the cam_again/cam_dgain boot-args are clamped to these) */
		mode_lines = between(0x100, 0xA000);
		mode_margin = between(2, 16);
		again_min = between(0x20, 0x40);
		again_max = between(again_min + 1, 0x400);
		dgain_max = between(0x100, 0x1000);
		ae_lines = between(2, mode_lines - mode_margin);
		ae_again = between(again_min, again_max);
		ae_dgain = between(0x100, dgain_max);
		m.mean[1] = between(0, 959);
		m.clipped = between(0, 1000);
		r1 = old_ae_step(&m, half, &l1, &a1, &d1);
		r2 = new_ae_step(&m, half, &l2, &a2, &d2);
		CHECK(r1 == r2 && l1 == l2 && a1 == a2 && d1 == d2, "step %d %u %u %#x, before %d %u %u %#x", r2, l2, a2, d2, r1,
		    l1, a1, d1);

		const struct cam_exposure_range range = { mode_lines - mode_margin, again_min, again_max, dgain_max };
		uint64_t now = (uint64_t)ae_lines * ae_again * ae_dgain / 32;

		if (!cam_ae_want(now, m.mean[1], m.clipped, AE_AIM, half, &want)) {
			CHECK(want <= now * 8 && want >= now / 8, "want %llu from %llu", (unsigned long long)want,
			    (unsigned long long)now);
		}
		want = i % 4 == 0 ? next() % 4096 : next() % (1ULL << 34);     /* the short end too: under two lines */
		cam_exposure_split(want, &range, &l, &a, &d);
		old_exposure_split(want, &l1, &a1, &d1);
		CHECK(l == l1 && a == a1 && d == d1, "split %llu: %u %u %#x, before %u %u %#x", (unsigned long long)want, l, a, d,
		    l1, a1, d1);
		CHECK(l >= 2 && l <= (range.max_lines < 2 ? 2 : range.max_lines), "lines %u of %u", l, range.max_lines);
		CHECK(a >= again_min && a <= again_max, "analog %#x not in %#x-%#x", a, again_min, again_max);
		CHECK(d >= 0x100 && d <= dgain_max, "digital %#x not in 0x100-%#x", d, dgain_max);
		/* time first: fewer lines than the most only when the amount needs no more; and the split, multiplied back, is the
		 * amount asked within a 32nd of a gain step, unless a gain was held at an end of its range */
		CHECK(l == range.max_lines || l == 2 || l == want / 256, "lines %u (most %u) for %llu", l, range.max_lines,
		    (unsigned long long)want);
		if (a > again_min && a < again_max && d > 0x100 && d < dgain_max) {
			uint64_t got = (uint64_t)l * a * d / 32;

			CHECK(got <= want && want - got <= (uint64_t)l * a / 32 + l, "split %llu: %u x %#x x %#x = %llu",
			    (unsigned long long)want, l, a, d, (unsigned long long)got);
		}
	}
}

/* the exposure's time in the log: lines x the path's line time, the S9's expression; and not the S9+'s old 26.3 us a line */
static void
exposure_time(void)
{
	static const uint32_t line_ns[] = { 26283, 10000, 13350, 100000 };     /* the S9+'s front; rear and tele shapes; a long line */

	for (int i = 0; i < 1000000; i++) {
		uint32_t lines = i < 65536 ? (uint32_t)i : (uint32_t)(next() & 0xFFFF), ns = line_ns[i & 3];
		uint32_t us = cam_exposure_us(lines, ns);

		CHECK(us == (uint32_t)((uint64_t)lines * ns / 1000), "%u lines of %u ns: %u us", lines, ns, us);
		CHECK((uint64_t)us * 1000 <= (uint64_t)lines * ns && (uint64_t)(us + 1) * 1000 > (uint64_t)lines * ns,
		    "%u lines of %u ns: %u us is not the floor", lines, ns, us);
	}
	/* the S9+'s front line (26283 ns): 1000 lines are 26283 us, where the old log said 26300 */
	CHECK(cam_exposure_us(1000, 26283) == 26283, "1000 front lines: %u us", cam_exposure_us(1000, 26283));
	CHECK(cam_exposure_us(0xFFFF, 100000) == 6553500, "65535 lines of 100 us: %u us", cam_exposure_us(0xFFFF, 100000));
	CHECK(cam_exposure_us(0, 26283) == 0, "no lines: %u us", cam_exposure_us(0, 26283));
}

int
main(void)
{
	roots();
	vm_range();
	gamma_table();
	picture_fit();
	exposure();
	exposure_time();
	if (failures) {
		fprintf(stderr, "exynos_camera_math_test: %d failure(s)\n", failures);
		return 1;
	}
	printf("exynos_camera_math_test: ok (roots, the gamma's 4096 entries, a million exposure steps and splits, as before; the exposure's time; camshot's fit; the memory against the VM's pages)\n");
	return 0;
}
