/* SPDX-License-Identifier: MIT-0 */
/* A compute pass in several jobs: where one ends, and that they are one behind the other (pass/pvr_pass_parts.h). */
#include "driver_test_scene.h"

#include "mm_log.h"

/* a kernel that samples `texture` and writes 1024 bytes */
static void
parts_read(struct scene *s, struct mm_pass *pass, struct mm_image *texture, uint64_t out)
{
	const struct mm_dispatch d = { .kernel = s->samples, .groups = { 1, 1, 1 }, .group_size = { 8, 8, 1 }, .buffers = { { out, NULL, 1024 } },
		.textures = { texture }, .samplers = { s->sampler }, .texture_count = 1, .sampler_count = 1 };

	test_check(mm_pass_dispatch(pass, &d), "a kernel that reads an image", 0);
}

/* a kernel that writes `texture` */
static void
parts_write(struct scene *s, struct mm_pass *pass, struct mm_image *texture)
{
	static const uint32_t constant = 3;
	const struct mm_dispatch d = { .kernel = s->fills, .groups = { 1, 1, 1 }, .group_size = { 8, 8, 1 }, .buffers = { { 0, &constant, 4 } },
		.textures = { texture }, .texture_count = 1, .written = 1 };

	test_check(mm_pass_dispatch(pass, &d), "a kernel that writes an image", 0);
}

static void
parts_count(const struct seen_dispatch *seen, uint32_t n, void *with)
{
	(void)seen;
	*(uint32_t *)with = n + 1;
}

/* The pass ends and goes to the GPU. How many jobs that were; each has a list that ends and has `dispatches` in it, or fewer,
 * and starts behind the one before */
static unsigned
parts_submit(struct scene *s, struct mm_pass *pass, unsigned dispatches)
{
	const uint64_t before = s->gpu.fake->jobs;
	struct mm_pass_stats stats;
	uint32_t all = 0;
	unsigned n;

	scene_submit(s, pass);
	n = (unsigned)(s->gpu.fake->jobs - before);
	for (unsigned i = 0; i < n; i++) {
		const struct pvr_user_job *job = &s->gpu.fake->job[(before + i) % PVR_FAKE_JOBS];
		uint32_t in = 0, fences;

		walk_grid(job->grid.list, &s->gpu.device->parts, parts_count, &in, &fences);
		test_check(in != 0, "a job with nothing in it", i);
		test_check(i == 0 || job->vertices.job[0] == job[-1].number, "a part that waits for the one before it", i);
		all += in;
	}
	mm_pass_get_stats(pass, &stats);
	test_check(all == dispatches && stats.jobs == n, "all dispatches in all jobs", all);
	return n;
}

static void
test_split(struct scene *s)
{
	const uint64_t out = s->bo[SCENE_OUT].gpu;
	struct mm_image *over = mm_image_new(s->gpu.device, MM_FMT_BGRA8_UNORM, 16, 16, out + 512, 64);
	struct mm_pass *pass = mm_compute_begin(s->gpu.device);

	CHECK(over != NULL);
	parts_write(s, pass, s->texture);
	parts_read(s, pass, s->texture, out);
	parts_read(s, pass, s->texture, out + 4096);
	test_check(parts_submit(s, pass, 3) == 2, "an image that is written and then read", 0);
	mm_pass_destroy_done(pass, true);

	/* the pass that has just gone comes back, and must not bring its parts */
	pass = mm_compute_begin(s->gpu.device);
	parts_read(s, pass, s->texture, out);
	parts_read(s, pass, s->target, out);
	parts_write(s, pass, s->texture);
	test_check(parts_submit(s, pass, 3) == 1, "an image that is read and then written, and a buffer written twice", 0);
	mm_pass_destroy_done(pass, true);

	pass = mm_compute_begin(s->gpu.device);
	parts_write(s, pass, s->texture);
	parts_write(s, pass, s->texture);
	parts_read(s, pass, s->texture, out);
	parts_read(s, pass, over, out + 4096);
	test_check(parts_submit(s, pass, 4) == 4, "each needs what the one before it wrote", 0);
	mm_pass_destroy_done(pass, true);

	/* a kernel cannot see that this buffer is an image's memory */
	pass = mm_compute_begin(s->gpu.device);
	parts_write(s, pass, over);
	parts_read(s, pass, s->texture, out);
	parts_read(s, pass, s->target, out + 1024 + 512);
	test_check(parts_submit(s, pass, 3) == 2, "a buffer over an image that was written, and one behind it", 0);
	mm_pass_destroy_done(pass, true);
	mm_image_destroy(over);
}

