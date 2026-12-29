/* SPDX-License-Identifier: MIT-0 */
/* A pixel as an image has it, from the words a tile has of it. */
#include "pvr_core_parts.h"

#include "hakios.pvr_target.h"

#include <assert.h>              /* format_r11g11b10f.h wants it */

#include "util/format_r11g11b10f.h"
#include "util/format_srgb.h"
#include "util/half_float.h"

#include <string.h>

static uint32_t
pvr_core_half(const uint32_t *pixel, uint32_t part)
{
	return pixel[part / 2] >> (16 * (part & 1)) & 0xffff;
}

static uint32_t
pvr_core_part_bits(const struct pvr_core_store *s, const uint32_t *pixel, unsigned place, uint32_t most)
{
	const uint32_t part = s->swizzle[place];
	float f;

	if (part > 3) {
		return 0;
	}
	if (!s->halves) {
		const uint32_t byte = pixel[0] >> (8 * part) & 0xff;

		return most == 255 ? byte : (uint32_t)((float)byte / 255.0f * (float)most + 0.5f);
	}
	f = _mesa_half_to_float((uint16_t)pvr_core_half(pixel, part));
	f = !(f > 0) ? 0 : f > 1 ? 1 : f;
	if (s->srgb != 0 && part != 3) {
		f = util_format_linear_to_srgb_float(f);
	}
	return (uint32_t)(f * (float)most + 0.5f);
}

static float
pvr_core_part_float(const struct pvr_core_store *s, const uint32_t *pixel, unsigned place)
{
	return s->swizzle[place] > 3 ? 0 : _mesa_half_to_float((uint16_t)pvr_core_half(pixel, s->swizzle[place]));
}

/* bytes and words as they are */
static uint32_t
pvr_core_copy(uint8_t *to, const struct pvr_core_store *s, const uint32_t *pixel, uint32_t part, uint32_t parts)
{
	for (uint32_t i = 0; i < parts; i++) {
		if (s->swizzle[i] < 4) {
			memcpy(to + i * part, (const uint8_t *)pixel + s->swizzle[i] * part, part);
		} else {
			memset(to + i * part, 0, part);
		}
	}
	return part * parts;
}

/* a pixel of two bytes: so many bits for each part, from the lowest on */
static uint32_t
pvr_core_small(uint8_t *to, const struct pvr_core_store *s, const uint32_t *pixel, const uint8_t bits[4])
{
	uint32_t word = 0, at = 0;

	for (uint32_t i = 0; i < 4; at += bits[i++]) {
		word |= pvr_core_part_bits(s, pixel, i, (1u << bits[i]) - 1u) << at;
	}
	to[0] = (uint8_t)word;
	to[1] = (uint8_t)(word >> 8);
	return 2;
}

uint32_t
pvr_core_pack(uint8_t to[16], const struct pvr_core_store *s, const uint32_t *pixel)
{
	uint32_t word = 0;

	switch ((enum pvr_pack)s->pack) {
	case PVR_PACK_8:
	case PVR_PACK_8_8:
	case PVR_PACK_8_8_8_8: {
		const uint32_t parts = s->pack == PVR_PACK_8 ? 1 : s->pack == PVR_PACK_8_8 ? 2 : 4;

		if (!s->normalised) {
			return pvr_core_copy(to, s, pixel, 1, parts);
		}
		for (uint32_t i = 0; i < parts; i++) {
			to[i] = (uint8_t)pvr_core_part_bits(s, pixel, i, 255);
		}
		return parts;
	}
	case PVR_PACK_10_10_10_2:
		for (uint32_t i = 0; i < 4; i++) {
			word |= pvr_core_part_bits(s, pixel, i, i == 3 ? 3 : 1023) << (10 * i);
		}
		memcpy(to, &word, 4);
		return 4;
	case PVR_PACK_5_6_5: return pvr_core_small(to, s, pixel, (const uint8_t[4]){ 5, 6, 5, 0 });
	case PVR_PACK_5_5_5_1: return pvr_core_small(to, s, pixel, (const uint8_t[4]){ 5, 5, 5, 1 });
	case PVR_PACK_1_5_5_5: return pvr_core_small(to, s, pixel, (const uint8_t[4]){ 1, 5, 5, 5 });
	case PVR_PACK_4_4_4_4: return pvr_core_small(to, s, pixel, (const uint8_t[4]){ 4, 4, 4, 4 });
	case PVR_PACK_F11_F11_F10:
		word = float3_to_r11g11b10f((const float[3]){ pvr_core_part_float(s, pixel, 0), pvr_core_part_float(s, pixel, 1), pvr_core_part_float(s, pixel, 2) });
		memcpy(to, &word, 4);
		return 4;
	case PVR_PACK_F16:
	case PVR_PACK_16: return pvr_core_copy(to, s, pixel, 2, 1);
	case PVR_PACK_F16_F16:
	case PVR_PACK_16_16: return pvr_core_copy(to, s, pixel, 2, 2);
	case PVR_PACK_F16_F16_F16_F16:
	case PVR_PACK_16_16_16_16: return pvr_core_copy(to, s, pixel, 2, 4);
	case PVR_PACK_32: return pvr_core_copy(to, s, pixel, 4, 1);
	case PVR_PACK_32_32: return pvr_core_copy(to, s, pixel, 4, 2);
	case PVR_PACK_32_32_32_32: return pvr_core_copy(to, s, pixel, 4, 4);
	}
	pvr_core_stop("a way to pack a pixel that is not known", s->pack);
}

/* -- an average -- */

static float
pvr_core_part(const struct pvr_core_store *s, const uint32_t *pixel, uint32_t part)
{
	if (s->halves) {
		return _mesa_half_to_float((uint16_t)pvr_core_half(pixel, part));
	}
	if (s->normalised) {
		return (float)(pixel[0] >> (8 * part) & 0xff) / 255.0f;
	}
	pvr_core_stop("not here: an average of bits the core knows nothing about", s->pack);
}

void
pvr_core_average(uint32_t to[PVR_CORE_PIXEL_WORDS], const struct pvr_core_store *s, const uint32_t *sample, uint32_t apart, uint32_t n)
{
	memset(to, 0, PVR_CORE_PIXEL_WORDS * sizeof(to[0]));
	for (uint32_t part = 0; part < 4; part++) {
		float sum = 0;

		if (s->halves && s->swizzle[part] > 3 && part > 1) {
			continue;               /* of two halves there is one word only */
		}
		for (uint32_t i = 0; i < n; i++) {
			sum += pvr_core_part(s, sample + (size_t)i * apart, part);
		}
		if (s->halves) {
			to[part / 2] |= (uint32_t)_mesa_float_to_half(sum / (float)n) << (16 * (part & 1));
		} else {
			to[0] |= (uint32_t)(sum / (float)n * 255.0f + 0.5f) << (8 * part);
		}
	}
}
