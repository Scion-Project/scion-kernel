/* SPDX-License-Identifier: MIT-0 */
/* Shaders in the GPU's memory, and the instances that run them. */
#include "pvr_core_parts.h"

#include "hakios.pvr_heap.h"
#include "hakios.pvr_scratch.h"
#include "pvr_fake.h"
#include "pvr_sim.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PVR_CORE_MEETS          (1u << 30)      /* with a shader's address */
#define PVR_CORE_ADDRESS        0x3fffffffu     /* ... in words */
/* where the instances run: any would do, but a program that forgets to ask reads what is another's */
#define PVR_CORE_CLUSTER        1u
#define PVR_CORE_GROUP          5u

_Noreturn void
pvr_core_stop(const char *why, uint64_t with)
{
	fprintf(stderr, "pvr-core: %s (0x%" PRIx64 ")\n", why, with);
	exit(1);
}

struct pvr_core_shader
pvr_core_shader(struct pvr_core *core, uint32_t low, uint32_t high)
{
	const uint64_t gpu = PVR_HEAP_USC_BASE + ((uint64_t)(low & PVR_CORE_ADDRESS) << 2);
	const uint64_t room = pvr_fake_room(core->fake, gpu);
	const struct pvr_core_shader shader = { .words = pvr_fake_at(core->fake, gpu, 4), .count = (unsigned)(room / 4),
		.temps = (high >> 1 & 0x7fffu) * 2u, .meets = (low & PVR_CORE_MEETS) != 0, .each_sample = (high & 1) != 0, .pixel = high >> 16 };

	if (room < 4) {
		pvr_core_stop("a shader where there is no memory", gpu);
	}
	return shader;
}

static bool
pvr_core_read(void *owner, uint64_t address, void *out, unsigned bytes)
{
	const void *at = pvr_fake_at(owner, address, bytes);

	if (at != NULL) {
		memcpy(out, at, bytes);
	} else {
		fprintf(stderr, "pvr-core: nothing to read at 0x%" PRIx64 "\n", address);
	}
	return at != NULL;
}

static bool
pvr_core_write(void *owner, uint64_t address, const void *in, unsigned bytes)
{
	void *at = pvr_fake_at(owner, address, bytes);

	if (at != NULL) {
		memcpy(at, in, bytes);
	} else {
		fprintf(stderr, "pvr-core: nothing to write to at 0x%" PRIx64 "\n", address);
	}
	return at != NULL;
}

struct pvr_sim *
pvr_core_sims(struct pvr_core *core, unsigned n)
{
	n = n < PVR_CORE_TASK ? PVR_CORE_TASK : n;
	if (n > core->n_sims) {
		free(core->sims);
		core->sims = calloc(n, sizeof(core->sims[0]));
		core->n_sims = n;
		if (core->sims == NULL) {
			pvr_core_stop("no memory for instances", n);
		}
	}
	return core->sims;
}

void
pvr_core_instance(const struct pvr_core_job *job, struct pvr_sim *sim, const struct pvr_core_shader *shader,
    const struct pvr_core_shared *shared, unsigned task, unsigned i)
{
	sim->memory = (struct pvr_sim_memory){ job->core->fake, pvr_core_read, pvr_core_write };
	sim->open = job->core->may ? &job->core->open : NULL;
	sim->temps = shader->temps;
	pvr_sim_reset(sim);
	for (uint32_t r = 0; r < shared->n; r++) {
		if (shared->there[r]) {
			pvr_sim_give(&sim->shared[r], shared->word[r]);
		}
	}
	pvr_sim_give(&sim->special[PVR_SPECIAL_CLUSTER], PVR_CORE_CLUSTER);
	pvr_sim_give(&sim->special[PVR_SPECIAL_GROUP], PVR_CORE_GROUP);
	pvr_sim_give(&sim->special[PVR_SPECIAL_INSTANCE], i);
	if (job->scratch != 0) {
		if ((task + 1u) * PVR_CORE_TASK * job->scratch > PVR71_SCRATCH_CLUSTER) {
			pvr_core_stop("not here: more tasks at once than a cluster has scratch for", job->scratch);
		}
		pvr_sim_give(&sim->special[PVR_SPECIAL_SCRATCH_SLOT], task);
		pvr_sim_give(&sim->special[PVR_SPECIAL_SCRATCH_BYTES], job->scratch);
	}
}

void
pvr_core_run(struct pvr_sim *sims, unsigned n, const struct pvr_core_shader *shader)
{
	if (!pvr_sim_run_task(sims, n, shader->words, shader->count)) {
		pvr_core_stop(sims[0].wrong, sims[0].at);
	}
	if (sims[0].held) {
		pvr_core_stop("a shader that waits for a group it does not have", sims[0].at);
	}
}
