/* SPDX-License-Identifier: MIT-0 */
#include "pvr_sim_image.h"
#include "pvr_sim_samples.h"

#include <math.h>

enum pvr_sim_kind { PVR_SIM_UNSIGNED, PVR_SIM_SIGNED, PVR_SIM_FLOATS };

/* how a texel is taken apart, by the core's number for its format */
struct pvr_sim_format {
	uint8_t code, components, bits;
	enum pvr_sim_kind kind;
};

static const struct pvr_sim_format pvr_sim_formats[] = {
	{ 0x00, 1, 8, PVR_SIM_UNSIGNED }, { 0x01, 1, 8, PVR_SIM_SIGNED }, { 0x07, 2, 8, PVR_SIM_UNSIGNED }, { 0x08, 2, 8, PVR_SIM_SIGNED },
	{ 0x09, 1, 16, PVR_SIM_UNSIGNED }, { 0x0a, 1, 16, PVR_SIM_SIGNED }, { 0x0b, 1, 16, PVR_SIM_FLOATS },
	{ 0x0c, 4, 8, PVR_SIM_UNSIGNED }, { 0x0d, 4, 8, PVR_SIM_SIGNED }, { 0x0f, 2, 16, PVR_SIM_UNSIGNED }, { 0x10, 2, 16, PVR_SIM_SIGNED },
	{ 0x11, 2, 16, PVR_SIM_FLOATS }, { 0x12, 1, 32, PVR_SIM_FLOATS }, { 0x18, 1, 32, PVR_SIM_UNSIGNED }, { 0x19, 1, 32, PVR_SIM_SIGNED },
	{ 0x1c, 4, 16, PVR_SIM_FLOATS }, { 0x1d, 4, 16, PVR_SIM_UNSIGNED }, { 0x1e, 4, 16, PVR_SIM_SIGNED }, { 0x22, 2, 32, PVR_SIM_FLOATS },
	{ 0x23, 2, 32, PVR_SIM_UNSIGNED }, { 0x24, 2, 32, PVR_SIM_SIGNED }, { 0x2f, 4, 32, PVR_SIM_FLOATS }, { 0x30, 4, 32, PVR_SIM_UNSIGNED },
	{ 0x31, 4, 32, PVR_SIM_SIGNED },
};

/* those whose components are not as wide as each other: so many bits for each from the lowest on */
#define PVR_SIM_4444            0x02u
#define PVR_SIM_5551            0x04u
#define PVR_SIM_565             0x05u
#define PVR_SIM_1555            0x35u
#define PVR_SIM_RGB10A2         0x0eu
#define PVR_SIM_RGB9E5          0x1au
#define PVR_SIM_RG11B10         0x3du

static uint32_t
pvr_sim_field(const uint32_t *word, unsigned bit, unsigned width)
{
	uint64_t pair = word[bit / 32u];

	if (bit % 32u + width > 32u) {
		pair |= (uint64_t)word[bit / 32u + 1u] << 32;
	}
	return (uint32_t)(pair >> bit % 32u & ((1ull << width) - 1u));
}

/* any pixel with the number will do: they are as large as each other */
static enum pvr_pixel
pvr_sim_pixel(uint32_t code)
{
	for (unsigned pixel = PVR_PIXEL_NONE; pixel < PVR_PIXELS; pixel++) {
		const struct pvr_pixel_info *info = pvr_pixel_info((enum pvr_pixel)pixel);

		if (info != NULL && info->code == code) {
			return (enum pvr_pixel)pixel;
		}
	}
	return PVR_PIXEL_NONE;
}

uint32_t
pvr_sim_texel_bytes(uint32_t code)
{
	const struct pvr_pixel_info *info = pvr_pixel_info(pvr_sim_pixel(code));

	return info != NULL && info->block_width == 1 ? info->bytes : 0;
}

static void
pvr_sim_image_fields(const uint32_t word[PVR_IMAGE_WORDS], struct pvr_sim_image *image)
{
	uint32_t depth;

	memset(image, 0, sizeof(*image));
	image->type = (enum pvr_image_type)pvr_sim_field(word, 0, 3);
	image->code = pvr_sim_field(word, 15, 12);
	image->from[3] = (uint8_t)pvr_sim_field(word, 3, 3);
	image->from[2] = (uint8_t)pvr_sim_field(word, 6, 3);
	image->from[1] = (uint8_t)pvr_sim_field(word, 9, 3);
	image->from[0] = (uint8_t)pvr_sim_field(word, 12, 3);
	image->size = (struct pvr_size){ pvr_sim_field(word, 27, 15) + 1u, pvr_sim_field(word, 42, 15) + 1u, 1 };
	image->address = (uint64_t)pvr_sim_field(word, 96, 8) << 32 | word[2];
	depth = pvr_sim_field(word, 112, 13) + 1u;
	image->layers = 1;
	if (image->type == PVR_IMAGE_LINEAR) {
		image->stride = pvr_sim_field(word, 110, 15) + 1u;
	} else if (image->type == PVR_IMAGE_3D) {
		image->size.depth = depth;
	} else {
		image->layers = depth;
	}
	image->first_level = pvr_sim_field(word, 128, 4);
	image->levels = pvr_sim_field(word, 138, 4) + 1u;
	image->srgb = pvr_sim_field(word, 132, 2) != 0;
	image->samples_log2 = pvr_sim_field(word, 134, 2);
}

