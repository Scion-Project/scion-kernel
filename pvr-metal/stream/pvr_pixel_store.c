/* SPDX-License-Identifier: MIT-0 */
#include "pvr_pixel_store.h"

#include <stddef.h>

#define PVR_SWIZZLE_NONE        5u

/* the formats the core packs; all others are bits to it */
static const struct pvr_pixel_packed {
	enum pvr_pack pack;
	bool here, normalised, halves;
} pvr_pixel_packed[PVR_PIXELS] = {
	[PVR_PIXEL_A8_UNORM] = { PVR_PACK_8, true, true, false },
	[PVR_PIXEL_R8_UNORM] = { PVR_PACK_8, true, true, false },
	[PVR_PIXEL_R8_SRGB] = { PVR_PACK_8, true, true, true },
	[PVR_PIXEL_RG8_UNORM] = { PVR_PACK_8_8, true, true, false },
	[PVR_PIXEL_RG8_SRGB] = { PVR_PACK_8_8, true, true, true },
	[PVR_PIXEL_B5G6R5_UNORM] = { PVR_PACK_5_6_5, true, true, false },
	[PVR_PIXEL_B5G5R5A1_UNORM] = { PVR_PACK_5_5_5_1, true, true, false },
	[PVR_PIXEL_A1B5G5R5_UNORM] = { PVR_PACK_1_5_5_5, true, true, false },
	[PVR_PIXEL_A4B4G4R4_UNORM] = { PVR_PACK_4_4_4_4, true, true, false },
	[PVR_PIXEL_RGBA8_UNORM] = { PVR_PACK_8_8_8_8, true, true, false },
	[PVR_PIXEL_RGBA8_SRGB] = { PVR_PACK_8_8_8_8, true, true, true },
	[PVR_PIXEL_BGRA8_UNORM] = { PVR_PACK_8_8_8_8, true, true, false },
	[PVR_PIXEL_BGRA8_SRGB] = { PVR_PACK_8_8_8_8, true, true, true },
	[PVR_PIXEL_RGB10A2_UNORM] = { PVR_PACK_10_10_10_2, true, true, true },
	[PVR_PIXEL_BGR10A2_UNORM] = { PVR_PACK_10_10_10_2, true, true, true },
	[PVR_PIXEL_RG11B10_FLOAT] = { PVR_PACK_F11_F11_F10, true, false, true },
	[PVR_PIXEL_R16_FLOAT] = { PVR_PACK_F16, true, false, true },
	[PVR_PIXEL_RG16_FLOAT] = { PVR_PACK_F16_F16, true, false, true },
	[PVR_PIXEL_RGBA16_FLOAT] = { PVR_PACK_F16_F16_F16_F16, true, false, true },
};

/* which component of the shader's goes to each of the image's */
static void
pvr_pixel_order(uint8_t swizzle[4], const uint8_t from[4])
{
	for (uint32_t i = 0; i < 4; i++) {
		swizzle[i] = PVR_SWIZZLE_NONE;
		for (uint32_t k = 0; k < 4; k++) {
			if (from[k] == PVR_COMPONENT_0 + i) {
				swizzle[i] = (uint8_t)k;
			}
		}
	}
}

static uint32_t
pvr_pixel_store_bits(uint32_t bytes, struct pvr_store *store)
{
	const uint32_t parts = bytes == 16 ? 4 : bytes == 8 ? 2 : 1;

	store->pack = bytes == 1 ? PVR_PACK_8 : bytes == 2 ? PVR_PACK_16 : bytes == 4 ? PVR_PACK_32 :
	    bytes == 8 ? PVR_PACK_32_32 : PVR_PACK_32_32_32_32;
	for (uint32_t i = 0; i < 4; i++) {
		store->swizzle[i] = i < parts ? (uint8_t)i : PVR_SWIZZLE_NONE;
	}
	return parts;
}

uint32_t
pvr_pixel_store(enum pvr_pixel pixel, struct pvr_store *store)
{
	const struct pvr_pixel_info *info = pvr_pixel_info(pixel);
	const struct pvr_pixel_packed *packed;

	if (info == NULL || (!pvr_pixel_packed[pixel].here && info->pack == PVR_PACK_NONE)) {
		return 0;
	}
	packed = &pvr_pixel_packed[pixel];
	store->normalised = packed->normalised;
	store->halves = packed->halves;
	store->srgb = info->srgb;
	if (!packed->here) {
		return pvr_pixel_store_bits(info->bytes, store);
	}
	store->pack = packed->pack;
	pvr_pixel_order(store->swizzle, info->from);
	if (pixel == PVR_PIXEL_A8_UNORM) {
		store->swizzle[0] = 0;          /* the compiler keeps a lone alpha where red would be */
	}
	/* two halves to a word; what has no alpha still has room for it */
	return packed->halves && info->from[2] != PVR_COMPONENT_ZERO ? 2 : 1;
}
