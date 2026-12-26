/* SPDX-License-Identifier: MIT-0 */
/* The pixels of a picture: what a tile starts with. */
#include "pvr_core_parts.h"

#include "hakios.pvr_user.h"
#include "pvr_sim.h"

#include <string.h>

/* sample: which one they are of, if there is an instance for each; all of a pixel's get the same, else */
static void
pvr_core_start_quads(struct pvr_core_picture *p, const struct pvr_core_shader *shader, const struct pvr_core_shared *shared,
    uint32_t tile, uint32_t from, uint32_t sample)
{
	static const uint32_t none[1][3];
	struct pvr_sim *sims = pvr_core_sims(p->job.core, PVR_CORE_TASK);
	const struct pvr_core_job job = { p->job.core, p->pass->fragment_scratch };
	uint32_t pixel[PVR_CORE_TASK][PVR_CORE_PIXEL_WORDS];
	const uint32_t left = tile % p->tiles_x * PVR_CORE_TILE, top = tile / p->tiles_x * PVR_CORE_TILE;

	for (uint32_t i = 0; i < PVR_CORE_TASK; i++) {
		const uint32_t quad = (from + i) / 4;
		const uint32_t x = left + quad % (PVR_CORE_TILE / 2) * 2 + (i & 1), y = top + quad / (PVR_CORE_TILE / 2) * 2 + (i >> 1 & 1);

		pvr_core_instance(&job, &sims[i], shader, shared, 0, i);
		pvr_sim_give(&sims[i].special[PVR_SPECIAL_X], pvr_core_bits((float)x + 0.5f));
		pvr_sim_give(&sims[i].special[PVR_SPECIAL_Y], pvr_core_bits((float)y + 0.5f));
		pvr_sim_give(&sims[i].special[PVR_SPECIAL_LAYER], 0);
		pvr_sim_give(&sims[i].special[PVR_SPECIAL_SAMPLES], x >= p->width || y >= p->height ? 0 :
		    shader->each_sample ? 1u << sample : (1u << p->samples) - 1);
		if (shader->each_sample) {
			pvr_sim_give(&sims[i].special[PVR_SPECIAL_SAMPLE], sample | 0x5a0u);
		}
		for (unsigned k = 0; k < PVR_CORE_PIXEL_WORDS; k++) {
			pixel[i][k] = PVR_CORE_UNWRITTEN;
		}
		sims[i].coefficient = none;
		sims[i].coefficients = 0;
		sims[i].pixel = pixel[i];
		sims[i].pixel_words = p->pixel_words;
	}
	pvr_core_run(sims, PVR_CORE_TASK, shader);
	for (uint32_t i = 0; i < PVR_CORE_TASK; i++) {
		const uint32_t quad = (from + i) / 4;
		const uint32_t x = left + quad % (PVR_CORE_TILE / 2) * 2 + (i & 1), y = top + quad / (PVR_CORE_TILE / 2) * 2 + (i >> 1 & 1);

		if (x < p->width && y < p->height && (sims[i].told || !sims[i].colored)) {
			pvr_core_stop("a tile's start that gives it no colours", shader->pixel);
		}
		for (uint32_t s = 0; s < p->samples && x < p->width && y < p->height; s++) {
			for (uint32_t k = 0; k < p->pixel_words && (!shader->each_sample || s == sample); k++) {
				if ((shader->pixel >> k & 1) != 0) {
					p->pixel[pvr_core_storage(p, x, y, s) * p->pixel_words + k] = pixel[i][k];
				}
			}
		}
	}
}

void
pvr_core_tiles_start(struct pvr_core_picture *p, const struct pvr_user_background *b)
{
	const size_t words = pvr_core_storage(p, 0, p->height, 0) * p->pixel_words;
	static struct pvr_core_shared shared;
	struct pvr_core_shader shader;

	memset(p->drawn, 0, (size_t)p->tiles_x * p->tiles_y * sizeof(p->drawn[0]));
	for (size_t i = 0; i < words; i++) {
		p->pixel[i] = PVR_CORE_UNWRITTEN;
	}
	if (b->launch == 0) {
		return;
	}
	shader = pvr_core_launch(p->job.core, b->launch);
	pvr_core_loads(&shared, b->shared_registers, b->shared_code, b->shared_data, b->shared_data_words);
	for (uint32_t tile = 0; tile < p->tiles_x * p->tiles_y; tile++) {
		for (uint32_t from = 0; from < PVR_CORE_TILE * PVR_CORE_TILE; from += PVR_CORE_TASK) {
			for (uint32_t sample = 0; sample < (shader.each_sample ? p->samples : 1); sample++) {
				pvr_core_start_quads(p, &shader, &shared, tile, from, sample);
			}
		}
	}
}