bool
pvr_sim_image_get(struct pvr_sim *sim, uint32_t bank, uint32_t index, struct pvr_sim_image *image)
{
	uint32_t handle, word[PVR_IMAGE_WORDS], levels, largest;

	if (!pvr_sim_get(sim, bank, index, &handle)) {
		return false;
	}
	sim->handle[0] = handle;
	if (!sim->memory.read(sim->memory.owner, PVR_SIM_STATES + ((uint64_t)handle << 4), word, sizeof(word))) {
		return pvr_sim_stop(sim, "an image that is not there");
	}
	pvr_sim_image_fields(word, image);
	/* the state says whether there are levels, not how many: a layer has room for all then */
	largest = image->size.width > image->size.height ? image->size.width : image->size.height;
	largest = image->size.depth > largest ? image->size.depth : largest;
	levels = pvr_sim_field(word, 125, 1) != 0 ? 32u - (uint32_t)__builtin_clz(largest) : 1u;
	if (image->type > PVR_IMAGE_LINEAR || image->first_level + image->levels > levels ||
	    !pvr_layout_make(&image->layout, pvr_sim_pixel(image->code), image->size, image->type == PVR_IMAGE_3D, levels)) {
		return pvr_sim_stop(sim, "the state of an image that is not known");
	}
	return true;
}

struct pvr_size
pvr_sim_image_size(const struct pvr_sim_image *image, uint32_t level)
{
	level += image->first_level;
	return (struct pvr_size){ pvr_level_side(image->size.width, level), pvr_level_side(image->size.height, level),
		pvr_level_side(image->size.depth, level) };
}

uint64_t
pvr_sim_image_texel(const struct pvr_sim_image *image, uint32_t level, uint32_t x, uint32_t y, uint32_t z, uint32_t layer)
{
	if (image->type == PVR_IMAGE_LINEAR) {
		return image->address + ((uint64_t)y * image->stride + x) * image->layout.bytes;
	}
	return image->address + layer * image->layout.layer + pvr_layout_texel(&image->layout, image->first_level + level, x, y, z);
}

uint64_t
pvr_sim_image_sample(const struct pvr_sim_image *image, uint32_t x, uint32_t y, uint32_t sample)
{
	return image->address + pvr_sim_sample_index(image->size.width, image->samples_log2, x, y, sample) * image->layout.bytes;
}

static uint32_t
pvr_sim_normal(uint32_t bits, unsigned width, enum pvr_sim_kind kind)
{
	int32_t whole = (int32_t)(bits << (32u - width)) >> (32u - width);

	if (kind == PVR_SIM_UNSIGNED) {
		return pvr_sim_as_bits((float)((double)bits / (double)((1ull << width) - 1u)));
	}
	return pvr_sim_as_bits(fmaxf((float)((double)whole / (double)((1ull << (width - 1u)) - 1u)), -1.0f));
}

/* floats of 11 and 10 bits: five of them the exponent, none a sign */
static uint32_t
pvr_sim_small_float(uint32_t bits, unsigned mantissa)
{
	return pvr_sim_as_bits(pvr_sim_from_half((uint16_t)(bits << (10u - mantissa))));
}

/* a texel of two bytes: so many bits for each component, from the lowest on */
static bool
pvr_sim_image_small(uint32_t word, const uint8_t bits[4], uint32_t to[4])
{
	for (unsigned i = 0; i < 4 && bits[i] != 0; i++) {
		to[i] = pvr_sim_normal(word & ((1u << bits[i]) - 1u), bits[i], PVR_SIM_UNSIGNED);
		word >>= bits[i];
	}
	return true;
}

