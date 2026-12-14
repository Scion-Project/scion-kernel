/* SPDX-License-Identifier: MIT-0 */
/*
 * Pixel 10 DC9x00 FE0 layer-0 register decoding.
 *
 * Register meanings and bit positions are transcribed from Google's public
 * vsi-drm DC9x00 register definitions at azagramac/pixel10-kernel-aosp,
 * commit 6f689be7fa23ce6c6a30a5895e290c3892706486. Facts only; no GPL code
 * is copied. The caller must select the active register bank and determine
 * whether the address is a physical address or an IOVA (DPU SMMU state).
 */
#ifndef HAKIOS_LGA_FB_REGS_H
#define HAKIOS_LGA_FB_REGS_H

#include <stdbool.h>
#include <stdint.h>

#define LGA_DPU_FE0_REG_READ_SRC       0x000140u
#define LGA_DPU_FE1_REG_READ_SRC       0x040140u
#define LGA_DPU_FE0_LAYER0_BASE       0x018000u
#define LGA_DPU_FE1_LAYER8_BASE       0x058000u
#define LGA_DPU_LAYER_BLOCK_STRIDE    0x004000u
#define LGA_DPU_LAYER_ADDRESS_OFFSET  0x00002cu
#define LGA_DPU_LAYER_HIGH_ADDR_OFFSET 0x000030u
#define LGA_DPU_LAYER_STRIDE_OFFSET   0x000044u
#define LGA_DPU_LAYER_SIZE_OFFSET     0x00005cu
#define LGA_DPU_LAYER_CONFIG_OFFSET   0x000088u
#define LGA_DPU_FE_LAYER_COUNT        6u

#define LGA_DPU_READ_BANK_ACTIVE      1u
#define LGA_DPU_LAYER_ENABLE          (1u << 0)
#define LGA_DPU_LAYER_SWIZZLE_SHIFT   12u
#define LGA_DPU_LAYER_SWIZZLE_MASK    0x3u
#define LGA_DPU_LAYER_TILE_SHIFT      16u
#define LGA_DPU_LAYER_TILE_MASK       0xfu
#define LGA_DPU_LAYER_ROT_SHIFT       20u
#define LGA_DPU_LAYER_ROT_MASK        0x7u
#define LGA_DPU_LAYER_FORMAT_SHIFT    24u
#define LGA_DPU_LAYER_FORMAT_MASK     0x3fu
#define LGA_DPU_LAYER_STRIDE_MASK     0x3ffffu
#define LGA_DPU_LAYER_ADDRESS_HI_MASK 0xffu

#define LGA_DPU_TILE_LINEAR           0u
#define LGA_DPU_SWIZZLE_ARGB          0u
#define LGA_DPU_SWIZZLE_RGBA          1u
#define LGA_DPU_SWIZZLE_ABGR          2u
#define LGA_DPU_SWIZZLE_BGRA          3u
#define LGA_DPU_FORMAT_A8R8G8B8       0x00u
#define LGA_DPU_FORMAT_X8R8G8B8       0x01u

struct lga_fb_layer_raw {
	uint32_t address_low;
	uint32_t address_high;
	uint32_t stride;
	uint32_t size;
	uint32_t config;
};

static inline uint32_t
lga_fb_layer_base(uint32_t hardware_layer_id)
{
	if (hardware_layer_id < LGA_DPU_FE_LAYER_COUNT) {
		return LGA_DPU_FE0_LAYER0_BASE + hardware_layer_id * LGA_DPU_LAYER_BLOCK_STRIDE;
	}
	if (hardware_layer_id >= 8u && hardware_layer_id < 8u + LGA_DPU_FE_LAYER_COUNT) {
		return LGA_DPU_FE1_LAYER8_BASE + (hardware_layer_id - 8u) * LGA_DPU_LAYER_BLOCK_STRIDE;
	}
	return 0;
}

static inline uint32_t
lga_fb_layer_sid(uint32_t hardware_layer_id)
{
	return lga_fb_layer_base(hardware_layer_id) != 0 ? hardware_layer_id + 1u : 0;
}