/* more than is written down: then every image could be one of them, and a buffer when one of them was an image */
static void
test_too_many(struct scene *s)
{
	const uint64_t out = s->bo[SCENE_OUT].gpu;
	const struct pvr_reach image = { 0x1000, 0x1000, true, false }, buffer = { 0x1000, 0x1000, false, false }, none = { 0, 0, true, false };
	struct mm_pass *pass = mm_compute_begin(s->gpu.device);
	struct pvr_wrote wrote = { 0 };

	for (unsigned i = 0; i < PVR_WROTE_MOST; i++) {
		parts_read(s, pass, s->texture, out + i * 1024);
	}
	parts_read(s, pass, s->texture, out);
	test_check(parts_submit(s, pass, PVR_WROTE_MOST + 1) == 1, "as many buffers as are written down", 0);
	mm_pass_destroy_done(pass, true);

	pvr_wrote_add(&wrote, &image);
	test_check(wrote.n == 0, "what is only read", wrote.n);
	for (unsigned i = 0; i <= PVR_WROTE_MOST; i++) {
		test_check(!pvr_wrote_stale(&wrote, &image), "far from all that was written", i);
		pvr_wrote_add(&wrote, &(struct pvr_reach){ 0x100000 + i * 0x1000, 0x1000, false, true });
	}
	test_check(pvr_wrote_stale(&wrote, &image) && !pvr_wrote_stale(&wrote, &buffer) && !pvr_wrote_stale(&wrote, &none), "too much to write down", wrote.n);
	pvr_wrote_add(&wrote, &(struct pvr_reach){ 0x800000, 0x1000, true, true });
	test_check(pvr_wrote_stale(&wrote, &buffer) && !pvr_wrote_stale(&wrote, &none), "an image too much to write down", wrote.n);
}

/* an early part that failed is a pass that failed, and one the kernel does not take stops those behind it */
static void
test_a_part_fails(struct scene *s)
{
	struct mm_pass *pass = mm_compute_begin(s->gpu.device);
	uint64_t job, none, number, jobs;

	parts_write(s, pass, s->texture);
	parts_read(s, pass, s->texture, s->bo[SCENE_OUT].gpu);
	s->gpu.fake->failed = PVR_USER_JOB(PVR_USER_COMPUTE, s->gpu.fake->last[PVR_USER_COMPUTE] + 1);
	test_check(parts_submit(s, pass, 2) == 2, "two parts", 0);
	test_check(s->gpu.fake->gpu.gpu.ops->wait(s->gpu.fake, s->line, ~0ull) == 0 && mm_pass_chain_faulted(pass, 1), "a first part that failed", 0);
	mm_pass_destroy_done(pass, false);
	s->gpu.fake->failed = 0;

	pass = mm_compute_begin(s->gpu.device);
	for (unsigned i = 0; i < 3; i++) {
		parts_write(s, pass, s->texture);
		parts_read(s, pass, s->texture, s->bo[SCENE_OUT].gpu);
	}
	CHECK(mm_pass_end(pass, &job, &none) && pass->parts.n == 3);
	pass->parts.job[0].size = 0;            /* what this GPU refuses */
	jobs = s->gpu.fake->jobs;
	test_check(!s->gpu.fake->gpu.gpu.ops->submit(s->gpu.fake, job, none, &number) && s->gpu.fake->jobs == jobs, "a first part that is not taken", 0);
	mm_pass_destroy_done(pass, true);
}

void
test_passes_in_parts(void)
{
	struct scene s;

	scene_begin(&s);
	s.gpu.fake->slow = true;
	test_split(&s);
	test_too_many(&s);
	test_a_part_fails(&s);
	scene_end(&s);
}
