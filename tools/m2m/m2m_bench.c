/* SPDX-License-Identifier: MIT-0 */
/*
 * How long the memory-to-memory scaler (drivers/media/m2m/hakios.m2m_core.h) takes on this machine, its fast way
 * (hakios.m2m_fast.h) against its plain one: a 1440x1080 camera frame turned, the same made smaller, and a 4032x3024
 * picture made a thumbnail. Best of 20 runs each. Not a test: the numbers are the machine's.
 *   cc -O2 tools/m2m/m2m_bench.c -o m2m_bench && ./m2m_bench          (arm64 only)
 */
#include <arm_neon.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static int have_memory;
#define M2M_ALLOC(n)    (have_memory ? malloc(n) : NULL)
#define M2M_FREE(p, n)  ((void)(n), free(p))
#include "../../drivers/media/m2m/hakios.m2m_core.h"

static struct m2m_image
image(uint32_t w, uint32_t h)
{
	struct m2m_image im = { .format = M2M_FMT_420V, .width = w, .height = h };
	for (unsigned c = 0; c < 2; c++) {
		uint64_t size = (uint64_t)w * (c ? h / 2 : h);
		im.plane[c] = (struct m2m_plane){ malloc(size), size, w, c ? w / 2 : w, c ? h / 2 : h };
		for (uint64_t i = 0; i < size; i++) {
			im.plane[c].base[i] = (uint8_t)(i * 2654435761u >> 24);
		}
	}
	return im;
}

int
main(void)
{
	static const struct { uint32_t sw, sh, dw, dh, xf; const char *n; } t[] = {
		{ 1440, 1080, 1080, 1440, M2M_XF_ROTATE_90, "1440x1080 turned" },
		{ 1440, 1080, 1080, 1440, M2M_XF_ALL, "1440x1080 turned back" },
		{ 1440, 1080, 828, 1104, M2M_XF_ROTATE_90, "1440x1080 turned to 828x1104" },
		{ 1440, 1080, 1280, 960, 0, "1440x1080 to 1280x960" },
		{ 4032, 3024, 320, 240, 0, "4032x3024 to 320x240" },
	};
	for (unsigned i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
		double best[2] = { 1e9, 1e9 };
		struct m2m_job j = { .transform = t[i].xf };
		j.src = image(t[i].sw, t[i].sh);
		j.dst = image(t[i].dw, t[i].dh);
		if (m2m_check(&j) != M2M_OK) {
			return 1;
		}
		for (unsigned r = 0; r < 40; r++) {
			struct timespec a, b;
			have_memory = r % 2;
			clock_gettime(CLOCK_MONOTONIC, &a);
			m2m_run(&j);
			clock_gettime(CLOCK_MONOTONIC, &b);
			double ms = (b.tv_sec - a.tv_sec) * 1e3 + (b.tv_nsec - a.tv_nsec) * 1e-6;
			best[r % 2] = ms < best[r % 2] ? ms : best[r % 2];
		}
		printf("%-32s plain %7.2f ms   fast %7.2f ms   %.1f times\n", t[i].n, best[0], best[1], best[0] / best[1]);
	}
	return 0;
}
