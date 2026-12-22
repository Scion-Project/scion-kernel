/* SPDX-License-Identifier: MIT-0 */
/* How a target is blended: whether the core does it, and with which of its ways. */
#include "pvr_storage.h"

#include "util/format/u_format.h"
#include "util/u_math.h"

static bool
pvr_blend_function(enum pipe_blend_func func, enum pvr_blend_op *op)
{
	switch (func) {
	case PIPE_BLEND_ADD: *op = PVR_BLEND_ADD; return true;
	case PIPE_BLEND_SUBTRACT: *op = PVR_BLEND_SUBTRACT; return true;
	case PIPE_BLEND_REVERSE_SUBTRACT: *op = PVR_BLEND_FROM; return true;
	case PIPE_BLEND_MIN: *op = PVR_BLEND_LEAST; return true;
	case PIPE_BLEND_MAX: *op = PVR_BLEND_MOST; return true;
	default: return false;
	}
}

/* an image without alpha has 1 for it */
static enum pipe_blendfactor
pvr_blend_opaque(enum pipe_blendfactor factor, bool has_alpha)
{
	if (has_alpha) {
		return factor;
	}
	return factor == PIPE_BLENDFACTOR_SRC_ALPHA_SATURATE ? PIPE_BLENDFACTOR_ZERO : util_blend_dst_alpha_to_one(factor);
}

static bool
pvr_blend_color(enum pipe_blendfactor factor, bool has_alpha, enum pvr_blend *to)
{
	switch (pvr_blend_opaque(factor, has_alpha)) {
	case PIPE_BLENDFACTOR_ZERO: *to = PVR_BLEND_ZERO; return true;
	case PIPE_BLENDFACTOR_ONE: *to = PVR_BLEND_ONE; return true;
	case PIPE_BLENDFACTOR_SRC_COLOR: *to = PVR_BLEND_SRC; return true;
	case PIPE_BLENDFACTOR_INV_SRC_COLOR: *to = PVR_BLEND_NOT_SRC; return true;
	case PIPE_BLENDFACTOR_SRC_ALPHA: *to = PVR_BLEND_SRC_ALPHA; return true;
	case PIPE_BLENDFACTOR_INV_SRC_ALPHA: *to = PVR_BLEND_NOT_SRC_ALPHA; return true;
	case PIPE_BLENDFACTOR_SRC_ALPHA_SATURATE: *to = PVR_BLEND_SRC_ALPHA_SATURATED; return true;
	case PIPE_BLENDFACTOR_DST_COLOR: *to = PVR_BLEND_DST; return true;
	case PIPE_BLENDFACTOR_INV_DST_COLOR: *to = PVR_BLEND_NOT_DST; return true;
	case PIPE_BLENDFACTOR_DST_ALPHA: *to = PVR_BLEND_DST_ALPHA; return true;
	case PIPE_BLENDFACTOR_INV_DST_ALPHA: *to = PVR_BLEND_NOT_DST_ALPHA; return true;
	case PIPE_BLENDFACTOR_CONST_COLOR: *to = PVR_BLEND_CONST; return true;
	case PIPE_BLENDFACTOR_INV_CONST_COLOR: *to = PVR_BLEND_NOT_CONST; return true;
	case PIPE_BLENDFACTOR_CONST_ALPHA: *to = PVR_BLEND_CONST_ALPHA; return true;
	case PIPE_BLENDFACTOR_INV_CONST_ALPHA: *to = PVR_BLEND_NOT_CONST_ALPHA; return true;
	default: return false;          /* a second colour of the shader's */
	}
}

