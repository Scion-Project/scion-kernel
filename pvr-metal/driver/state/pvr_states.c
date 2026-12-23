/* SPDX-License-Identifier: MIT-0 */
/* Metal's samplers, blending and depth and stencil states, looked at once and kept for every draw after. */
#include <string.h>

#include "mm_state.h"

#include "NativeMetalObjects.h"
#include "pvr_sampler.h"

/* -- samplers -- */

#define MTL_ADDRESS_ZERO        4u
#define MTL_ADDRESS_BORDER      5u
#define MTL_ADDRESSES           6u
#define MTL_MIP_NONE            0u
#define MTL_MIP_LINEAR          2u
#define MTL_COMPARE_ALWAYS      7u

/* Outside of the texture there is 0 or the border's colour, and one sampler has one such colour. False: it would need two */
static bool
pvr_sampler_outside(const struct mm_own_sampler *s, struct pvr_sampler *out)
{
	bool zero = false, border = false;

	for (unsigned axis = 0; axis < 3; axis++) {
		zero |= s->address[axis] == MTL_ADDRESS_ZERO;
		border |= s->address[axis] == MTL_ADDRESS_BORDER;
	}
	out->border = border ? (enum pvr_border)s->border_color : PVR_BORDER_CLEAR;
	return !zero || out->border == PVR_BORDER_CLEAR;
}

static uint32_t
pvr_power_below(uint32_t n)
{
	return n == 0 ? 1u : n >= 16u ? 16u : 1u << (31 - __builtin_clz(n));
}

bool
mm_sampler_pack(const struct mm_own_sampler *s, uint32_t words[8])
{
	static const uint8_t address[MTL_ADDRESSES] = {
		PVR_ADDRESS_CLAMP, PVR_ADDRESS_MIRROR_CLAMP, PVR_ADDRESS_REPEAT, PVR_ADDRESS_MIRROR, PVR_ADDRESS_BORDER, PVR_ADDRESS_BORDER,
	};
	struct pvr_sampler out = { .mag_linear = s->mag_filter != 0, .min_linear = s->min_filter != 0, .mip_linear = s->mip_filter == MTL_MIP_LINEAR,
		.compare = (enum pvr_sampler_compare)s->compare, .anisotropy = pvr_power_below(s->max_anisotropy),
		.least_level = s->lod_min, .most_level = s->lod_max, .texels = !s->normalized };

	if (s->min_filter > 1 || s->mag_filter > 1 || s->mip_filter > MTL_MIP_LINEAR || s->compare > MTL_COMPARE_ALWAYS || s->border_color > PVR_BORDER_WHITE) {
		return false;
	}
	for (unsigned axis = 0; axis < 3; axis++) {
		if (s->address[axis] >= MTL_ADDRESSES) {
			return false;
		}
		out.address[axis] = (enum pvr_address_mode)address[s->address[axis]];
	}
	if (s->mip_filter == MTL_MIP_NONE) {
		/* the nearest level of a quarter is 0; but it is more than none, so that a texture made smaller is filtered as such */
		out.least_level = 0.0f;
		out.most_level = 0.25f;
	}
	memset(words, 0, 8 * sizeof(words[0]));
	return pvr_sampler_outside(s, &out) && pvr_sampler_state(&out, words);
}

/* -- blending -- */

#define MTL_BLEND_OPERATIONS    5u
#define MTL_BLEND_FACTORS       15u     /* without those of a second colour */

bool
mm_blend_pack(uint64_t mtl_format, const struct NmbColorAttachment *c, struct mm_blend_state *out)
{
	(void)mtl_format;
	if (c->write_mask > 0xf || c->rgb_operation >= MTL_BLEND_OPERATIONS || c->alpha_operation >= MTL_BLEND_OPERATIONS ||
	    c->source_rgb >= MTL_BLEND_FACTORS || c->destination_rgb >= MTL_BLEND_FACTORS || c->source_alpha >= MTL_BLEND_FACTORS ||
	    c->destination_alpha >= MTL_BLEND_FACTORS) {
		return false;
	}
	*out = (struct mm_blend_state){ .set = true, .blends = c->blending != 0,
		.operation = { (uint8_t)c->rgb_operation, (uint8_t)c->alpha_operation },
		.source = { (uint8_t)c->source_rgb, (uint8_t)c->source_alpha },
		.destination = { (uint8_t)c->destination_rgb, (uint8_t)c->destination_alpha } };
	/* MTLColorWriteMask has red as its highest bit */
	for (unsigned i = 0; i < 4; i++) {
		out->color_mask |= (uint8_t)((c->write_mask >> (3 - i) & 1u) << i);
	}
	return true;
}

/* -- depth and stencil -- */

static bool
pvr_stencil_side(const struct NmbStencil *s, struct mm_stencil_side *out)
{
	*out = (struct mm_stencil_side){ .compare = (uint8_t)s->compare, .fails = (uint8_t)s->failure, .depth_fails = (uint8_t)s->depth_failure,
		.passes = (uint8_t)s->pass, .read_mask = (uint8_t)s->read_mask, .write_mask = (uint8_t)s->write_mask };
	return s->compare <= MTL_COMPARE_ALWAYS && s->failure <= 7 && s->depth_failure <= 7 && s->pass <= 7;
}

/* anything but "always, and keep it" */
static bool
pvr_stencil_acts(const struct mm_stencil_side *s)
{
	return s->compare != MTL_COMPARE_ALWAYS || s->fails != 0 || s->depth_fails != 0 || s->passes != 0;
}

bool
mm_depth_stencil_pack(const struct NmbDepthStencilDescriptor *desc, struct mm_depth_stencil *out)
{
	bool sides;

	memset(out, 0, sizeof(*out));
	sides = pvr_stencil_side(&desc->front, &out->front);
	sides = pvr_stencil_side(&desc->back, &out->back) && sides;
	if (!sides || desc->compare > MTL_COMPARE_ALWAYS || desc->write > 1) {
		return false;
	}
	out->compare = (uint8_t)desc->compare;
	out->writes = desc->write != 0;
	out->stencil = pvr_stencil_acts(&out->front) || pvr_stencil_acts(&out->back);
	return true;
}
