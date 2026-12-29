/* SPDX-License-Identifier: MIT-0 */
/*
 * Images looked at by a simulated instance: read, filtered, compared, gathered, and where a texel is for a store.
 *
 * Filtering is done in full precision, where a core has weights of a few bits. More samples than one for a slanted
 * surface are not taken. A filter that reaches over the edge of a cube goes on on the side behind it.
 */
#include "pvr_sim_image.h"
#include "pvr_sampler.h"

#include <math.h>

#define PVR_SIM_SIDES   6u

struct pvr_sim_look {
	struct pvr_sim *sim;
	const uint32_t *f;
	struct pvr_sim_image image;
	uint32_t sampler[PVR_SAMPLER_WORDS];
	bool fetch, as_float, compares;
	unsigned axes;
	float at[3];                    /* the coordinates; a cube's have become those in a side */
	int32_t whole[3];               /* ... of a read */
	uint32_t layer, sample;
	float compared, level;          /* counted from the first the shader sees */
	float slope[3][2];
	int32_t offset[3];
};

static uint32_t
pvr_sim_sampler(const struct pvr_sim_look *l, unsigned bit, unsigned width)
{
	uint64_t pair = l->sampler[bit / 32u] | (uint64_t)(bit / 32u + 1u < PVR_SAMPLER_WORDS ? l->sampler[bit / 32u + 1u] : 0) << 32;

	return (uint32_t)(pair >> bit % 32u) & ((1u << width) - 1u);
}

static bool
pvr_sim_sampler_get(struct pvr_sim_look *l)
{
	uint32_t handle;

	if (!pvr_sim_get(l->sim, l->f[PVR_SAMPLER_BANK], l->f[PVR_SAMPLER], &handle)) {
		return false;
	}
	l->sim->handle[1] = handle;
	return l->sim->memory.read(l->sim->memory.owner, PVR_SIM_STATES + ((uint64_t)handle << 4), l->sampler, sizeof(l->sampler)) ||
	    pvr_sim_stop(l->sim, "a sampler that is not there");
}

/* the side of a cube a direction goes to. The sides are +x, -x, +y, -y, +z, -z */
static uint32_t
pvr_sim_cube_side(const float at[3])
{
	float x = fabsf(at[0]), y = fabsf(at[1]), z = fabsf(at[2]);
	unsigned axis = z >= x && z >= y ? 2 : y >= x ? 1 : 0;

	return 2u * axis + (at[axis] < 0.0f);
}

/* where a direction meets the plane of a side: 0 to 1 is the side itself */
static void
pvr_sim_cube_place(uint32_t side, const float at[3], float place[3])
{
	float far = side % 2u != 0 ? -at[side / 2u] : at[side / 2u], s, t;

	switch (side) {
	case 0: s = -at[2]; t = -at[1]; break;
	case 1: s = at[2]; t = -at[1]; break;
	case 2: s = at[0]; t = at[2]; break;
	case 3: s = at[0]; t = -at[2]; break;
	case 4: s = at[0]; t = -at[1]; break;
	default: s = -at[0]; t = -at[1]; break;
	}
	place[0] = (s / far + 1.0f) / 2.0f;
	place[1] = (t / far + 1.0f) / 2.0f;
	place[2] = 0.0f;
}

/* the way back: the direction of a place on a side's plane */
static void
pvr_sim_cube_direction(uint32_t side, const float place[2], float at[3])
{
	float s = 2.0f * place[0] - 1.0f, t = 2.0f * place[1] - 1.0f;

	at[side / 2u] = side % 2u != 0 ? -1.0f : 1.0f;
	switch (side) {
	case 0: at[2] = -s; at[1] = -t; break;
	case 1: at[2] = s; at[1] = -t; break;
	case 2: at[0] = s; at[2] = t; break;
	case 3: at[0] = s; at[2] = -t; break;
	case 4: at[0] = s; at[1] = -t; break;
	default: at[0] = -s; at[1] = -t; break;
	}
}

