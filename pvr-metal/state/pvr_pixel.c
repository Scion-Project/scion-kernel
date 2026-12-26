/* SPDX-License-Identifier: MIT-0 */
#include "pvr_pixel.h"

#include <stddef.h>

#define ONE             PVR_COMPONENT_ONE
#define ZERO            PVR_COMPONENT_ZERO

/* the fourth component first, as in a number */
#define RGBA_ORDER      (0x3210u << PVR_PACK_ORDER)
#define BGRA_ORDER      (0x3012u << PVR_PACK_ORDER)
#define A_ORDER         (0x0213u << PVR_PACK_ORDER)

/* bytes, block, components, srgb, group, astc, code, pack */
static const struct pvr_pixel_info pvr_pixel_list[PVR_PIXELS] = {
	[PVR_PIXEL_A8_UNORM] = { 1, 1, 1, { ZERO, ZERO, ZERO, 0 }, 0, 1, false, 0x00, A_ORDER | 0x3b },
	[PVR_PIXEL_R8_UNORM] = { 1, 1, 1, { 0, ZERO, ZERO, ONE }, 0, 1, false, 0x00, RGBA_ORDER | 0x3b },
	[PVR_PIXEL_R8_SRGB] = { 1, 1, 1, { 0, ZERO, ZERO, ONE }, 1, 1, false, 0x00, RGBA_ORDER | 0x3b },
	[PVR_PIXEL_R8_SNORM] = { 1, 1, 1, { 0, ZERO, ZERO, ONE }, 0, 1, false, 0x01, RGBA_ORDER | 0x29 },
	[PVR_PIXEL_R8_UINT] = { 1, 1, 1, { 0, ZERO, ZERO, ONE }, 0, 1, false, 0x00, RGBA_ORDER | 0x58 },
	[PVR_PIXEL_R8_SINT] = { 1, 1, 1, { 0, ZERO, ZERO, ONE }, 0, 1, false, 0x01, RGBA_ORDER | 0x45 },
	[PVR_PIXEL_R16_UNORM] = { 2, 1, 1, { 0, ZERO, ZERO, ONE }, 0, 1, false, 0x09, RGBA_ORDER | 0x39 },
	[PVR_PIXEL_R16_SNORM] = { 2, 1, 1, { 0, ZERO, ZERO, ONE }, 0, 1, false, 0x0a, RGBA_ORDER | 0x27 },
	[PVR_PIXEL_R16_UINT] = { 2, 1, 1, { 0, ZERO, ZERO, ONE }, 0, 1, false, 0x09, RGBA_ORDER | 0x57 },
	[PVR_PIXEL_R16_SINT] = { 2, 1, 1, { 0, ZERO, ZERO, ONE }, 0, 1, false, 0x0a, RGBA_ORDER | 0x44 },
	[PVR_PIXEL_R16_FLOAT] = { 2, 1, 1, { 0, ZERO, ZERO, ONE }, 0, 1, false, 0x0b, RGBA_ORDER | 0x0f },
	[PVR_PIXEL_RG8_UNORM] = { 2, 1, 1, { 0, 1, ZERO, ONE }, 0, 2, false, 0x07, RGBA_ORDER | 0x3b },
	[PVR_PIXEL_RG8_SRGB] = { 2, 1, 1, { 0, 1, ZERO, ONE }, 3, 2, false, 0x07, RGBA_ORDER | 0x3b },
	[PVR_PIXEL_RG8_SNORM] = { 2, 1, 1, { 0, 1, ZERO, ONE }, 0, 2, false, 0x08, RGBA_ORDER | 0x29 },
	[PVR_PIXEL_RG8_UINT] = { 2, 1, 1, { 0, 1, ZERO, ONE }, 0, 2, false, 0x07, RGBA_ORDER | 0x58 },
	[PVR_PIXEL_RG8_SINT] = { 2, 1, 1, { 0, 1, ZERO, ONE }, 0, 2, false, 0x08, RGBA_ORDER | 0x45 },
	[PVR_PIXEL_B5G6R5_UNORM] = { 2, 1, 1, { 2, 1, 0, ONE }, 0, 3, false, 0x05, BGRA_ORDER | 0x3a },
	/* the three below by the numbers in Mesa's volcanic/texstate.xml: A1R5G5B5, R5G5B5A1 and A4R4G4B4 there, from the highest bit
	 * on. Metal has no stores to them, and the vendor's driver was not seen with them */
	[PVR_PIXEL_B5G5R5A1_UNORM] = { 2, 1, 1, { 2, 1, 0, 3 }, 0, 1, false, 0x04, PVR_PACK_NONE },
	[PVR_PIXEL_A1B5G5R5_UNORM] = { 2, 1, 1, { 3, 2, 1, 0 }, 0, 0, false, 0x35, PVR_PACK_NONE },
	[PVR_PIXEL_A4B4G4R4_UNORM] = { 2, 1, 1, { 3, 2, 1, 0 }, 0, 0, false, 0x02, PVR_PACK_NONE },
	[PVR_PIXEL_R32_UINT] = { 4, 1, 1, { 0, ZERO, ZERO, ONE }, 0, 1, false, 0x18, RGBA_ORDER | 0x00 },
	[PVR_PIXEL_R32_SINT] = { 4, 1, 1, { 0, ZERO, ZERO, ONE }, 0, 1, false, 0x19, RGBA_ORDER | 0x00 },
	[PVR_PIXEL_R32_FLOAT] = { 4, 1, 1, { 0, ZERO, ZERO, ONE }, 0, 1, false, 0x12, RGBA_ORDER | 0x00 },
	[PVR_PIXEL_RG16_UNORM] = { 4, 1, 1, { 0, 1, ZERO, ONE }, 0, 2, false, 0x0f, RGBA_ORDER | 0x39 },
	[PVR_PIXEL_RG16_SNORM] = { 4, 1, 1, { 0, 1, ZERO, ONE }, 0, 2, false, 0x10, RGBA_ORDER | 0x27 },
	[PVR_PIXEL_RG16_UINT] = { 4, 1, 1, { 0, 1, ZERO, ONE }, 0, 2, false, 0x0f, RGBA_ORDER | 0x57 },
	[PVR_PIXEL_RG16_SINT] = { 4, 1, 1, { 0, 1, ZERO, ONE }, 0, 2, false, 0x10, RGBA_ORDER | 0x44 },
	[PVR_PIXEL_RG16_FLOAT] = { 4, 1, 1, { 0, 1, ZERO, ONE }, 0, 2, false, 0x11, RGBA_ORDER | 0x0f },
	[PVR_PIXEL_RGBA8_UNORM] = { 4, 1, 1, { 0, 1, 2, 3 }, 0, 0, false, 0x0c, RGBA_ORDER | 0x3b },
	[PVR_PIXEL_RGBA8_SRGB] = { 4, 1, 1, { 0, 1, 2, 3 }, 1, 0, false, 0x0c, RGBA_ORDER | 0x3b },
	[PVR_PIXEL_RGBA8_SNORM] = { 4, 1, 1, { 0, 1, 2, 3 }, 0, 0, false, 0x0d, RGBA_ORDER | 0x29 },
	[PVR_PIXEL_RGBA8_UINT] = { 4, 1, 1, { 0, 1, 2, 3 }, 0, 0, false, 0x0c, RGBA_ORDER | 0x58 },
	[PVR_PIXEL_RGBA8_SINT] = { 4, 1, 1, { 0, 1, 2, 3 }, 0, 0, false, 0x0d, RGBA_ORDER | 0x45 },
	[PVR_PIXEL_BGRA8_UNORM] = { 4, 1, 1, { 2, 1, 0, 3 }, 0, 1, false, 0x0c, BGRA_ORDER | 0x3b },
	[PVR_PIXEL_BGRA8_SRGB] = { 4, 1, 1, { 2, 1, 0, 3 }, 1, 1, false, 0x0c, BGRA_ORDER | 0x3b },
	[PVR_PIXEL_RGB10A2_UNORM] = { 4, 1, 1, { 0, 1, 2, 3 }, 0, 0, false, 0x0e, RGBA_ORDER | 0x37 },
	[PVR_PIXEL_RGB10A2_UINT] = { 4, 1, 1, { 0, 1, 2, 3 }, 0, 0, false, 0x0e, RGBA_ORDER | 0x56 },
	[PVR_PIXEL_BGR10A2_UNORM] = { 4, 1, 1, { 2, 1, 0, 3 }, 0, 1, false, 0x0e, BGRA_ORDER | 0x37 },
	[PVR_PIXEL_RG11B10_FLOAT] = { 4, 1, 1, { 0, 1, 2, ONE }, 0, 2, false, 0x3d, RGBA_ORDER | 0x0d },
	[PVR_PIXEL_RGB9E5_FLOAT] = { 4, 1, 1, { 0, 1, 2, ONE }, 0, 2, false, 0x1a, PVR_PACK_NONE },
	[PVR_PIXEL_RG32_UINT] = { 8, 1, 1, { 0, 1, ZERO, ONE }, 0, 2, false, 0x23, RGBA_ORDER | 0x00 },
	[PVR_PIXEL_RG32_SINT] = { 8, 1, 1, { 0, 1, ZERO, ONE }, 0, 2, false, 0x24, RGBA_ORDER | 0x00 },
	[PVR_PIXEL_RG32_FLOAT] = { 8, 1, 1, { 0, 1, ZERO, ONE }, 0, 2, false, 0x22, RGBA_ORDER | 0x00 },
	[PVR_PIXEL_RGBA16_UNORM] = { 8, 1, 1, { 0, 1, 2, 3 }, 0, 0, false, 0x1d, RGBA_ORDER | 0x39 },
	[PVR_PIXEL_RGBA16_SNORM] = { 8, 1, 1, { 0, 1, 2, 3 }, 0, 0, false, 0x1e, RGBA_ORDER | 0x27 },
	[PVR_PIXEL_RGBA16_UINT] = { 8, 1, 1, { 0, 1, 2, 3 }, 0, 0, false, 0x1d, RGBA_ORDER | 0x57 },
	[PVR_PIXEL_RGBA16_SINT] = { 8, 1, 1, { 0, 1, 2, 3 }, 0, 0, false, 0x1e, RGBA_ORDER | 0x44 },
	[PVR_PIXEL_RGBA16_FLOAT] = { 8, 1, 1, { 0, 1, 2, 3 }, 0, 0, false, 0x1c, RGBA_ORDER | 0x0f },
	[PVR_PIXEL_RGBA32_UINT] = { 16, 1, 1, { 0, 1, 2, 3 }, 0, 0, false, 0x30, RGBA_ORDER | 0x00 },
	[PVR_PIXEL_RGBA32_SINT] = { 16, 1, 1, { 0, 1, 2, 3 }, 0, 0, false, 0x31, RGBA_ORDER | 0x00 },
	[PVR_PIXEL_RGBA32_FLOAT] = { 16, 1, 1, { 0, 1, 2, 3 }, 0, 0, false, 0x2f, RGBA_ORDER | 0x00 },
	[PVR_PIXEL_DEPTH16_UNORM] = { 2, 1, 1, { 0, ZERO, ZERO, ONE }, 0, 1, false, 0x09, PVR_PACK_NONE },
	[PVR_PIXEL_DEPTH32_FLOAT] = { 4, 1, 1, { 0, ZERO, ZERO, ONE }, 0, 1, false, 0x12, PVR_PACK_NONE },
	[PVR_PIXEL_STENCIL8] = { 1, 1, 1, { 0, ZERO, ZERO, ONE }, 0, 1, false, 0x00, PVR_PACK_NONE },
	[PVR_PIXEL_ETC2_RGB8] = { 8, 4, 4, { 0, 1, 2, ONE }, 0, 2, false, 0x7e, PVR_PACK_NONE },
	[PVR_PIXEL_ETC2_RGB8_SRGB] = { 8, 4, 4, { 0, 1, 2, ONE }, 1, 2, false, 0x7e, PVR_PACK_NONE },
	[PVR_PIXEL_ETC2_RGB8A1] = { 8, 4, 4, { 0, 1, 2, 3 }, 0, 0, false, 0x80, PVR_PACK_NONE },
	[PVR_PIXEL_ETC2_RGB8A1_SRGB] = { 8, 4, 4, { 0, 1, 2, 3 }, 1, 0, false, 0x80, PVR_PACK_NONE },
	[PVR_PIXEL_EAC_RGBA8] = { 16, 4, 4, { 0, 1, 2, 3 }, 0, 0, false, 0x7f, PVR_PACK_NONE },
	[PVR_PIXEL_EAC_RGBA8_SRGB] = { 16, 4, 4, { 0, 1, 2, 3 }, 1, 0, false, 0x7f, PVR_PACK_NONE },
	[PVR_PIXEL_EAC_R11_UNORM] = { 8, 4, 4, { 0, ZERO, ZERO, ONE }, 0, 1, false, 0x81, PVR_PACK_NONE },
	[PVR_PIXEL_EAC_R11_SNORM] = { 8, 4, 4, { 0, ZERO, ZERO, ONE }, 0, 1, false, 0x82, PVR_PACK_NONE },
	[PVR_PIXEL_EAC_RG11_UNORM] = { 16, 4, 4, { 0, 1, ZERO, ONE }, 0, 2, false, 0x83, PVR_PACK_NONE },
	[PVR_PIXEL_EAC_RG11_SNORM] = { 16, 4, 4, { 0, 1, ZERO, ONE }, 0, 2, false, 0x84, PVR_PACK_NONE },
	[PVR_PIXEL_ASTC_4X4] = { 16, 4, 4, { 0, 1, 2, 3 }, 0, 0, true, 0x62, PVR_PACK_NONE },
	[PVR_PIXEL_ASTC_5X4] = { 16, 5, 4, { 0, 1, 2, 3 }, 0, 0, true, 0x63, PVR_PACK_NONE },
	[PVR_PIXEL_ASTC_5X5] = { 16, 5, 5, { 0, 1, 2, 3 }, 0, 0, true, 0x64, PVR_PACK_NONE },
	[PVR_PIXEL_ASTC_6X5] = { 16, 6, 5, { 0, 1, 2, 3 }, 0, 0, true, 0x65, PVR_PACK_NONE },
	[PVR_PIXEL_ASTC_6X6] = { 16, 6, 6, { 0, 1, 2, 3 }, 0, 0, true, 0x66, PVR_PACK_NONE },
	[PVR_PIXEL_ASTC_8X5] = { 16, 8, 5, { 0, 1, 2, 3 }, 0, 0, true, 0x67, PVR_PACK_NONE },
	[PVR_PIXEL_ASTC_8X6] = { 16, 8, 6, { 0, 1, 2, 3 }, 0, 0, true, 0x68, PVR_PACK_NONE },
	[PVR_PIXEL_ASTC_8X8] = { 16, 8, 8, { 0, 1, 2, 3 }, 0, 0, true, 0x69, PVR_PACK_NONE },
	[PVR_PIXEL_ASTC_10X5] = { 16, 10, 5, { 0, 1, 2, 3 }, 0, 0, true, 0x6a, PVR_PACK_NONE },
	[PVR_PIXEL_ASTC_10X6] = { 16, 10, 6, { 0, 1, 2, 3 }, 0, 0, true, 0x6b, PVR_PACK_NONE },
	[PVR_PIXEL_ASTC_10X8] = { 16, 10, 8, { 0, 1, 2, 3 }, 0, 0, true, 0x6c, PVR_PACK_NONE },
	[PVR_PIXEL_ASTC_10X10] = { 16, 10, 10, { 0, 1, 2, 3 }, 0, 0, true, 0x6d, PVR_PACK_NONE },
	[PVR_PIXEL_ASTC_12X10] = { 16, 12, 10, { 0, 1, 2, 3 }, 0, 0, true, 0x6e, PVR_PACK_NONE },
	[PVR_PIXEL_ASTC_12X12] = { 16, 12, 12, { 0, 1, 2, 3 }, 0, 0, true, 0x6f, PVR_PACK_NONE },
	[PVR_PIXEL_ASTC_4X4_SRGB] = { 16, 4, 4, { 0, 1, 2, 3 }, 1, 0, true, 0x62, PVR_PACK_NONE },
	[PVR_PIXEL_ASTC_5X4_SRGB] = { 16, 5, 4, { 0, 1, 2, 3 }, 1, 0, true, 0x63, PVR_PACK_NONE },
	[PVR_PIXEL_ASTC_5X5_SRGB] = { 16, 5, 5, { 0, 1, 2, 3 }, 1, 0, true, 0x64, PVR_PACK_NONE },
	[PVR_PIXEL_ASTC_6X5_SRGB] = { 16, 6, 5, { 0, 1, 2, 3 }, 1, 0, true, 0x65, PVR_PACK_NONE },
	[PVR_PIXEL_ASTC_6X6_SRGB] = { 16, 6, 6, { 0, 1, 2, 3 }, 1, 0, true, 0x66, PVR_PACK_NONE },
	[PVR_PIXEL_ASTC_8X5_SRGB] = { 16, 8, 5, { 0, 1, 2, 3 }, 1, 0, true, 0x67, PVR_PACK_NONE },
	[PVR_PIXEL_ASTC_8X6_SRGB] = { 16, 8, 6, { 0, 1, 2, 3 }, 1, 0, true, 0x68, PVR_PACK_NONE },
	[PVR_PIXEL_ASTC_8X8_SRGB] = { 16, 8, 8, { 0, 1, 2, 3 }, 1, 0, true, 0x69, PVR_PACK_NONE },
	[PVR_PIXEL_ASTC_10X5_SRGB] = { 16, 10, 5, { 0, 1, 2, 3 }, 1, 0, true, 0x6a, PVR_PACK_NONE },
	[PVR_PIXEL_ASTC_10X6_SRGB] = { 16, 10, 6, { 0, 1, 2, 3 }, 1, 0, true, 0x6b, PVR_PACK_NONE },
	[PVR_PIXEL_ASTC_10X8_SRGB] = { 16, 10, 8, { 0, 1, 2, 3 }, 1, 0, true, 0x6c, PVR_PACK_NONE },
	[PVR_PIXEL_ASTC_10X10_SRGB] = { 16, 10, 10, { 0, 1, 2, 3 }, 1, 0, true, 0x6d, PVR_PACK_NONE },
	[PVR_PIXEL_ASTC_12X10_SRGB] = { 16, 12, 10, { 0, 1, 2, 3 }, 1, 0, true, 0x6e, PVR_PACK_NONE },
	[PVR_PIXEL_ASTC_12X12_SRGB] = { 16, 12, 12, { 0, 1, 2, 3 }, 1, 0, true, 0x6f, PVR_PACK_NONE },
};

const struct pvr_pixel_info *
pvr_pixel_info(enum pvr_pixel pixel)
{
	if ((unsigned)pixel >= PVR_PIXELS || pvr_pixel_list[pixel].bytes == 0) {
		return NULL;
	}
	return &pvr_pixel_list[pixel];
}