/* for alpha a colour's factor is that of its alpha */
static bool
pvr_blend_alpha(enum pipe_blendfactor factor, enum pvr_blend_alpha *to)
{
	switch (factor) {
	case PIPE_BLENDFACTOR_ZERO: *to = PVR_ALPHA_ZERO; return true;
	case PIPE_BLENDFACTOR_ONE:
	case PIPE_BLENDFACTOR_SRC_ALPHA_SATURATE: *to = PVR_ALPHA_ONE; return true;
	case PIPE_BLENDFACTOR_SRC_COLOR:
	case PIPE_BLENDFACTOR_SRC_ALPHA: *to = PVR_ALPHA_SRC_ALPHA; return true;
	case PIPE_BLENDFACTOR_INV_SRC_COLOR:
	case PIPE_BLENDFACTOR_INV_SRC_ALPHA: *to = PVR_ALPHA_NOT_SRC_ALPHA; return true;
	case PIPE_BLENDFACTOR_DST_COLOR:
	case PIPE_BLENDFACTOR_DST_ALPHA: *to = PVR_ALPHA_DST_ALPHA; return true;
	case PIPE_BLENDFACTOR_INV_DST_COLOR:
	case PIPE_BLENDFACTOR_INV_DST_ALPHA: *to = PVR_ALPHA_NOT_DST_ALPHA; return true;
	case PIPE_BLENDFACTOR_CONST_COLOR:
	case PIPE_BLENDFACTOR_CONST_ALPHA: *to = PVR_ALPHA_CONST_ALPHA; return true;
	case PIPE_BLENDFACTOR_INV_CONST_COLOR:
	case PIPE_BLENDFACTOR_INV_CONST_ALPHA: *to = PVR_ALPHA_NOT_CONST_ALPHA; return true;
	default: return false;
	}
}

static bool
pvr_blend_replaces(const nir_lower_blend_channel *c)
{
	return c->func == PIPE_BLEND_ADD && c->src_factor == PIPE_BLENDFACTOR_ONE && c->dst_factor == PIPE_BLENDFACTOR_ZERO;
}

/* the components an image has that are written, colours and alpha */
static unsigned
pvr_blend_mask(const nir_lower_blend_rt *rt, bool *all)
{
	unsigned have = (unsigned)util_format_has_alpha(rt->format) << 3;

	if (!util_format_is_alpha(rt->format)) {
		have |= (1u << MIN2(util_format_get_nr_components(rt->format), 3)) - 1u;
	}
	*all = (rt->colormask & have) == have;
	return rt->colormask & have;
}

/* whether anything of what is there stays */
static bool
pvr_blend_mixes(const nir_lower_blend_rt *rt)
{
	bool all, alpha = util_format_has_alpha(rt->format);

	pvr_blend_mask(rt, &all);
	if (!all || rt->advanced_blend) {
		return true;
	}
	/* whole numbers are never blended */
	return !util_format_is_pure_integer(rt->format) &&
	    (!pvr_blend_replaces(&rt->rgb) || (alpha && !pvr_blend_replaces(&rt->alpha)));
}

/* false: the core has no way to */
static bool
pvr_blend_core(const nir_lower_blend_rt *rt, struct pvr_blended *how)
{
	bool has_alpha = util_format_has_alpha(rt->format), all;
	unsigned mask = pvr_blend_mask(rt, &all), colors = mask & 7u;

	*how = (struct pvr_blended){ .srgb = util_format_is_srgb(rt->format) };
	/* an alpha below 0 is less than what is left to 1, and only the shader can say so */
	if (!has_alpha && util_format_is_float(rt->format) && (rt->rgb.src_factor == PIPE_BLENDFACTOR_SRC_ALPHA_SATURATE ||
	    rt->rgb.dst_factor == PIPE_BLENDFACTOR_SRC_ALPHA_SATURATE)) {
		return false;
	}
	/* colours left as they are, or alpha: nothing of the new one and all of the old */
	if (colors == 0) {
		how->color_dst = PVR_BLEND_ONE;
	} else if ((mask | 8u) != (((1u << MIN2(util_format_get_nr_components(rt->format), 3)) - 1u) | 8u) ||
	    !pvr_blend_function(rt->rgb.func, &how->color) || !pvr_blend_color(rt->rgb.src_factor, has_alpha, &how->color_src) ||
	    !pvr_blend_color(rt->rgb.dst_factor, has_alpha, &how->color_dst)) {
		return false;
	}
	if (colors != 0 && how->color >= PVR_BLEND_LEAST) {
		how->color_src = how->color_dst = PVR_BLEND_ONE;        /* these have no factors */
	}
	if (!has_alpha) {
		return true;
	}
	if ((mask & 8u) == 0) {
		how->alpha_dst = PVR_ALPHA_ONE;
		return true;
	}
	if (!pvr_blend_function(rt->alpha.func, &how->alpha)) {
		return false;
	}
	if (how->alpha >= PVR_BLEND_LEAST) {
		how->alpha_src = how->alpha_dst = PVR_ALPHA_ONE;
		return true;
	}
	return pvr_blend_alpha(rt->alpha.src_factor, &how->alpha_src) && pvr_blend_alpha(rt->alpha.dst_factor, &how->alpha_dst);
}