/* the row of registers, in the order pvr_make_texture() says */
static bool
pvr_sim_source(struct pvr_sim_look *l)
{
	const uint32_t *f = l->f;
	uint32_t at = f[PVR_SRC], word;

#define NEXT() if (!pvr_sim_get(l->sim, f[PVR_SRC_BANK], at++, &word)) { return false; }
	for (unsigned i = 0; i < l->axes; i++) {
		NEXT();
		l->at[i] = pvr_sim_as_float(word);
		l->whole[i] = (int32_t)word;
	}
	if (f[PVR_SAMPLE_NUMBER] != 0) {
		NEXT();
		l->sample = word;
	}
	if (f[PVR_LAYER] != 0) {
		NEXT();
		/* the nearest one there is. A texel by its number has no such luck */
		l->layer = l->fetch ? word : (uint32_t)fminf(fmaxf(rintf(pvr_sim_as_float(word)), 0.0f), (float)(l->image.layers - 1u));
	}
	if (l->compares) {
		NEXT();
		l->compared = pvr_sim_as_float(word);
	}
	if (f[PVR_LOD_EACH] != 0) {
		NEXT();
		l->level = l->fetch ? (float)(int32_t)word : pvr_sim_as_float(word);
	}
	for (unsigned i = 0; f[PVR_LOD_HOW] == PVR_LOD_GRADIENTS && i < 2 * l->axes; i++) {
		NEXT();
		l->slope[i / 2][i % 2] = pvr_sim_as_float(word);
	}
	if (f[PVR_OFFSETS] != 0) {
		NEXT();
		for (unsigned i = 0; i < 3; i++) {
			l->offset[i] = (int32_t)(word << (32u - PVR_OFFSET_BITS * (i + 1u))) >> (32u - PVR_OFFSET_BITS);
		}
	}
#undef NEXT
	return true;
}

/* the slopes on the side of a cube a direction goes to: those next to it are taken to the plane of that side */
static void
pvr_sim_cube_slopes(struct pvr_sim_look *l)
{
	uint32_t side = pvr_sim_cube_side(l->at);
	float here[3];

	pvr_sim_cube_place(side, l->at, here);
	for (unsigned way = 0; way < 2; way++) {
		float next[3], there[3];

		for (unsigned i = 0; i < 3; i++) {
			next[i] = l->at[i] + l->slope[i][way];
		}
		pvr_sim_cube_place(side, next, there);
		/* the last is the depth, which has no part in it */
		for (unsigned i = 0; i < 3; i++) {
			l->slope[i][way] = there[i] - here[i];
		}
	}
}

/* the level its slopes ask for, or the one for the whole task */
static bool
pvr_sim_level(struct pvr_sim_look *l)
{
	const struct pvr_size size = pvr_sim_image_size(&l->image, 0);
	const float side[3] = { (float)size.width, (float)size.height, (float)size.depth };
	const uint32_t *f = l->f;
	bool of_quad = f[PVR_LOD_HOW] == PVR_LOD_OWN || f[PVR_LOD_HOW] == PVR_LOD_BIAS;
	float bias = f[PVR_LOD_HOW] == PVR_LOD_BIAS ? l->level : 0.0f;
	uint32_t word;

	if (of_quad && (f[PVR_LOD_BANK] != PVR_BANK_NONE || l->fetch || (f[PVR_LOD_EACH] != 0) != (f[PVR_LOD_HOW] == PVR_LOD_BIAS))) {
		return pvr_sim_stop(l->sim, "a level by its neighbours, and another one");
	}
	if (of_quad) {
		memcpy(l->slope, l->sim->slope, sizeof(l->slope));
		if (l->image.type == PVR_IMAGE_CUBE) {
			pvr_sim_cube_slopes(l);
		}
	}
	if (f[PVR_LOD_HOW] == PVR_LOD_GRADIENTS || of_quad) {
		float most = 0.0f;

		if (l->image.type == PVR_IMAGE_CUBE && !of_quad) {
			return pvr_sim_stop(l->sim, "a cube with slopes, which nothing here works out");
		}
		for (unsigned way = 0; way < 2; way++) {
			float square = 0.0f;

			for (unsigned i = 0; i < l->axes; i++) {
				square += l->slope[i][way] * side[i] * l->slope[i][way] * side[i];
			}
			most = fmaxf(most, square);
		}
		l->level = log2f(most) / 2.0f + bias;
		return true;
	}
	if (f[PVR_LOD_HOW] != PVR_LOD_GIVEN || (f[PVR_LOD_EACH] != 0) == (f[PVR_LOD_BANK] != PVR_BANK_NONE)) {
		return pvr_sim_stop(l->sim, "a level nobody gives");
	}
	if (f[PVR_LOD_EACH] == 0) {
		if (!pvr_sim_get(l->sim, f[PVR_LOD_BANK], f[PVR_LOD], &word)) {
			return false;
		}
		l->level = l->fetch ? (float)(int32_t)word : pvr_sim_as_float(word);
	}
	return true;
}

