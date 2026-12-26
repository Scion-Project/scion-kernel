/* SPDX-License-Identifier: MIT-0 */
/* The end of a tile: how its pixels get into memory, as hakios.pvr_target.h describes it. */
#include "pvr_core_parts.h"

#include "hakios.pvr_target.h"
#include "hakios.pvr_user.h"
#include "pvr_fake.h"
#include "pvr_layout.h"
#include "pvr_sim_samples.h"

#include <string.h>

#define PVR_CORE_LOCAL          0x800004000000019cull   /* a number into one of the end shader's three locals */
#define PVR_CORE_LOCAL_BITS     (1ull << 46 | 1ull << 48)
#define PVR_CORE_WAITS          0x8000021cu     /* until the store before has taken them */
#define PVR_CORE_MORE           0x000010aau     /* stores; another one follows */
#define PVR_CORE_LAST_ONE       0x000050aau
#define PVR_CORE_END            0x8000031cu
#define PVR_CORE_NOTHING        (1u << 14)      /* second local: no image */

static bool
pvr_core_local(const uint32_t **w, uint32_t local[3])
{
	static const uint8_t place[32] = {
		16, 14, 13, 15, 17, 18, 28, 39, 41, 44, 43, 40, 38, 37, 36, 35, 30, 29, 26, 19, 21, 24, 23, 22, 20, 27, 25, 32,
		34, 33, 49, 51
	};
	const uint64_t op = (uint64_t)(*w)[1] << 32 | (*w)[0];
	uint64_t bits = 0;
	uint32_t number = 0;

	for (unsigned i = 0; i < 32; i++) {
		bits |= 1ull << place[i];
		number |= (uint32_t)(op >> place[i] & 1) << i;
	}
	if ((op & ~bits & ~PVR_CORE_LOCAL_BITS) != PVR_CORE_LOCAL) {
		return false;
	}
	local[(op >> 46 & 1) | (op >> 48 & 1) << 1] = number;
	*w += 2;
	return true;
}

static struct pvr_core_store
pvr_core_store(const struct pvr_core_picture *p, const struct pvr_user_stores *stores, const uint32_t local[3])
{
	const uint32_t index = local[2] >> 2;
	const uint32_t *image = stores->image[index % PVR_USER_IMAGES];
	struct pvr_core_store s = { .va = (uint64_t)(local[1] & 0x3fff) << 32 | local[0], .pack = local[1] >> 15 & 0x7f,
		.normalised = (local[1] >> 22 & 1) != 0, .word = local[1] >> 23 & 0x3f, .halves = (local[2] & 2) == 0,
		.averages = (local[1] >> 29 & 1) != 0 };

	if (index >= stores->images || (local[1] >> 30) != 0 || (s.averages && p->samples == 1)) {
		pvr_core_stop("a store to an image the job does not have, or an average of one", index);
	}
	s.srgb = image[0] >> 5 & 3;
	for (unsigned i = 0; i < 4; i++) {
		s.swizzle[i] = image[0] >> (10 + 3 * i) & 7;
	}
	s.rows = (image[0] >> 22 & 1) == 0;
	s.x = image[0] >> 24 & 0x1f;
	s.y = image[0] >> 29 | (image[1] & 3) << 3;
	s.stride = image[5] + 1;
	if (image[2] + 1 != p->height || image[3] + 1 != p->width || (image[0] & 0x3a0u & ~0x60u) != 0x100u) {
		pvr_core_stop("an image of another size than the picture", image[0]);
	}
	return s;
}

static enum pvr_pixel
pvr_core_pixel_of(uint32_t bytes)
{
	return bytes == 1 ? PVR_PIXEL_R8_UNORM : bytes == 2 ? PVR_PIXEL_RG8_UNORM : bytes == 4 ? PVR_PIXEL_RGBA8_UNORM :
	    bytes == 8 ? PVR_PIXEL_RGBA16_FLOAT : PVR_PIXEL_RGBA32_FLOAT;
}