static bool
pvr_sim_image_uneven(uint32_t code, uint32_t word, bool as_float, uint32_t to[4])
{
	static const uint8_t place[4] = { 0, 10, 20, 30 };

	switch (code) {
	case PVR_SIM_565: return pvr_sim_image_small(word, (const uint8_t[4]){ 5, 6, 5, 0 }, to) && as_float;
	case PVR_SIM_5551: return pvr_sim_image_small(word, (const uint8_t[4]){ 5, 5, 5, 1 }, to) && as_float;
	case PVR_SIM_1555: return pvr_sim_image_small(word, (const uint8_t[4]){ 1, 5, 5, 5 }, to) && as_float;
	case PVR_SIM_4444: return pvr_sim_image_small(word, (const uint8_t[4]){ 4, 4, 4, 4 }, to) && as_float;
	case PVR_SIM_RGB10A2:
		for (unsigned i = 0; i < 4; i++) {
			unsigned width = i < 3 ? 10 : 2;
			uint32_t bits = word >> place[i] & ((1u << width) - 1u);

			to[i] = as_float ? pvr_sim_normal(bits, width, PVR_SIM_UNSIGNED) : bits;
		}
		return true;
	case PVR_SIM_RG11B10:
		to[0] = pvr_sim_small_float(word & 0x7ffu, 6);
		to[1] = pvr_sim_small_float(word >> 11 & 0x7ffu, 6);
		to[2] = pvr_sim_small_float(word >> 22, 5);
		return as_float;
	case PVR_SIM_RGB9E5:
		for (unsigned i = 0; i < 3; i++) {
			to[i] = pvr_sim_as_bits(ldexpf((float)(word >> (9u * i) & 0x1ffu), (int)(word >> 27) - 24));
		}
		return as_float;
	default:
		return false;
	}
}

static bool
pvr_sim_image_even(uint32_t code, const uint32_t word[4], bool as_float, uint32_t to[4])
{
	const struct pvr_sim_format *f = NULL;

	for (unsigned i = 0; i < sizeof(pvr_sim_formats) / sizeof(pvr_sim_formats[0]); i++) {
		f = pvr_sim_formats[i].code == code ? &pvr_sim_formats[i] : f;
	}
	if (f == NULL || (f->bits == 32 && as_float != (f->kind == PVR_SIM_FLOATS))) {
		return false;
	}
	for (unsigned i = 0; i < f->components; i++) {
		uint32_t bits = pvr_sim_field(word, i * f->bits, f->bits);

		if (f->bits == 32) {
			to[i] = bits;
		} else if (f->kind == PVR_SIM_FLOATS) {
			to[i] = pvr_sim_as_bits(pvr_sim_from_half((uint16_t)bits));
		} else if (as_float) {
			to[i] = pvr_sim_normal(bits, f->bits, f->kind);
		} else {
			to[i] = f->kind == PVR_SIM_SIGNED ? (uint32_t)((int32_t)(bits << (32u - f->bits)) >> (32u - f->bits)) : bits;
		}
	}
	return as_float || f->kind != PVR_SIM_FLOATS;
}

void
pvr_sim_image_order(const struct pvr_sim_image *image, bool as_float, const uint32_t from[4], uint32_t to[4])
{
	for (unsigned i = 0; i < 4; i++) {
		to[i] = image->from[i] <= PVR_COMPONENT_3 ? from[image->from[i]] : image->from[i] == PVR_COMPONENT_ZERO ? 0 :
		    as_float ? pvr_sim_as_bits(1.0f) : 1u;
	}
}

static uint32_t
pvr_sim_from_srgb(uint32_t bits)
{
	float f = pvr_sim_as_float(bits);

	return pvr_sim_as_bits(f <= 0.04045f ? f / 12.92f : powf((f + 0.055f) / 1.055f, 2.4f));
}

bool
pvr_sim_image_read(struct pvr_sim *sim, const struct pvr_sim_image *image, uint64_t address, bool as_float, uint32_t to[4])
{
	uint32_t word[4] = { 0 }, parts[4] = { 0 };
	uint32_t bytes = pvr_sim_texel_bytes(image->code);

	if (bytes == 0) {
		return pvr_sim_stop(sim, "an image of blocks, which nothing here takes apart");
	}
	if (!sim->memory.read(sim->memory.owner, address, word, bytes)) {
		return pvr_sim_stop(sim, "a texel that is not there");
	}
	if (!pvr_sim_image_uneven(image->code, word[0], as_float, parts) && !pvr_sim_image_even(image->code, word, as_float, parts)) {
		return pvr_sim_stop(sim, "an image read as something it is not");
	}
	for (unsigned i = 0; i < 3 && image->srgb; i++) {
		parts[i] = pvr_sim_from_srgb(parts[i]);
	}
	pvr_sim_image_order(image, as_float, parts, to);
	return true;
}