/* a coordinate made one of the image's, or below 0 for the border */
static int32_t
pvr_sim_wrap(uint32_t how, int32_t at, int32_t side)
{
	int32_t around = (at % (2 * side) + 2 * side) % (2 * side);

	switch (how) {
	case PVR_ADDRESS_REPEAT: return (at % side + side) % side;
	case PVR_ADDRESS_MIRROR: return around < side ? around : 2 * side - 1 - around;
	case PVR_ADDRESS_CLAMP: return at < 0 ? 0 : at < side ? at : side - 1;
	case PVR_ADDRESS_MIRROR_CLAMP: at = at < 0 ? -1 - at : at; return at < side ? at : side - 1;
	default: return at < 0 || at >= side ? -1 : at;
	}
}

static bool
pvr_sim_compared(const struct pvr_sim_look *l, float texel)
{
	switch (pvr_sim_sampler(l, 57, 3)) {
	case PVR_SAMPLER_NEVER: return false;
	case PVR_SAMPLER_LESS: return l->compared < texel;
	case PVR_SAMPLER_EQUAL: return l->compared == texel;
	case PVR_SAMPLER_LESS_EQUAL: return l->compared <= texel;
	case PVR_SAMPLER_GREATER: return l->compared > texel;
	case PVR_SAMPLER_NOT_EQUAL: return l->compared != texel;
	case PVR_SAMPLER_GREATER_EQUAL: return l->compared >= texel;
	default: return true;
	}
}

/* one texel, or what is around the image */
static bool
pvr_sim_flat_texel(struct pvr_sim_look *l, uint32_t level, const int32_t at[3], uint32_t to[4])
{
	const struct pvr_size size = pvr_sim_image_size(&l->image, level);
	const int32_t side[3] = { (int32_t)size.width, (int32_t)size.height, (int32_t)size.depth };
	uint32_t place[3] = { 0 }, border = l->sampler[2];
	bool outside = l->layer >= l->image.layers;

	for (unsigned i = 0; i < 3 && !outside; i++) {
		int32_t on = i < l->axes ? pvr_sim_wrap(pvr_sim_sampler(l, 45u + 3u * i, 3), at[i], side[i]) : 0;

		outside = on < 0;
		place[i] = (uint32_t)on;
	}
	if (outside) {
		uint32_t one = l->as_float ? pvr_sim_as_bits(1.0f) : 1u;
		uint32_t around[4] = { border == PVR_BORDER_WHITE ? one : 0, 0, 0, border != PVR_BORDER_CLEAR ? one : 0 };

		around[1] = around[2] = around[0];
		pvr_sim_image_order(&l->image, l->as_float, around, to);
	} else if (!pvr_sim_image_read(l->sim, &l->image, pvr_sim_image_texel(&l->image, level, place[0], place[1], place[2], l->layer),
	    l->as_float, to)) {
		return false;
	}
	if (l->compares) {
		to[0] = pvr_sim_as_bits(pvr_sim_compared(l, pvr_sim_as_float(to[0])) ? 1.0f : 0.0f);
	}
	return true;
}

