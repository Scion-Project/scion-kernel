/* SPDX-License-Identifier: MIT-0 */
/* Depth and stencil: what is there before anything is drawn, whether a fragment is seen, and into memory at the end. */
#include "pvr_core_parts.h"

#include "hakios.pvr_pass.h"
#include "hakios.pvr_user.h"
#include "pvr_fake.h"
#include "pvr_layout.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum pvr_core_compare {
	PVR_CORE_NEVER, PVR_CORE_LESS, PVR_CORE_EQUAL, PVR_CORE_LESS_EQUAL, PVR_CORE_GREATER, PVR_CORE_NOT_EQUAL,
	PVR_CORE_GREATER_EQUAL, PVR_CORE_ALWAYS
};
enum pvr_core_stencil_op {
	PVR_CORE_KEEP, PVR_CORE_ZERO, PVR_CORE_REPLACE, PVR_CORE_UP_TO, PVR_CORE_DOWN_TO, PVR_CORE_INVERT, PVR_CORE_UP, PVR_CORE_DOWN
};

/* one of the two images, every pixel of the picture: into memory, or from there */
static void
pvr_core_plane_copy(struct pvr_core_picture *p, uint64_t gpu, enum pvr_pixel pixel, uint8_t *cpu, uint32_t apart, bool store)
{
	const struct pvr_user_pass *pass = p->pass;
	const struct pvr_size size = { pass->depth_width != 0 ? pass->depth_width : pass->width,
		pass->depth_height != 0 ? pass->depth_height : pass->height, 1 };
	struct pvr_layout layout;

	if (size.width < p->width || size.height < p->height || !pvr_layout_make(&layout, pixel, size, false, 1)) {
		pvr_core_stop("a depth or stencil image that cannot be", gpu);
	}
	for (uint32_t y = 0; y < p->height; y++) {
		for (uint32_t x = 0; x < p->width; x++) {
			const uint32_t tile = y / PVR_CORE_TILE * p->tiles_x + x / PVR_CORE_TILE;
			const uint64_t texel = gpu + pvr_layout_texel(&layout, 0, x, y, 0);
			uint8_t *in_core = cpu + (size_t)(y * p->width + x) * apart, *at;

			if (store && !p->drawn[tile] && (pass->flags & PVR_USER_EVERYWHERE) == 0) {
				continue;
			}
			if ((at = pvr_fake_at(p->job.core->fake, texel, layout.bytes)) == NULL) {
				pvr_core_stop("a depth or stencil image where there is no memory", texel);
			}
			memcpy(store ? at : in_core, store ? in_core : at, layout.bytes);
		}
	}
}

static enum pvr_pixel
pvr_core_depth_pixel(const struct pvr_user_pass *pass)
{
	switch (pass->depth_kind) {
	case PVR_DEPTH_32F: return PVR_PIXEL_DEPTH32_FLOAT;
	case PVR_DEPTH_16: return PVR_PIXEL_DEPTH16_UNORM;
	default: pvr_core_stop("not here: depth and stencil in one image", pass->depth_kind);
	}
}

void
pvr_core_depth_begin(struct pvr_core_picture *p)
{
	const struct pvr_user_pass *pass = p->pass;
	const size_t n = (size_t)p->width * p->height;

	p->depth = calloc(n, sizeof(p->depth[0]));
	p->stencil = malloc(n);
	if (p->depth == NULL || p->stencil == NULL) {
		pvr_core_stop("no memory for a picture's depth", n);
	}
	for (size_t i = 0; i < n; i++) {
		p->depth[i] = pass->depth_clear;
	}
	memset(p->stencil, (int)pass->stencil_clear, n);
	if ((pass->flags & PVR_USER_DEPTH_LOADS) != 0) {
		pvr_core_plane_copy(p, pass->depth, pvr_core_depth_pixel(pass), (uint8_t *)p->depth, sizeof(p->depth[0]), false);
	}
	if ((pass->flags & PVR_USER_STENCIL_LOADS) != 0) {
		pvr_core_plane_copy(p, pass->stencil, PVR_PIXEL_STENCIL8, p->stencil, 1, false);
	}
}

