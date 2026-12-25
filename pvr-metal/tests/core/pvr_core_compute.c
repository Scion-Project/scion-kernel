/* SPDX-License-Identifier: MIT-0 */
/* The groups of a dispatch, one after the other: the tasks of each go on together past the places where they meet. */
#include "pvr_core_parts.h"

#include "pvr_sim.h"

/* the small shader that writes down which group it is, before the group starts */
static void
pvr_core_setup(const struct pvr_core_job *job, const struct pvr_core_dispatch *d, const uint32_t id[3])
{
	struct pvr_sim *sim = pvr_core_sims(job->core, 1);

	pvr_core_instance(job, sim, &d->setup, &d->shared, 0, 0);
	for (unsigned i = 0; i < 3 && d->own; i++) {
		pvr_sim_give(&sim->input[i], id[i]);
	}
	pvr_core_run(sim, 1, &d->setup);
}

static void
pvr_core_group_start(const struct pvr_core_job *job, const struct pvr_core_dispatch *d, struct pvr_sim *sims, uint32_t n)
{
	for (uint32_t i = 0; i < n; i++) {
		const uint32_t x = i % d->size[0], y = i / d->size[0] % d->size[1], z = i / d->size[0] / d->size[1];

		pvr_core_instance(job, &sims[i], &d->shader, &d->shared, i / PVR_CORE_TASK, i % PVR_CORE_TASK);
		if (d->ids) {
			pvr_sim_give(&sims[i].input[0], x);
			pvr_sim_give(&sims[i].input[1], y | z << 16);
		}
	}
}

static void
pvr_core_group(const struct pvr_core_job *job, const struct pvr_core_dispatch *d, uint32_t n)
{
	struct pvr_sim *sims = pvr_core_sims(job->core, n);
	const uint32_t tasks = (n + PVR_CORE_TASK - 1) / PVR_CORE_TASK;
	uint32_t held = tasks;

	pvr_core_group_start(job, d, sims, n);
	for (bool first = true; held != 0; first = false) {
		held = 0;
		for (uint32_t t = 0; t < tasks; t++) {
			struct pvr_sim *task = &sims[t * PVR_CORE_TASK];
			const uint32_t with = t + 1 < tasks ? PVR_CORE_TASK : n - t * PVR_CORE_TASK;

			if (!(first ? pvr_sim_run_task : pvr_sim_go_on)(task, with, d->shader.words, d->shader.count)) {
				pvr_core_stop(task->wrong, task->at);
			}
			held += task->held;
		}
		if (held != 0 && held != tasks) {
			pvr_core_stop("a part of a group waits, the rest is at its end", held);
		}
		if (held != 0 && !d->shader.meets) {
			pvr_core_stop("a group waits for itself, and the program that starts it does not say so", held);
		}
	}
}

void
pvr_core_dispatch(struct pvr_core_job *job, const struct pvr_core_dispatch *d)
{
	const uint32_t n = d->size[0] * d->size[1] * d->size[2];
	uint32_t id[3];

	for (id[2] = 0; id[2] < d->groups[2] && n != 0; id[2]++) {
		for (id[1] = 0; id[1] < d->groups[1]; id[1]++) {
			for (id[0] = 0; id[0] < d->groups[0]; id[0]++) {
				pvr_core_setup(job, d, id);
				pvr_core_group(job, d, n);
				job->core->groups++;
			}
		}
	}
}