/* where a pixel of an image is, or one of its samples */
static uint64_t
pvr_core_store_place(const struct pvr_core_picture *p, const struct pvr_core_store *s, const struct pvr_layout *layout, uint32_t bytes, uint32_t x,
    uint32_t y, uint32_t sample)
{
	if (s->rows) {
		return s->va + (uint64_t)(y * s->stride + x) * bytes;
	}
	return s->va + (s->averages || p->samples == 1 ? pvr_layout_texel(layout, 0, x, y, 0) :
	    pvr_sim_sample_index(p->width, p->pass->samples_log2, x, y, sample) * bytes);
}

static void
pvr_core_store_all(struct pvr_core_picture *p, const struct pvr_core_store *s, bool all)
{
	const uint32_t samples = s->averages ? 1 : p->samples;
	struct pvr_layout layout = { 0 };
	uint8_t packed[16] = { 0 };
	const uint32_t bytes = pvr_core_pack(packed, s, (const uint32_t[PVR_CORE_PIXEL_WORDS]){ 0 });

	if (s->word + (s->halves || bytes > 4 ? (bytes + 3) / 4 : 1) > p->pixel_words + 1 || (s->va & (s->rows ? PVR_ROWS_ALIGN - 1 : 3)) != 0) {
		pvr_core_stop("a store of words a pixel does not have, or to no such address", s->va);
	}
	if (s->rows ? samples != 1 : !pvr_layout_make(&layout, pvr_core_pixel_of(bytes), (struct pvr_size){ 1u << s->x, 1u << s->y, 1 }, false, 1)) {
		pvr_core_stop("a store to an image that cannot be", s->va);
	}
	for (uint32_t i = 0; i < p->width * p->height * samples; i++) {
		const uint32_t x = i / samples % p->width, y = i / samples / p->width;
		const uint64_t to = pvr_core_store_place(p, s, &layout, bytes, x, y, i % samples);
		const uint32_t *pixel = &p->pixel[pvr_core_storage(p, x, y, i % samples) * p->pixel_words + s->word];
		uint32_t average[PVR_CORE_PIXEL_WORDS];
		uint8_t *at;

		if (!all && !p->drawn[y / PVR_CORE_TILE * p->tiles_x + x / PVR_CORE_TILE]) {
			continue;
		}
		if (s->averages) {
			pvr_core_average(average, s, pixel, p->pixel_words, p->samples);
		}
		pvr_core_pack(packed, s, s->averages ? average : pixel);
		if ((at = pvr_fake_at(p->job.core->fake, to, bytes)) == NULL) {
			pvr_core_stop("a store where there is no memory", to);
		}
		memcpy(at, packed, bytes);
	}
}

void
pvr_core_tiles_store(struct pvr_core_picture *p, const struct pvr_user_stores *stores, bool all)
{
	const uint32_t *w = pvr_core_launch(p->job.core, stores->program).words;
	uint32_t local[3] = { 0 };
	bool more = true, several = w[0] == 0x0000025cu && w[1] == 0x83800000u;

	w += several ? 2 : 0;
	for (uint32_t i = 0; more; i++) {
		while (pvr_core_local(&w, local)) {
		}
		if ((*w == PVR_CORE_WAITS) != (i != 0)) {
			pvr_core_stop("a store that does not wait for the one before it", *w);
		}
		w += i != 0;
		if ((w[0] != PVR_CORE_MORE && w[0] != PVR_CORE_LAST_ONE) || w[1] != 0x21000030u || w[2] != 0x8000000eu) {
			pvr_core_stop("a tile's end that is not known", w[0]);
		}
		more = w[0] == PVR_CORE_MORE;
		w += 3;
		if (local[1] != PVR_CORE_NOTHING) {
			const struct pvr_core_store store = pvr_core_store(p, stores, local);

			pvr_core_store_all(p, &store, all);
		}
	}
	w += several && w[0] == 0x0000025cu && w[1] == 0x93800000u ? 2 : 0;
	if (*w != PVR_CORE_END) {
		pvr_core_stop("a tile's end without an end", *w);
	}
}