/* a texel of a cube: beyond an edge is the side behind it, beyond a corner what the three around it have on average */
static bool
pvr_sim_cube_texel(struct pvr_sim_look *l, uint32_t level, const int32_t at[3], uint32_t to[4])
{
	const int32_t many = (int32_t)pvr_sim_image_size(&l->image, level).width;
	const bool beyond[2] = { at[0] < 0 || at[0] >= many, at[1] < 0 || at[1] >= many };
	const uint32_t layer = l->layer;
	float sum[4] = { 0 };
	bool good = true;

	if (beyond[0] && beyond[1]) {
		const int32_t in[2] = { at[0] < 0 ? 0 : many - 1, at[1] < 0 ? 0 : many - 1 };
		const int32_t around[3][3] = { { in[0], in[1], 0 }, { at[0], in[1], 0 }, { in[0], at[1], 0 } };

		if (!l->as_float) {
			return pvr_sim_stop(l->sim, "whole numbers of a cube's corner mixed");
		}
		for (unsigned i = 0; i < 3 && good; i++) {
			good = pvr_sim_cube_texel(l, level, around[i], to);
			for (unsigned k = 0; k < 4; k++) {
				sum[k] += pvr_sim_as_float(to[k]) / 3.0f;
			}
		}
		for (unsigned k = 0; k < 4; k++) {
			to[k] = pvr_sim_as_bits(sum[k]);
		}
	} else if (beyond[0] || beyond[1]) {
		const float middle[2] = { ((float)at[0] + 0.5f) / (float)many, ((float)at[1] + 0.5f) / (float)many };
		float way[3], place[3];
		int32_t there[3] = { 0 };
		uint32_t side;

		pvr_sim_cube_direction(layer % PVR_SIM_SIDES, middle, way);
		side = pvr_sim_cube_side(way);
		pvr_sim_cube_place(side, way, place);
		for (unsigned i = 0; i < 2; i++) {
			there[i] = (int32_t)fminf(fmaxf(floorf(place[i] * (float)many), 0.0f), (float)(many - 1));
		}
		l->layer = layer - layer % PVR_SIM_SIDES + side;
		good = pvr_sim_flat_texel(l, level, there, to);
		l->layer = layer;
	} else {
		good = pvr_sim_flat_texel(l, level, at, to);
	}
	return good;
}

static bool
pvr_sim_one_texel(struct pvr_sim_look *l, uint32_t level, const int32_t at[3], uint32_t to[4])
{
	return l->image.type == PVR_IMAGE_CUBE ? pvr_sim_cube_texel(l, level, at, to) : pvr_sim_flat_texel(l, level, at, to);
}

#define PVR_SIM_FAR     1e9f    /* texels: whoever divides by 0 looks there */

/* where the two texels a filter mixes along an axis start, and how much of the second */
static int32_t
pvr_sim_between(const struct pvr_sim_look *l, unsigned axis, uint32_t side, bool linear, float *part)
{
	float at = l->at[axis] * (pvr_sim_sampler(l, 56, 1) != 0 ? 1.0f : (float)side) - (linear ? 0.5f : 0.0f);

	at = isnan(at) ? 0.0f : fminf(fmaxf(at, -PVR_SIM_FAR), PVR_SIM_FAR);
	*part = linear ? at - floorf(at) : 0.0f;
	return (int32_t)floorf(at) + l->offset[axis];
}