/* -- a target that has only alpha: a red one to the core and to nir_lower_blend -- */

static enum pipe_blendfactor
pvr_blend_red(enum pipe_blendfactor factor)
{
	switch (factor) {
	case PIPE_BLENDFACTOR_DST_ALPHA: return PIPE_BLENDFACTOR_DST_COLOR;
	case PIPE_BLENDFACTOR_INV_DST_ALPHA: return PIPE_BLENDFACTOR_INV_DST_COLOR;
	case PIPE_BLENDFACTOR_CONST_COLOR: return PIPE_BLENDFACTOR_CONST_ALPHA;
	case PIPE_BLENDFACTOR_INV_CONST_COLOR: return PIPE_BLENDFACTOR_INV_CONST_ALPHA;
	case PIPE_BLENDFACTOR_SRC1_COLOR: return PIPE_BLENDFACTOR_SRC1_ALPHA;
	case PIPE_BLENDFACTOR_INV_SRC1_COLOR: return PIPE_BLENDFACTOR_INV_SRC1_ALPHA;
	case PIPE_BLENDFACTOR_SRC_ALPHA_SATURATE: return PIPE_BLENDFACTOR_ONE;
	default: return factor;
	}
}

static bool
pvr_blend_alpha_is_red(nir_lower_blend_rt *rt)
{
	if (rt->format != PIPE_FORMAT_A8_UNORM && rt->format != PIPE_FORMAT_A16_FLOAT) {
		return false;
	}
	rt->format = rt->format == PIPE_FORMAT_A8_UNORM ? PIPE_FORMAT_R8_UNORM : PIPE_FORMAT_R16_FLOAT;
	rt->rgb = (nir_lower_blend_channel){ rt->alpha.func, pvr_blend_red(rt->alpha.src_factor), pvr_blend_red(rt->alpha.dst_factor) };
	rt->colormask = rt->colormask >> 3 & 1u;
	return true;
}

bool
pvr_storage_target(const struct pvr_target *target, struct pvr_storage *s)
{
	bool all;

	*s = (struct pvr_storage){ .blend = target->blend, .at = target->at };
	if (target->blend.format == PIPE_FORMAT_NONE) {
		s->how = PVR_STORES_NOTHING;
		return true;
	}
	s->alpha = pvr_blend_alpha_is_red(&s->blend);
	if (!pvr_storage_find(s->blend.format, s)) {
		return false;
	}
	if (pvr_blend_mask(&s->blend, &all) == 0) {
		s->how = PVR_STORES_NOTHING;
	} else if (!pvr_blend_mixes(&s->blend)) {
		s->how = PVR_STORES_OVER;
	} else if (s->blends && !s->blend.advanced_blend && pvr_blend_core(&s->blend, &s->core)) {
		s->how = PVR_STORES_BLENDED;
	} else {
		s->how = PVR_STORES_MIXED;
	}
	return true;
}
