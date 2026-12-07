/* SPDX-License-Identifier: MIT-0 */
/* Host tests for Pixel 10 DC9x00 layer-0 register decoding. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "../drivers/display/dpu/hakios.lga_fb_regs.h"

static void
test_active_linear_xrgb(void)
{
	struct lga_fb_layer0_raw raw = {
		.address_low = 0x12345678u,
		.address_high = 0x000000abu,
		.stride = 4352u,
		.size = (2424u << 16) | 1080u,
		.config = LGA_DPU_LAYER_ENABLE |
		    (LGA_DPU_SWIZZLE_BGRA << LGA_DPU_LAYER_SWIZZLE_SHIFT) |
		    (LGA_DPU_FORMAT_X8R8G8B8 << LGA_DPU_LAYER_FORMAT_SHIFT)
	};
	struct lga_fb_layer0_info info;
	assert(lga_fb_layer0_decode(&raw, &info));
	assert(info.address == 0xab12345678ull);
	assert(info.stride_bytes == 4352u);
	assert(info.width == 1080u && info.height == 2424u);
	assert(info.enabled && info.linear);
	assert(info.format == LGA_DPU_FORMAT_X8R8G8B8);
	assert(info.swizzle == LGA_DPU_SWIZZLE_BGRA);
	assert(info.tile_mode == LGA_DPU_TILE_LINEAR && info.rotation == 0);
	assert(lga_fb_layer0_cpu_32(&info));
	{
		uint32_t r, g, b, a;
		assert(lga_fb_layer0_masks(&info, &r, &g, &b, &a));
		assert(r == 0x0000ff00u && g == 0x00ff0000u && b == 0xff000000u && a == 0);
	}
}

static void
test_disabled_tiled_argb(void)
{
	struct lga_fb_layer0_raw raw = {
		.address_low = 0x80000000u,
		.address_high = 0,
		.stride = 4096,
		.size = (64u << 16) | 128u,
		.config = (2u << LGA_DPU_LAYER_TILE_SHIFT) |
		    (3u << LGA_DPU_LAYER_ROT_SHIFT) |
		    (LGA_DPU_FORMAT_A8R8G8B8 << LGA_DPU_LAYER_FORMAT_SHIFT)
	};
	struct lga_fb_layer0_info info;
	assert(lga_fb_layer0_decode(&raw, &info));
	assert(!info.enabled && !info.linear);
	assert(info.tile_mode == 2 && info.rotation == 3);
	assert(info.format == LGA_DPU_FORMAT_A8R8G8B8);
	assert(!lga_fb_layer0_cpu_32(&info));
}

static void
test_swizzle_masks(void)
{
	struct lga_fb_layer0_info info = {0};
	uint32_t r, g, b, a;
	info.enabled = true;
	info.linear = true;
	info.width = 100;
	info.height = 50;
	info.stride_bytes = 400;
	info.format = LGA_DPU_FORMAT_A8R8G8B8;
	info.swizzle = LGA_DPU_SWIZZLE_ARGB;
	assert(lga_fb_layer0_masks(&info, &r, &g, &b, &a));
	assert(r == 0x00ff0000u && g == 0x0000ff00u && b == 0x000000ffu && a == 0xff000000u);
	info.swizzle = LGA_DPU_SWIZZLE_RGBA;
	assert(lga_fb_layer0_masks(&info, &r, &g, &b, &a));
	assert(r == 0xff000000u && g == 0x00ff0000u && b == 0x0000ff00u && a == 0x000000ffu);
	info.swizzle = LGA_DPU_SWIZZLE_ABGR;
	assert(lga_fb_layer0_masks(&info, &r, &g, &b, &a));
	assert(r == 0x000000ffu && g == 0x0000ff00u && b == 0x00ff0000u && a == 0xff000000u);
	info.swizzle = LGA_DPU_SWIZZLE_BGRA;
	assert(lga_fb_layer0_masks(&info, &r, &g, &b, &a));
	assert(r == 0x0000ff00u && g == 0x00ff0000u && b == 0xff000000u && a == 0x000000ffu);
	info.format = LGA_DPU_FORMAT_X8R8G8B8;
	assert(lga_fb_layer0_masks(&info, &r, &g, &b, &a) && a == 0);
	info.tile_mode = 1;
	info.linear = false;
	assert(!lga_fb_layer0_masks(&info, &r, &g, &b, &a));
}

static void
test_invalid_register_sets(void)
{
	struct lga_fb_layer0_raw raw = {0};
	struct lga_fb_layer0_info info;
	assert(!lga_fb_layer0_decode(&raw, &info));
	raw.address_low = 1;
	raw.size = (1u << 16) | 1u;
	assert(!lga_fb_layer0_decode(&raw, &info)); /* zero stride */
	raw.stride = 4;
	assert(lga_fb_layer0_decode(&raw, &info));
	assert(!lga_fb_layer0_decode(0, &info));
	assert(!lga_fb_layer0_decode(&raw, 0));
}

int
main(void)
{
	test_active_linear_xrgb();
	test_disabled_tiled_argb();
	test_swizzle_masks();
	test_invalid_register_sets();
	puts("lga framebuffer registers: address, geometry, stride, format, swizzle, tile and invalid inputs passed");
	return 0;
}