static bool
pvr_sim_filtered(struct pvr_sim_look *l, uint32_t level, bool linear, float weight, float to[4])
{
	const struct pvr_size size = pvr_sim_image_size(&l->image, level);
	const uint32_t side[3] = { size.width, size.height, size.depth };
	int32_t start[3] = { 0 };
	float part[3] = { 0 };

	for (unsigned i = 0; i < l->axes; i++) {
		start[i] = pvr_sim_between(l, i, side[i], linear, &part[i]);
	}
	for (unsigned corner = 0; corner < 8; corner++) {
		int32_t at[3] = { 0 };
		uint32_t texel[4];
		float much = weight;

		for (unsigned i = 0; i < 3; i++) {
			at[i] = start[i] + (int32_t)(corner >> i & 1u);
			much *= (corner >> i & 1u) != 0 ? part[i] : 1.0f - part[i];
		}
		if (much == 0.0f) {
			continue;
		}
		if (!pvr_sim_one_texel(l, level, at, texel)) {
			return false;
		}
		for (unsigned i = 0; i < 4; i++) {
			to[i] += much * pvr_sim_as_float(texel[i]);
		}
	}
	return true;
}

/* a sample by its number: what is beside the image nobody has looked at. A pixel that is not there may ask, and gets nothing: tiles at the
 * edge of a picture have such pixels */
static bool
pvr_sim_one_sample(struct pvr_sim_look *l, uint32_t to[4])
{
	const uint32_t x = (uint32_t)l->whole[0], y = (uint32_t)l->whole[1];

	if (l->sim->special[PVR_SPECIAL_SAMPLES].there && l->sim->special[PVR_SPECIAL_SAMPLES].value == 0) {
		memset(to, 0, 4 * sizeof(to[0]));
		return true;
	}
	if (x >= l->image.size.width || y >= l->image.size.height || l->sample >> l->image.samples_log2 != 0) {
		return pvr_sim_stop(l->sim, "a sample that the image does not have");
	}
	return pvr_sim_image_read(l->sim, &l->image, pvr_sim_image_sample(&l->image, x, y, l->sample), l->as_float, to);
}

/* a texel by its number, or the nearest one of numbers that are no floats */
static bool
pvr_sim_single(struct pvr_sim_look *l, uint32_t level, uint32_t to[4])
{
	const struct pvr_size size = pvr_sim_image_size(&l->image, level);
	const uint32_t side[3] = { size.width, size.height, size.depth };
	int32_t at[3] = { 0 };
	float part;

	if (l->image.samples_log2 != 0) {
		return pvr_sim_one_sample(l, to);
	}
	for (unsigned i = 0; i < l->axes; i++) {
		at[i] = l->fetch ? l->whole[i] + l->offset[i] : pvr_sim_between(l, i, side[i], false, &part);
	}
	return pvr_sim_one_texel(l, level, at, to);
}

static bool
pvr_sim_sample(struct pvr_sim_look *l, uint32_t to[4])
{
	float last = (float)(l->image.levels - 1u), least = (float)pvr_sim_sampler(l, 13, 12) / 256.0f, most = (float)pvr_sim_sampler(l, 25, 12) / 256.0f;
	float level = l->level + ((float)pvr_sim_sampler(l, 0, 13) - 4095.0f) / 256.0f, out[4] = { 0 }, part;
	bool linear;

	level = fminf(fmaxf(level, least), most);
	linear = pvr_sim_sampler(l, level > 0.0f ? 42 : 40, 1) != 0;
	level = fminf(fmaxf(level, 0.0f), last);
	if (pvr_sim_sampler(l, 44, 1) == 0) {
		level = fminf(floorf(level + 0.5f), last);
	}
	if (!l->as_float) {
		return pvr_sim_single(l, (uint32_t)level, to);
	}
	part = level - floorf(level);
	if (!pvr_sim_filtered(l, (uint32_t)level, linear, 1.0f - part, out) ||
	    (part != 0.0f && !pvr_sim_filtered(l, (uint32_t)level + 1u, linear, part, out))) {
		return false;
	}
	for (unsigned i = 0; i < 4; i++) {
		to[i] = pvr_sim_as_bits(out[i]);
	}
	return true;
}

