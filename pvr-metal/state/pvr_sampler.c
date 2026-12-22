/* SPDX-License-Identifier: MIT-0 */
#include "pvr_sampler.h"

#include <string.h>

#include "pvr_state_bits.h"

/* where in the words: the bit, counted from the first word's lowest, and how many */
#define PVR_SAMPLER_BIAS        0, 13
#define PVR_SAMPLER_LEAST       13, 12
#define PVR_SAMPLER_MOST        25, 12
#define PVR_SAMPLER_ANISOTROPY  37, 3           /* a power of two */
#define PVR_SAMPLER_MAG         40, 1
#define PVR_SAMPLER_MIN         42, 1
#define PVR_SAMPLER_MIP         44, 1
#define PVR_SAMPLER_X           45, 3
#define PVR_SAMPLER_Y           48, 3
#define PVR_SAMPLER_Z           51, 3
#define PVR_SAMPLER_TEXELS      56, 1
#define PVR_SAMPLER_COMPARE     57, 3
#define PVR_SAMPLER_BORDER      64, 32

/* levels are counted in parts of 256, up to the last of 16 levels */
#define PVR_LEVEL_PARTS         256.0f
#define PVR_LEVEL_LAST          0xfff
#define PVR_BIAS_ZERO           0xfff

const struct pvr_sampler pvr_sampler_fetch = {
	.address = { PVR_ADDRESS_BORDER, PVR_ADDRESS_BORDER, PVR_ADDRESS_BORDER },
	.anisotropy = 1,
	.most_level = 16.0f,
	.texels = true,
};

/* anything too large, and no number too, is the nearest there is */
static int32_t
pvr_sampler_level(float level, int32_t least)
{
	if (!(level > (float)least / PVR_LEVEL_PARTS)) {
		return least;
	}
	return level < (float)PVR_LEVEL_LAST / PVR_LEVEL_PARTS ? (int32_t)(level * PVR_LEVEL_PARTS) : PVR_LEVEL_LAST;
}

static bool
pvr_sampler_fits(const struct pvr_sampler *s)
{
	for (unsigned axis = 0; axis < 3; axis++) {
		if ((unsigned)s->address[axis] > PVR_ADDRESS_BORDER) {
			return false;
		}
	}
	return (unsigned)s->compare <= PVR_SAMPLER_ALWAYS && (unsigned)s->border <= PVR_BORDER_WHITE && s->anisotropy != 0 &&
	    s->anisotropy <= 16 && (s->anisotropy & (s->anisotropy - 1u)) == 0;
}

bool
pvr_sampler_state(const struct pvr_sampler *s, uint32_t word[PVR_SAMPLER_WORDS])
{
	if (!pvr_sampler_fits(s)) {
		return false;
	}
	memset(word, 0, PVR_SAMPLER_WORDS * sizeof(word[0]));
	pvr_state_put(word, PVR_SAMPLER_BIAS, (uint32_t)(PVR_BIAS_ZERO + pvr_sampler_level(s->bias, -PVR_BIAS_ZERO)));
	pvr_state_put(word, PVR_SAMPLER_LEAST, (uint32_t)pvr_sampler_level(s->least_level, 0));
	pvr_state_put(word, PVR_SAMPLER_MOST, (uint32_t)pvr_sampler_level(s->most_level, 0));
	pvr_state_put(word, PVR_SAMPLER_ANISOTROPY, (uint32_t)__builtin_ctz(s->anisotropy));
	pvr_state_put(word, PVR_SAMPLER_MAG, s->mag_linear);
	pvr_state_put(word, PVR_SAMPLER_MIN, s->min_linear);
	pvr_state_put(word, PVR_SAMPLER_MIP, s->mip_linear);
	pvr_state_put(word, PVR_SAMPLER_X, s->address[0]);
	pvr_state_put(word, PVR_SAMPLER_Y, s->address[1]);
	pvr_state_put(word, PVR_SAMPLER_Z, s->address[2]);
	pvr_state_put(word, PVR_SAMPLER_TEXELS, s->texels);
	pvr_state_put(word, PVR_SAMPLER_COMPARE, s->compare);
	pvr_state_put(word, PVR_SAMPLER_BORDER, s->border);
	return true;
}
