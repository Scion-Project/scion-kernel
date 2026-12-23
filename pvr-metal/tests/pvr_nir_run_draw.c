/* SPDX-License-Identifier: MIT-0 */
/* Vertices and fragments on the simulated core: a task after the other, with what its front end would give them. */
#include "pvr_nir_run.h"

#include <stdlib.h>
#include <string.h>

static uint32_t
run_bits(float f)
{
	uint32_t bits;

	memcpy(&bits, &f, sizeof(bits));
	return bits;
}

/* the results of a task's instances */
static bool
run_vertices_task(struct run *run, struct pvr_sim *sims, unsigned n, uint32_t *results)
{
	unsigned words = run->program.vertex.words;

	if (!pvr_sim_run_task(sims, n, run->program.words, run->program.count)) {
		run->wrong = sims[0].wrong;
		return false;
	}
	for (unsigned i = 0; i < n; i++) {
		if (sims[i].results != words || !sims[i].last) {
			run->wrong = "a vertex gave more or less than it said";
			return false;
		}
		memcpy(results + i * words, sims[i].result, words * 4u);
	}
	return true;
}

bool
run_vertices(struct run *run, uint32_t first, uint32_t count, uint32_t first_instance, uint32_t instances, uint32_t *results)
{
	struct pvr_sim *sims = calloc(PVR_SIM_TASK, sizeof(sims[0]));
	uint32_t all = count * instances;
	bool good = true;

	run_begin(run);
	for (uint32_t done = 0; good && done < all; done += PVR_SIM_TASK) {
		unsigned n = all - done < PVR_SIM_TASK ? all - done : PVR_SIM_TASK;

		for (unsigned i = 0; i < n; i++) {
			run_instance(run, &sims[i], i);
			pvr_sim_give(&sims[i].input[0], first + (done + i) % count);
			pvr_sim_give(&sims[i].input[1], first_instance + (done + i) / count);
			if (run->program.vertex.bases) {
				pvr_sim_give(&sims[i].input[2], first);
				pvr_sim_give(&sims[i].input[3], first_instance);
			}
		}
		good = run_vertices_task(run, sims, n, results + done * run->program.vertex.words);
	}
	run_end(run);
	free(sims);
	return good;
}

/* the pixel of an instance: quads along a row, four instances each */
static uint32_t
run_pixel(const struct run_area *area, uint32_t i, uint32_t *x, uint32_t *y)
{
	uint32_t quad = i / 4u;

	*x = quad % (area->width / 2u) * 2u + (i & 1u);
	*y = quad / (area->width / 2u) * 2u + (i >> 1 & 1u);
	return *y * area->width + *x;
}

void
run_sample_place(uint32_t sample, float beside[2])
{
	beside[0] = sample == ~0u ? 0.3125f : (float)(sample * 5u % 8u) / 8.0f - 0.4375f;
	beside[1] = sample == ~0u ? -0.25f : (float)(sample * 3u % 8u) / 8.0f - 0.4375f;
}

/* where the storage of an instance is */
static uint32_t
run_storage(const struct run_area *area, uint32_t at, uint32_t sample)
{
	return area->samples != 0 ? at * area->samples + sample : at;
}

static void
run_fragment_start(struct run *run, const struct run_area *area, struct pvr_sim *sim, uint32_t i, uint32_t sample)
{
	static const uint32_t none[1][3];
	uint32_t x, y, at = run_pixel(area, i, &x, &y);

	run_instance(run, sim, i);
	pvr_sim_give(&sim->special[PVR_SPECIAL_X], run_bits((float)x + 0.5f));
	pvr_sim_give(&sim->special[PVR_SPECIAL_Y], run_bits((float)y + 0.5f));
	pvr_sim_give(&sim->special[PVR_SPECIAL_FRONT], area->back ? 0 : 0x100u);
	pvr_sim_give(&sim->special[PVR_SPECIAL_LAYER], area->layer);
	pvr_sim_give(&sim->special[PVR_SPECIAL_SAMPLES], area->covered == NULL || area->covered[at]);
	/* a fragment without inputs has a place for them, with nothing in it */
	sim->coefficient = area->coefficient != NULL ? area->coefficient : none;
	sim->coefficients = area->coefficient != NULL ? run->program.fragment.coefficients : 0;
	sim->pixel = area->pixel + run_storage(area, at, sample) * area->pixel_words;
	if (area->samples != 0) {
		/* more than its number is in the register */
		pvr_sim_give(&sim->special[PVR_SPECIAL_SAMPLE], sample | 0x5a0u);
		run_sample_place(sample, sim->beside[PVR_PLACE_SAMPLE]);
		run_sample_place(~0u, sim->beside[PVR_PLACE_CENTROID]);
	}
	sim->pixel_words = area->pixel_words;
}

static bool
run_fragment_end(struct run *run, const struct run_area *area, const struct pvr_sim *sim, uint32_t i, uint32_t sample)
{
	const struct pvr_fragment_program *program = &run->program.fragment;
	uint32_t x, y, at = run_pixel(area, i, &x, &y);

	if (sim->told != program->gives_result || sim->colored != (program->targets != 0) ||
	    (sim->told && sim->gave != (program->gives_depth * PVR_RESULT_DEPTH | program->gives_samples * PVR_RESULT_SAMPLES))) {
		run->wrong = "a fragment did not do what its program said";
		return false;
	}
	if (area->said != NULL) {
		area->said[run_storage(area, at, sample)] = (struct run_fragment){ !sim->told || sim->kept, sim->gave, sim->depth, sim->samples };
	}
	return true;
}

bool
run_fragments(struct run *run, const struct run_area *area)
{
	struct pvr_sim *sims = calloc(PVR_SIM_TASK, sizeof(sims[0]));
	uint32_t pixels = area->width * area->height, all = pixels * (area->samples != 0 ? area->samples : 1u);
	bool good = true;

	run_begin(run);
	/* a quad is of one sample's instances, as slopes want it */
	for (uint32_t done = 0; good && done < all;) {
		const uint32_t sample = done / pixels, first = done % pixels;
		unsigned n = pixels - first < PVR_SIM_TASK ? pixels - first : PVR_SIM_TASK;

		for (unsigned i = 0; i < n; i++) {
			run_fragment_start(run, area, &sims[i], first + i, sample);
		}
		good = pvr_sim_run_task(sims, n, run->program.words, run->program.count);
		run->wrong = good ? run->wrong : sims[0].wrong;
		for (unsigned i = 0; i < n && good; i++) {
			good = run_fragment_end(run, area, &sims[i], first + i, sample);
		}
		done += n;
	}
	run_end(run);
	free(sims);
	return good;
}