/* one component of the four texels a linear filter would mix */
static bool
pvr_sim_gather(struct pvr_sim_look *l, uint32_t to[4])
{
	const struct pvr_size size = pvr_sim_image_size(&l->image, 0);
	int32_t start[2];
	float part;

	if (l->axes != 2 && l->image.type != PVR_IMAGE_CUBE) {
		return pvr_sim_stop(l->sim, "a gathering of something that is not flat");
	}
	start[0] = pvr_sim_between(l, 0, size.width, true, &part);
	start[1] = pvr_sim_between(l, 1, size.height, true, &part);
	for (unsigned i = 0; i < 4; i++) {
		const int32_t at[3] = { start[0] + (int32_t)(i & 1u), start[1] + (int32_t)(i >> 1), 0 };
		uint32_t texel[4];

		if (!pvr_sim_one_texel(l, 0, at, texel)) {
			return false;
		}
		to[i] = texel[l->compares ? 0 : l->f[PVR_PARTS]];
	}
	return true;
}

/* what the instruction says of the image has to be so */
static bool
pvr_sim_look_fits(const struct pvr_sim_look *l)
{
	static const uint8_t axes[] = { [PVR_IMAGE_1D] = 1, [PVR_IMAGE_2D] = 2, [PVR_IMAGE_3D] = 3, [PVR_IMAGE_CUBE] = 3, [PVR_IMAGE_LINEAR] = 2 };

	if (axes[l->image.type] != l->axes || (l->fetch && l->image.type == PVR_IMAGE_CUBE)) {
		return pvr_sim_stop(l->sim, "an image that is not what the instruction takes it for");
	}
	if ((l->sim->coefficient != NULL) != (l->f[PVR_OF_FRAGMENT] != 0)) {
		return pvr_sim_stop(l->sim, "a fragment that looks at an image like something else, or the other way round");
	}
	if ((l->image.samples_log2 != 0) != (l->f[PVR_SAMPLE_NUMBER] != 0) ||
	    (l->image.samples_log2 != 0 && (!l->fetch || l->f[PVR_LAYER] != 0 || l->f[PVR_LOD_EACH] != 0 || l->f[PVR_OFFSETS] != 0))) {
		return pvr_sim_stop(l->sim, "an image of several samples looked at like others, or the other way round");
	}
	if (l->fetch && (pvr_sim_sampler(l, 56, 1) == 0 || pvr_sim_sampler(l, 40, 5) != 0)) {
		return pvr_sim_stop(l->sim, "a read with a sampler that is not for that");
	}
	/* what was stored gets to where textures look by two fences, and only for those that ask for it */
	if (l->image.address == l->sim->written && (l->sim->fences < 2 || l->f[PVR_COHERENT] == 0) &&
	    !pvr_sim_open(l->sim, "an image looked at that may not have what was stored to it")) {
		return false;
	}
	return !l->compares || l->as_float || pvr_sim_stop(l->sim, "whole numbers compared");
}

