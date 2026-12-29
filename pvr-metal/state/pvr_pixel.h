/* SPDX-License-Identifier: MIT-0 */
/*
 * What a texel of an image can be, by the names of Metal's pixel formats, and the numbers a PowerVR 71.x core has for
 * each.
 *
 * Source: measured. The vendor's driver was asked for an image of each format and the state it wrote was read. What is
 * stored with is from the numbers its shaders are given for that.
 */
#ifndef PVR_PIXEL_H
#define PVR_PIXEL_H

#include <stdbool.h>
#include <stdint.h>

enum pvr_pixel {
	PVR_PIXEL_NONE,
	PVR_PIXEL_A8_UNORM,
	PVR_PIXEL_R8_UNORM, PVR_PIXEL_R8_SRGB, PVR_PIXEL_R8_SNORM, PVR_PIXEL_R8_UINT, PVR_PIXEL_R8_SINT,
	PVR_PIXEL_R16_UNORM, PVR_PIXEL_R16_SNORM, PVR_PIXEL_R16_UINT, PVR_PIXEL_R16_SINT, PVR_PIXEL_R16_FLOAT,
	PVR_PIXEL_RG8_UNORM, PVR_PIXEL_RG8_SRGB, PVR_PIXEL_RG8_SNORM, PVR_PIXEL_RG8_UINT, PVR_PIXEL_RG8_SINT,
	PVR_PIXEL_B5G6R5_UNORM, PVR_PIXEL_B5G5R5A1_UNORM, PVR_PIXEL_A1B5G5R5_UNORM, PVR_PIXEL_A4B4G4R4_UNORM,
	PVR_PIXEL_R32_UINT, PVR_PIXEL_R32_SINT, PVR_PIXEL_R32_FLOAT,
	PVR_PIXEL_RG16_UNORM, PVR_PIXEL_RG16_SNORM, PVR_PIXEL_RG16_UINT, PVR_PIXEL_RG16_SINT, PVR_PIXEL_RG16_FLOAT,
	PVR_PIXEL_RGBA8_UNORM, PVR_PIXEL_RGBA8_SRGB, PVR_PIXEL_RGBA8_SNORM, PVR_PIXEL_RGBA8_UINT, PVR_PIXEL_RGBA8_SINT,
	PVR_PIXEL_BGRA8_UNORM, PVR_PIXEL_BGRA8_SRGB,
	PVR_PIXEL_RGB10A2_UNORM, PVR_PIXEL_RGB10A2_UINT, PVR_PIXEL_BGR10A2_UNORM, PVR_PIXEL_RG11B10_FLOAT, PVR_PIXEL_RGB9E5_FLOAT,
	PVR_PIXEL_RG32_UINT, PVR_PIXEL_RG32_SINT, PVR_PIXEL_RG32_FLOAT,
	PVR_PIXEL_RGBA16_UNORM, PVR_PIXEL_RGBA16_SNORM, PVR_PIXEL_RGBA16_UINT, PVR_PIXEL_RGBA16_SINT, PVR_PIXEL_RGBA16_FLOAT,
	PVR_PIXEL_RGBA32_UINT, PVR_PIXEL_RGBA32_SINT, PVR_PIXEL_RGBA32_FLOAT,
	PVR_PIXEL_DEPTH16_UNORM, PVR_PIXEL_DEPTH32_FLOAT, PVR_PIXEL_STENCIL8,
	PVR_PIXEL_ETC2_RGB8, PVR_PIXEL_ETC2_RGB8_SRGB, PVR_PIXEL_ETC2_RGB8A1, PVR_PIXEL_ETC2_RGB8A1_SRGB,
	PVR_PIXEL_EAC_RGBA8, PVR_PIXEL_EAC_RGBA8_SRGB,
	PVR_PIXEL_EAC_R11_UNORM, PVR_PIXEL_EAC_R11_SNORM, PVR_PIXEL_EAC_RG11_UNORM, PVR_PIXEL_EAC_RG11_SNORM,
	PVR_PIXEL_ASTC_4X4, PVR_PIXEL_ASTC_5X4, PVR_PIXEL_ASTC_5X5, PVR_PIXEL_ASTC_6X5, PVR_PIXEL_ASTC_6X6, PVR_PIXEL_ASTC_8X5,
	PVR_PIXEL_ASTC_8X6, PVR_PIXEL_ASTC_8X8, PVR_PIXEL_ASTC_10X5, PVR_PIXEL_ASTC_10X6, PVR_PIXEL_ASTC_10X8,
	PVR_PIXEL_ASTC_10X10, PVR_PIXEL_ASTC_12X10, PVR_PIXEL_ASTC_12X12,
	PVR_PIXEL_ASTC_4X4_SRGB, PVR_PIXEL_ASTC_5X4_SRGB, PVR_PIXEL_ASTC_5X5_SRGB, PVR_PIXEL_ASTC_6X5_SRGB, PVR_PIXEL_ASTC_6X6_SRGB,
	PVR_PIXEL_ASTC_8X5_SRGB, PVR_PIXEL_ASTC_8X6_SRGB, PVR_PIXEL_ASTC_8X8_SRGB, PVR_PIXEL_ASTC_10X5_SRGB, PVR_PIXEL_ASTC_10X6_SRGB,
	PVR_PIXEL_ASTC_10X8_SRGB, PVR_PIXEL_ASTC_10X10_SRGB, PVR_PIXEL_ASTC_12X10_SRGB, PVR_PIXEL_ASTC_12X12_SRGB,
	PVR_PIXELS
};

/* where a component of what a shader reads comes from */
enum pvr_component { PVR_COMPONENT_0, PVR_COMPONENT_1, PVR_COMPONENT_2, PVR_COMPONENT_3, PVR_COMPONENT_ONE, PVR_COMPONENT_ZERO };

/*
 * How a shader makes a texel to store: a word it is given with the image. The conversion (the core's PVR_FMT) from bit 0
 * on, and from bit PVR_PACK_ORDER on four bits for each component, which one goes there.
 */
#define PVR_PACK_ORDER  16u
#define PVR_PACK_NONE   UINT32_MAX      /* no way for a shader to store a texel; it may be drawn to all the same */

struct pvr_pixel_info {
	uint8_t bytes;                  /* a texel's, or a block's */
	uint8_t block_width, block_height;
	uint8_t from[4];                /* enum pvr_component: red, green, blue and alpha */
	uint8_t srgb;                   /* which bits of the state say so. No conversion does it for a store: the shader has to */
	uint8_t group;                  /* bits of the state that go with the components; what they do is not known */
	bool astc;
	uint16_t code;                  /* the core's number for it */
	uint32_t pack;
};

/* NULL: none such */
const struct pvr_pixel_info *pvr_pixel_info(enum pvr_pixel pixel);

#endif /* PVR_PIXEL_H */
