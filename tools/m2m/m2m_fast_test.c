/* SPDX-License-Identifier: MIT-0 */
/*
 * The memory-to-memory scaler's fast way (drivers/media/m2m/hakios.m2m_fast.h) against its plain one, byte for byte over
 * the whole destination buffers, padding and all: the eight transforms of whole pictures, then random pictures, rectangles
 * (fractional ones too), sizes, transforms and paddings, up and down by up to 16. The plain way is the same m2m_run with no
 * memory to work in, and m2m_test.c holds that one against reference pictures. Each plane is an allocation of its own of
 * exactly its bytes, so the address sanitizer sees a read or write past a row's end in the last row.
 * tools/m2m-fast-test.sh builds it, with neon_by_hand.h where the machine has no Advanced SIMD.
 */
#include <stdio.h>
#include <stdlib.h>
#ifdef __aarch64__
#include <arm_neon.h>
#else
#include "neon_by_hand.h"
#endif

static int have_memory;                 /* 0: the fast way gets none, and the plain one does it */
static unsigned allocations, live;

static void *
work_alloc(size_t n)
{
	if (!have_memory) {
		return NULL;
	}
	allocations++;
	live++;
	void *p = malloc(n);
	if (p) {
		__builtin_memset(p, 0x5a, n);
	}
	return p;
}

static void
work_free(void *p, size_t n)
{
	__builtin_memset(p, 0xa5, n);
	live--;
	free(p);
}

#define M2M_ALLOC(n)    work_alloc(n)
#define M2M_FREE(p, n)  work_free((p), (n))
#include "../../drivers/media/m2m/hakios.m2m_core.h"

#ifndef M2M_HAS_FAST
#error "no fast way in this build"
#endif

static int failures;
#define CHECK(c, ...) do { if (!(c)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); \
	printf("\n"); } } while (0)

static uint32_t rng = 1;

static uint32_t
below(uint32_t n)
{
	rng ^= rng << 13;
	rng ^= rng >> 17;
	rng ^= rng << 5;
	return rng % n;
}

static struct m2m_image
image(uint32_t fmt, uint32_t w, uint32_t h, uint32_t pad)
{
	struct m2m_image im = { .format = fmt, .width = w, .height = h };
	for (unsigned c = 0; c < 2; c++) {
		uint32_t pw = c ? (w + 1) / 2 : w, ph = c ? (h + 1) / 2 : h, bpr = pw * (c ? 2 : 1) + pad;
		uint64_t size = (uint64_t)bpr * (ph - 1) + pw * (c ? 2 : 1);
		im.plane[c] = (struct m2m_plane){ malloc(size), size, bpr, pw, ph };
	}
	return im;
}

static void
image_free(struct m2m_image *im)
{
	free(im->plane[0].base);
	free(im->plane[1].base);
}

/* noise, with the extremes often: 0 and 255 next to each other are where a sum would overflow */
static void
image_noise(struct m2m_image *im)
{
	for (unsigned c = 0; c < 2; c++) {
		for (uint64_t i = 0; i < im->plane[c].size; i++) {
			uint32_t r = below(1024);
			im->plane[c].base[i] = r < 256 ? 0 : r < 512 ? 255 : (uint8_t)r;
		}
	}
}

/* one transfer both ways; how many planes the fast way took */
static unsigned
both(struct m2m_job *j, const char *name, unsigned n)
{
	struct m2m_image fast = j->dst, plain = image(fast.format, fast.width, fast.height,
	    fast.plane[0].bytes_per_row - fast.width);

	for (unsigned c = 0; c < 2; c++) {
		memset(fast.plane[c].base, 0x77, fast.plane[c].size);
		memset(plain.plane[c].base, 0x77, plain.plane[c].size);
	}
	int e = m2m_check(j);
	CHECK(e == M2M_OK, "%s %u: m2m_check %d", name, n, e);
	allocations = 0;
	if (e == M2M_OK) {
		have_memory = 1;
		m2m_run(j);
		CHECK(live == 0, "%s %u: %u allocations kept", name, n, live);
		unsigned took = allocations;
		have_memory = 0;
		j->dst = plain;
		m2m_run(j);
		j->dst = fast;
		CHECK(allocations == took, "%s %u: the plain way allocated", name, n);
		for (unsigned c = 0; c < 2; c++) {
			CHECK(!memcmp(fast.plane[c].base, plain.plane[c].base, fast.plane[c].size),
			    "%s %u: plane %u differs: %ux%u at %llx %llx %llx %llx to %ux%u at %u %u %u %u, transform %u, options %u",
			    name, n, c, j->src.width, j->src.height, (unsigned long long)j->sx, (unsigned long long)j->sy,
			    (unsigned long long)j->sw, (unsigned long long)j->sh, j->dst.width, j->dst.height, j->dx, j->dy, j->dw,
			    j->dh, j->transform, j->options);
		}
		allocations = took;
	}
	image_free(&plain);
	return allocations;
}