bool
pvr_sim_texture(struct pvr_sim *sim, const struct pvr_instruction *in)
{
	const uint32_t *f = in->field;
	struct pvr_sim_look look = { .sim = sim, .f = f, .fetch = f[PVR_FETCH] != 0, .as_float = f[PVR_AS_FLOAT] != 0,
		.compares = f[PVR_COMPARES] != 0, .axes = f[PVR_AXES] + 1u }, *l = &look;
	uint32_t to[4] = { 0 }, parts = f[PVR_OP] == PVR_TEXTURE_GATHER ? 4 : f[PVR_PARTS] + 1u;
	float place[3];
	bool good;

	if (f[PVR_AXES] > 2 || (f[PVR_OP] != PVR_TEXTURE_SAMPLE && f[PVR_OP] != PVR_TEXTURE_GATHER)) {
		return pvr_sim_stop(sim, "a texture instruction that is not known");
	}
	if (!pvr_sim_image_get(sim, f[PVR_IMAGE_BANK], f[PVR_IMAGE], &l->image) || !pvr_sim_sampler_get(l) || !pvr_sim_source(l) ||
	    !pvr_sim_level(l) || !pvr_sim_look_fits(l)) {
		return false;
	}
	if (l->image.type == PVR_IMAGE_CUBE) {
		/* an array of cubes counts those, one cube its sides */
		if (f[PVR_LAYER] != 0) {
			l->image.layers *= PVR_SIM_SIDES;
		} else if (l->image.layers != PVR_SIM_SIDES) {
			return pvr_sim_stop(sim, "a cube without its layer or its sides");
		}
		l->layer = PVR_SIM_SIDES * l->layer + pvr_sim_cube_side(l->at);
		pvr_sim_cube_place(l->layer % PVR_SIM_SIDES, l->at, place);
		memcpy(l->at, place, sizeof(place));
		l->axes = 2;
	}
	if (f[PVR_OP] == PVR_TEXTURE_GATHER) {
		good = pvr_sim_gather(l, to);
	} else if (l->fetch) {
		good = (l->level >= 0.0f && l->level < (float)l->image.levels) || pvr_sim_open(sim, "a level the image does not have");
		good = good && pvr_sim_single(l, (uint32_t)fminf(fmaxf(l->level, 0.0f), (float)(l->image.levels - 1u)), to);
	} else {
		good = pvr_sim_sample(l, to);
	}
	for (uint32_t i = 0; i < parts && good; i++) {
		good = pvr_sim_put(sim, f[PVR_DST_BANK], f[PVR_DST] + i, to[i], PVR_SIM_TEXTURE);
	}
	return good;
}

bool
pvr_sim_texel(struct pvr_sim *sim, const struct pvr_instruction *in)
{
	const uint32_t *f = in->field;
	struct pvr_sim_image image;
	uint32_t at[3] = { 0 }, layer = 0, from = f[PVR_SRC];
	uint64_t address = 0;
	struct pvr_size size;
	bool outside, high;

	if (!pvr_sim_image_get(sim, f[PVR_IMAGE_BANK], f[PVR_IMAGE], &image)) {
		return false;
	}
	high = image.type != PVR_IMAGE_1D;
	if (image.type == PVR_IMAGE_CUBE || image.samples_log2 != 0 || image.layout.block_width != 1 || f[PVR_HAS_X] == 0 || (f[PVR_HAS_Y] != 0) != high ||
	    (image.type == PVR_IMAGE_3D && f[PVR_HAS_Z] == 0)) {
		return pvr_sim_stop(sim, "a texel of an image that nothing can be stored to like that");
	}
	for (unsigned i = 0; i < 3; i++) {
		if (f[PVR_HAS_X + i] != 0 && !pvr_sim_get(sim, f[PVR_SRC_BANK], from++, &at[i])) {
			return false;
		}
	}
	/* the last is the depth or the layer */
	if (image.type != PVR_IMAGE_3D) {
		layer = at[2];
		at[2] = 0;
	}
	sim->placed = image.address;
	size = pvr_sim_image_size(&image, 0);
	outside = at[0] >= size.width || at[1] >= size.height || at[2] >= size.depth || layer >= image.layers;
	if (!outside) {
		address = pvr_sim_image_texel(&image, 0, at[0], at[1], at[2], layer);
	}
	address |= (uint64_t)image.code << (32u + PVR_TEXEL_FORMAT);
	return pvr_sim_set_predicate(sim, outside, false) &&
	    pvr_sim_put(sim, f[PVR_DST_BANK], f[PVR_DST], (uint32_t)address, PVR_SIM_TEXEL) &&
	    pvr_sim_put(sim, f[PVR_DST_BANK], f[PVR_DST] + 1u, (uint32_t)(address >> 32), PVR_SIM_TEXEL);
}