struct lga_fb_layer_info {
	uint64_t address;      /* physical address or IOVA; caller determines which */
	uint32_t stride_bytes;
	uint32_t width;
	uint32_t height;
	uint8_t format;
	uint8_t swizzle;
	uint8_t tile_mode;
	uint8_t rotation;
	bool enabled;
	bool linear;
};

/* Direct CPU rasterization is possible only for an enabled, linear, unrotated 32-bit RGB layer. */
static inline bool
lga_fb_layer_cpu_32(const struct lga_fb_layer_info *info)
{
	if (info == 0 || !info->enabled || !info->linear || info->rotation != 0 ||
	    (info->format != LGA_DPU_FORMAT_A8R8G8B8 && info->format != LGA_DPU_FORMAT_X8R8G8B8)) {
		return false;
	}
	return info->stride_bytes >= info->width * 4u;
}

/* Convert the four documented DPU swizzle modes to native 32-bit pixel masks. */
static inline bool
lga_fb_layer_masks(const struct lga_fb_layer_info *info,
    uint32_t *red, uint32_t *green, uint32_t *blue, uint32_t *alpha)
{
	bool has_alpha;
	if (!lga_fb_layer_cpu_32(info) || red == 0 || green == 0 || blue == 0 || alpha == 0) {
		return false;
	}
	has_alpha = info->format == LGA_DPU_FORMAT_A8R8G8B8;
	switch (info->swizzle) {
	case LGA_DPU_SWIZZLE_ARGB:
		*red = 0x00ff0000u; *green = 0x0000ff00u; *blue = 0x000000ffu;
		*alpha = has_alpha ? 0xff000000u : 0;
		break;
	case LGA_DPU_SWIZZLE_RGBA:
		*red = 0xff000000u; *green = 0x00ff0000u; *blue = 0x0000ff00u;
		*alpha = has_alpha ? 0x000000ffu : 0;
		break;
	case LGA_DPU_SWIZZLE_ABGR:
		*red = 0x000000ffu; *green = 0x0000ff00u; *blue = 0x00ff0000u;
		*alpha = has_alpha ? 0xff000000u : 0;
		break;
	case LGA_DPU_SWIZZLE_BGRA:
		*red = 0x0000ff00u; *green = 0x00ff0000u; *blue = 0xff000000u;
		*alpha = has_alpha ? 0x000000ffu : 0;
		break;
	default:
		return false;
	}
	return true;
}

/* Decode fields without assuming the layer is enabled, linear, or CPU-readable. */
static inline bool
lga_fb_layer_decode(const struct lga_fb_layer_raw *raw, struct lga_fb_layer_info *out)
{
	if (raw == 0 || out == 0) return false;
	out->address = ((uint64_t)(raw->address_high & LGA_DPU_LAYER_ADDRESS_HI_MASK) << 32) |
	    raw->address_low;
	out->stride_bytes = raw->stride & LGA_DPU_LAYER_STRIDE_MASK;
	out->width = raw->size & 0xffffu;
	out->height = raw->size >> 16;
	out->enabled = (raw->config & LGA_DPU_LAYER_ENABLE) != 0;
	out->swizzle = (uint8_t)((raw->config >> LGA_DPU_LAYER_SWIZZLE_SHIFT) & LGA_DPU_LAYER_SWIZZLE_MASK);
	out->tile_mode = (uint8_t)((raw->config >> LGA_DPU_LAYER_TILE_SHIFT) & LGA_DPU_LAYER_TILE_MASK);
	out->rotation = (uint8_t)((raw->config >> LGA_DPU_LAYER_ROT_SHIFT) & LGA_DPU_LAYER_ROT_MASK);
	out->format = (uint8_t)((raw->config >> LGA_DPU_LAYER_FORMAT_SHIFT) & LGA_DPU_LAYER_FORMAT_MASK);
	out->linear = out->tile_mode == LGA_DPU_TILE_LINEAR;
	return out->address != 0 && out->stride_bytes != 0 && out->width != 0 && out->height != 0;
}

#endif /* HAKIOS_LGA_FB_REGS_H */