/* what the phone asks for, small: whole pictures 1:1, 4:3 and 1:3 in every transform; every plane the fast way's */
static void
test_whole(void)
{
	static const struct { uint32_t sw, sh, dw, dh; } t[] = {
		{ 128, 96, 128, 96 }, { 131, 67, 131, 67 }, { 192, 144, 144, 108 }, { 90, 70, 270, 210 }, { 300, 210, 100, 70 },
		{ 1024, 96, 64, 6 }, { 64, 48, 1024, 768 },
	};
	for (unsigned i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
		for (uint32_t xf = 0; xf < 8; xf++) {
			int rot = (xf & M2M_XF_ROTATE_90) != 0;
			struct m2m_job j = { .transform = xf };
			j.src = image(M2M_FMT_420V, t[i].sw, t[i].sh, i % 2 ? 0 : 13);
			j.dst = image(M2M_FMT_420V, rot ? t[i].dh : t[i].dw, rot ? t[i].dw : t[i].dh, i % 2 ? 5 : 0);
			image_noise(&j.src);
			unsigned took = both(&j, "whole", i * 8 + xf);
			CHECK(took == 2, "whole %u: the fast way took %u of 2 planes", i * 8 + xf, took);
			image_free(&j.src);
			image_free(&j.dst);
		}
	}
}

static uint64_t
part(uint32_t whole, uint64_t *origin)      /* a random part of `whole` samples, 16.16, at least 2 long */
{
	uint64_t all = (uint64_t)whole << 16, size = (2u << 16) + below((uint32_t)(all - (2u << 16)) + 1);

	if (below(2)) {
		size &= ~0xffffull;
	}
	*origin = below((uint32_t)(all - size) + 1);
	if (below(2)) {
		*origin &= ~0xffffull;
	}
	return size;
}

static unsigned
test_random(unsigned count)
{
	unsigned took = 0;
	for (unsigned n = 0; n < count; n++) {
		struct m2m_job j = { .transform = below(8), .options = below(3) ? 0 : M2M_OPT_ZERO_FILL };
		uint32_t w = 2 + below(below(4) ? 90 : 700), h = 2 + below(below(4) ? 90 : 300);
		j.src = image(M2M_FMT_420F, w, h, below(2) * below(40));
		image_noise(&j.src);
		uint32_t dw, dh;
		if (below(4)) {
			j.sw = part(w, &j.sx);
			j.sh = part(h, &j.sy);
		} else {
			j.sw = (uint64_t)w << 16;
			j.sh = (uint64_t)h << 16;
		}
		do {    /* a destination rectangle the limits allow */
			uint32_t uw = 2 + below(400), uh = 2 + below(300);
			if (below(8) == 0) {
				uw = (uint32_t)(j.sw >> 16);
				uh = (uint32_t)(j.sh >> 16);
			}
			dw = (j.transform & M2M_XF_ROTATE_90) ? uh : uw;
			dh = (j.transform & M2M_XF_ROTATE_90) ? uw : uh;
			if (((uint64_t)uw << 16) <= M2M_MAX_UPSCALE * j.sw && ((uint64_t)uh << 16) <= M2M_MAX_UPSCALE * j.sh &&
			    j.sw <= M2M_MAX_DOWNSCALE * ((uint64_t)uw << 16) && j.sh <= M2M_MAX_DOWNSCALE * ((uint64_t)uh << 16)) {
				break;
			}
		} while (1);
		j.dw = dw;
		j.dh = dh;
		j.dx = 2 * below(12);
		j.dy = 2 * below(12);
		j.dst = image(M2M_FMT_420F, j.dx + dw + below(9), j.dy + dh + below(9), below(2) * below(40));
		took += both(&j, "random", n);
		image_free(&j.src);
		image_free(&j.dst);
		if (failures > 5) {
			break;
		}
	}
	return took;
}

int
main(int argc, char **argv)
{
	unsigned count = argc > 1 ? (unsigned)atoi(argv[1]) : 4000;

	test_whole();
	unsigned took = test_random(count);
	CHECK(took > count, "the fast way took %u of %u planes", took, 2 * count);
	if (failures) {
		printf("m2m_fast_test: %d FAILED\n", failures);
		return 1;
	}
	printf("m2m_fast_test: the fast way gives the plain way's bytes (%u random transfers, %u of their planes its own)\n", count,
	    took);
	return 0;
}