void
pvr_core_depth_end(struct pvr_core_picture *p)
{
	const struct pvr_user_pass *pass = p->pass;

	if ((pass->flags & PVR_USER_DEPTH_STORES) != 0) {
		pvr_core_plane_copy(p, pass->depth, pvr_core_depth_pixel(pass), (uint8_t *)p->depth, sizeof(p->depth[0]), true);
	}
	if ((pass->flags & PVR_USER_STENCIL_STORES) != 0) {
		pvr_core_plane_copy(p, pass->stencil, PVR_PIXEL_STENCIL8, p->stencil, 1, true);
	}
	free(p->depth);
	free(p->stencil);
}

static bool
pvr_core_compare(uint32_t how, double a, double b)
{
	switch ((enum pvr_core_compare)how) {
	case PVR_CORE_NEVER: return false;
	case PVR_CORE_LESS: return a < b;
	case PVR_CORE_EQUAL: return a == b;
	case PVR_CORE_LESS_EQUAL: return a <= b;
	case PVR_CORE_GREATER: return a > b;
	case PVR_CORE_NOT_EQUAL: return a != b;
	case PVR_CORE_GREATER_EQUAL: return a >= b;
	case PVR_CORE_ALWAYS: return true;
	}
	pvr_core_stop("a comparison that is not known", how);
}

static uint8_t
pvr_core_stencil_after(uint32_t op, uint8_t was, uint32_t reference)
{
	switch ((enum pvr_core_stencil_op)op) {
	case PVR_CORE_KEEP: return was;
	case PVR_CORE_ZERO: return 0;
	case PVR_CORE_REPLACE: return (uint8_t)reference;
	case PVR_CORE_UP_TO: return was == 255 ? 255 : (uint8_t)(was + 1);
	case PVR_CORE_DOWN_TO: return was == 0 ? 0 : (uint8_t)(was - 1);
	case PVR_CORE_INVERT: return (uint8_t)~was;
	case PVR_CORE_UP: return (uint8_t)(was + 1);
	case PVR_CORE_DOWN: return (uint8_t)(was - 1);
	}
	pvr_core_stop("a stencil's operation that is not known", op);
}

/* as the image has it */
static uint32_t
pvr_core_depth_bits(const struct pvr_user_pass *pass, float depth)
{
	return pass->depth_kind == PVR_DEPTH_16 ? (uint32_t)(depth * 65535.0f + 0.5f) : pvr_core_bits(depth);
}

static double
pvr_core_depth_value(const struct pvr_user_pass *pass, uint32_t bits)
{
	return pass->depth_kind == PVR_DEPTH_16 ? bits : pvr_core_float(bits);
}

bool
pvr_core_seen(struct pvr_core_picture *p, const struct pvr_core_state *state, bool back, uint32_t at, float depth, bool acts)
{
	const struct pvr_core_side *side = &state->side[back];
	const struct pvr_core_stencil *s = &side->stencil;
	const uint32_t bits = pvr_core_depth_bits(p->pass, depth);
	const bool stencil = !state->stencil || pvr_core_compare(s->compare, s->reference & s->read, p->stencil[at] & s->read);
	const bool seen = stencil && pvr_core_compare(side->depth, pvr_core_depth_value(p->pass, bits), pvr_core_depth_value(p->pass, p->depth[at]));

	if (acts && state->stencil) {
		const uint8_t was = p->stencil[at];
		const uint8_t is = pvr_core_stencil_after(!stencil ? s->fail : !seen ? s->depth_fail : s->pass, was, s->reference);

		p->stencil[at] = (uint8_t)((was & ~s->write) | (is & s->write));
	}
	if (acts && seen && side->keeps_depth) {
		p->depth[at] = bits;
	}
	return seen;
}

double
pvr_core_depth_step(const struct pvr_core_picture *p, double most)
{
	int exponent;

	if (p->pass->depth_kind == PVR_DEPTH_16) {
		return 1.0 / 65535.0;
	}
	(void)frexp(most, &exponent);
	return ldexp(1, exponent - 24);
}
