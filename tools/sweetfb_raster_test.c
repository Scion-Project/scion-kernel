/* SPDX-License-Identifier: MIT-0 */
/* Host tests for the portable CPU rasterizer. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../drivers/display/sweetfb/hakios.sweetfb_raster.h"

#define R 0x00ff0000u
#define G 0x0000ff00u
#define B 0x000000ffu
#define A 0xff000000u

static uint32_t
pixel(const struct hsr_surface *s, uint32_t x, uint32_t y)
{
	return hsr_unpack(s, hsr_load_pixel(s, x, y));
}

static void
test_fill_clip_and_padding(void)
{
	uint8_t memory[32];
	struct hsr_surface s = {memory, sizeof(memory), 3, 2, 16, R, G, B, 0};
	struct hsr_damage d = {0};
	struct hsr_rect got;
	memset(memory, 0xcc, sizeof(memory));
	assert(hsr_surface_valid(&s));
	assert(hsr_fill_rect(&s, (struct hsr_rect){-1, 0, 3, 2}, 0xff123456u, &d));
	assert(pixel(&s, 0, 0) == 0xff123456u);
	assert(pixel(&s, 1, 0) == 0xff123456u);
	assert(pixel(&s, 2, 0) == 0xffccccccu);
	assert(pixel(&s, 0, 1) == 0xff123456u);
	assert(pixel(&s, 1, 1) == 0xff123456u);
	assert(memory[12] == 0xcc && memory[28] == 0xcc); /* row padding untouched */
	assert(hsr_damage_take(&d, &got));
	assert(got.x == 0 && got.y == 0 && got.width == 2 && got.height == 2);
	assert(!hsr_damage_take(&d, &got));
	assert(!hsr_fill_rect(&s, (struct hsr_rect){3, 0, 1, 1}, 0xffffffffu, &d));
	assert(!d.valid);
}

static void
test_alpha_and_channel_order(void)
{
	uint32_t memory[2] = {0x00302010u, 0xff000000u};
	struct hsr_surface s = {(uint8_t *)memory, sizeof(memory), 2, 1, 8, B, G, R, A};
	assert(hsr_surface_valid(&s));
	assert(hsr_fill_rect(&s, (struct hsr_rect){0, 0, 1, 1}, 0x8080a0c0u, NULL));
	assert(pixel(&s, 0, 0) == 0xff486078u);
	assert(memory[1] == 0xff000000u);
	assert(hsr_fill_rect(&s, (struct hsr_rect){1, 0, 1, 1}, 0x00ffffffu, NULL) == false);
	assert(pixel(&s, 1, 0) == 0xff000000u);
}

static void
test_blit_clipping_and_alpha(void)
{
	uint32_t dstmem[6] = {0};
	uint32_t srcmem[6] = {
		0xffff0000u, 0xff00ff00u, 0,
		0x800000ffu, 0x00000000u, 0xffffffffu
	};
	struct hsr_surface dst = {(uint8_t *)dstmem, sizeof(dstmem), 3, 2, 12, R, G, B, 0};
	struct hsr_image src = {srcmem, sizeof(srcmem), 2, 2, 3};
	struct hsr_damage damage = {0};
	struct hsr_rect changed;
	assert(hsr_blit(&dst, -1, 0, &src, 0, 0, 2, 2, &damage));
	assert(pixel(&dst, 0, 0) == 0xff00ff00u); /* source column 1 */
	assert(pixel(&dst, 0, 1) == 0xff000000u); /* transparent source */
	assert(hsr_damage_take(&damage, &changed));
	assert(changed.x == 0 && changed.y == 0 && changed.width == 1 && changed.height == 1); /* transparent source pixel at (0,1) is skipped */
	assert(hsr_blit(&dst, 1, 0, &src, 0, 1, 2, 1, NULL));
	assert(pixel(&dst, 1, 0) == 0xff000080u); /* half-alpha blue over black */
	assert(pixel(&dst, 2, 0) == 0xff000000u); /* source padding is not copied */
	assert(!hsr_blit(&dst, 0, 0, &src, 2, 0, 1, 1, NULL));
}

static void
test_fully_transparent_blit_is_noop(void)
{
	uint32_t dstmem[2] = {0xff123456u, 0xffabcdefu};
	const uint32_t srcmem[2] = {0x00010203u, 0x00000000u};
	struct hsr_surface dst = {(uint8_t *)dstmem, sizeof(dstmem), 2, 1, 8, R, G, B, 0};
	struct hsr_image src = {srcmem, sizeof(srcmem), 2, 1, 2};
	struct hsr_damage damage = {0};

	assert(!hsr_blit(&dst, 0, 0, &src, 0, 0, 2, 1, &damage));
	assert(dstmem[0] == 0xff123456u && dstmem[1] == 0xffabcdefu);
	assert(!damage.valid);
}


static void
test_transparent_edges_tighten_damage(void)
{
	uint32_t dstmem[3] = {0xff000000u, 0xff000000u, 0xff000000u};
	const uint32_t srcmem[3] = {0x00000000u, 0xffff0000u, 0x00000000u};
	struct hsr_surface dst = {(uint8_t *)dstmem, sizeof(dstmem), 3, 1, 12, R, G, B, 0};
	struct hsr_image src = {srcmem, sizeof(srcmem), 3, 1, 3};
	struct hsr_damage damage = {0};

	assert(hsr_blit(&dst, 0, 0, &src, 0, 0, 3, 1, &damage));
	assert(damage.valid);
	assert(damage.bounds.x == 1 && damage.bounds.y == 0);
	assert(damage.bounds.width == 1 && damage.bounds.height == 1);
	assert(pixel(&dst, 0, 0) == 0xff000000u);
	assert(pixel(&dst, 1, 0) == 0xffff0000u);
	assert(pixel(&dst, 2, 0) == 0xff000000u);
}

static void
test_damage_union(void)
{
	struct hsr_damage d = {0};
	struct hsr_rect got;
	hsr_damage_add(&d, (struct hsr_rect){4, 5, 2, 3});
	hsr_damage_add(&d, (struct hsr_rect){1, 2, 2, 2});
	hsr_damage_add(&d, (struct hsr_rect){0, 0, 0, 4});
	assert(hsr_damage_take(&d, &got));
	assert(got.x == 1 && got.y == 2 && got.width == 5 && got.height == 6);
	assert(!d.valid);
}

static void
test_reject_bad_surface(void)
{
	uint8_t memory[64] = {0};
	struct hsr_surface s = {memory, sizeof(memory), 4, 2, 16, R, G, B, 0};
	assert(hsr_surface_valid(&s));
	s.red_mask = G; /* overlapping channels */
	assert(!hsr_surface_valid(&s));
	s.red_mask = 0x000f0000u; /* non-byte channel */
	assert(!hsr_surface_valid(&s));
	s.red_mask = R;
	s.stride = 12;
	assert(!hsr_surface_valid(&s));
	s.stride = 16;
	s.length = 31;
	assert(!hsr_surface_valid(&s));
	s.length = sizeof(memory);
	s.pixels = NULL;
	assert(!hsr_surface_valid(&s));
}

int
main(void)
{
	test_fill_clip_and_padding();
	test_alpha_and_channel_order();
	test_blit_clipping_and_alpha();
	test_fully_transparent_blit_is_noop();
	test_transparent_edges_tighten_damage();
	test_damage_union();
	test_reject_bad_surface();
	puts("sweetfb raster: format, bounds, clipping, alpha, blit, damage and invalid inputs passed");
	return 0;
}
