/* SPDX-License-Identifier: MIT-0 */
/* Dispatches, what a job waits for, and what passes leave behind for the next ones. */
#include "driver_test_scene.h"

#include "mm_log.h"

#include <time.h>

/* -- dispatches -- */

static struct mm_dispatch
order_dispatch(struct scene *s, const uint32_t *constant)
{
	return (struct mm_dispatch){ .kernel = s->groups, .groups = { 3, 2, 1 }, .group_size = { 16, 1, 1 }, .threadgroup_length = 2048,
		.buffers = { { s->bo[SCENE_OUT].gpu, NULL, 4096 }, { 0, constant, 4 }, { s->bo[SCENE_OUT].gpu + 8192, NULL, 8 } } };
}

struct order_seen {
	struct seen_dispatch seen[4];
	uint32_t n;
};

static void
order_look(const struct seen_dispatch *seen, uint32_t n, void *with)
{
	struct order_seen *o = with;

	CHECK(n < 4);
	o->seen[n] = *seen;
	o->n = n + 1;
}

static const struct mm_range *
order_use(const struct mm_pass *pass, uint64_t gpu)
{
	const struct mm_range *ranges;
	bool all;
	const unsigned n = mm_pass_uses(pass, &ranges, &all);

	for (unsigned i = 0; i < n; i++) {
		if (gpu >= ranges[i].gpu && gpu < ranges[i].gpu + ranges[i].size) {
			return &ranges[i];
		}
	}
	return NULL;
}

/* the parts of one grid wait for what was before the grid, and not for each other */
static void
test_pieces_together(struct scene *s)
{
	struct mm_pass *pass = mm_compute_begin(s->gpu.device);
	const uint32_t constant = 77;
	struct mm_dispatch d = order_dispatch(s, &constant);
	struct mm_grid_piece piece = { .all_groups = { 4, 2, 1 }, .all_threads = { 50, 2, 1 } };
	struct order_seen o = { 0 };
	uint32_t fences;

	d.piece = &piece;
	test_check(mm_dispatch_takes_pieces() && mm_pass_dispatch(pass, &d), "a grid's first part", 0);
	piece.follows = true;
	piece.first_group[0] = 3;
	test_check(mm_pass_dispatch(pass, &d), "a grid's second part", 0);
	piece.follows = false;
	test_check(mm_pass_dispatch(pass, &d), "the next grid", 0);
	scene_submit(s, pass);
	walk_grid(scene_job(s)->grid.list, &s->gpu.device->parts, order_look, &o, &fences);
	test_check(o.n == 3 && o.seen[0].fences == 0 && o.seen[1].fences == 0 && o.seen[2].fences > 0, "parts side by side", o.n);
	mm_pass_destroy_done(pass, true);
}

static void
test_dispatches(struct scene *s)
{
	struct mm_pass *pass = mm_compute_begin(s->gpu.device);
	const struct pvr_program *program = &s->groups->compiled.program;
	const uint32_t constant = 77;
	struct mm_dispatch d = order_dispatch(s, &constant);
	struct order_seen o = { 0 };
	const struct mm_range *range;
	uint32_t fences;

	test_check(mm_pass_dispatch(pass, &d) && mm_pass_dispatch(pass, &d), "dispatches", 0);
	d.threadgroup_length = 1 << 20;
	test_check(!mm_pass_dispatch(pass, &d) && strstr(mm_last_error(), "threadgroup memory") != NULL, "too much of a group's own", 0);
	scene_submit(s, pass);
	test_check(scene_job(s)->queue == PVR_USER_COMPUTE, "a compute job", 0);
	walk_grid(scene_job(s)->grid.list, &s->gpu.device->parts, order_look, &o, &fences);
	test_check(o.n == 2 && o.seen[0].fences == 0 && o.seen[1].fences > 0, "one behind the other", o.seen[1].fences);
	for (unsigned i = 0; i < o.n; i++) {
		const struct registers *r = &o.seen[i].shared;
		const uint32_t each = r->word[scene_register(program, PVR_SHARED_GROUP_BYTES, 0)];

		test_check(o.seen[i].groups[0] == 3 && o.seen[i].groups[1] == 2 && o.seen[i].size[0] == 16, "a grid", i);
		test_check(scene_address(r, scene_register(program, PVR_SHARED_BUFFER, 0)) == s->bo[SCENE_OUT].gpu &&
		    scene_address(r, scene_register(program, PVR_SHARED_BUFFER, 2)) == s->bo[SCENE_OUT].gpu + 8192, "a kernel's buffers", i);
		test_check(*memory_at(scene_address(r, scene_register(program, PVR_SHARED_CONSTANTS, 1)), 1) == 77, "a kernel's constant", i);
		test_check(each >= program->group_bytes + 2048 && each % 16 == 0, "a group's own memory", each);
		test_check(pvr_fake_at(s->gpu.fake, scene_address(r, scene_register(program, PVR_SHARED_GROUP_MEMORY, 0)), (uint64_t)each * PVR_CDM_GROUPS) != NULL,
		    "... for all groups that run at once", each);
	}
	range = order_use(pass, s->bo[SCENE_OUT].gpu);
	test_check(range != NULL && range->written && range->size == 4096, "a buffer a kernel writes", 0);
	mm_pass_destroy_done(pass, true);
	test_pieces_together(s);
	pass = mm_compute_begin(s->gpu.device);
	test_check(scene_submit(s, pass) == 0, "a compute pass without dispatches", 0);
	mm_pass_destroy_done(pass, true);
}

/* -- waits -- */

/* a pass that draws once; what it is drawn to, what it samples, and where its vertices are */
static uint64_t
order_picture(struct scene *s, struct mm_image *target, struct mm_image *texture, uint64_t vertices)
{
	struct mm_pass_desc desc = scene_pass(s);
	struct mm_draw d = scene_draw(s);
	struct mm_pass *pass;
	uint64_t number;

	desc.colors[0].image = target;
	desc.colors[0].store = target == s->tiles ? MM_STORE_DONT_CARE : MM_STORE_STORE;
	d.vertex_buffers[0] = vertices;
	d.textures[0] = texture;
	pass = mm_pass_begin(s->gpu.device, &desc);
	if (pass == NULL || !mm_pass_draw(pass, &d)) {
		test_check(false, "a picture", (long)vertices);
		mm_pass_destroy(pass);
		return 0;
	}
	number = scene_submit(s, pass);
	mm_pass_destroy_done(pass, true);
	return number;
}

/* a kernel that samples a texture and writes a buffer */
static uint64_t
order_compute(struct scene *s, struct mm_image *texture, uint64_t out)
{
	struct mm_dispatch d = { .kernel = s->samples, .groups = { 1, 1, 1 }, .group_size = { 8, 8, 1 }, .buffers = { { out, NULL, 1024 } }, .textures = { texture },
		.samplers = { s->sampler }, .texture_count = 1, .sampler_count = 1 };
	struct mm_pass *pass = mm_compute_begin(s->gpu.device);
	uint64_t number;

	CHECK(mm_pass_dispatch(pass, &d));
	number = scene_submit(s, pass);
	mm_pass_destroy_done(pass, true);
	return number;
}

/* a kernel that writes a texture */
static uint64_t
order_fill(struct scene *s, struct mm_image *texture)
{
	const uint32_t constant = 3;
	struct mm_dispatch d = { .kernel = s->fills, .groups = { 1, 1, 1 }, .group_size = { 8, 8, 1 }, .buffers = { { 0, &constant, 4 } },
		.textures = { texture }, .texture_count = 1, .written = 1 };
	struct mm_pass *pass = mm_compute_begin(s->gpu.device);
	uint64_t number;

	CHECK(mm_pass_dispatch(pass, &d));
	number = scene_submit(s, pass);
	mm_pass_destroy_done(pass, true);
	return number;
}

static bool
order_waits(const struct scene *s, uint64_t a, uint64_t b, uint64_t pixels)
{
	const struct pvr_user_job *job = scene_job(s);

	return job->vertices.job[0] == a && job->vertices.job[1] == b && job->vertices.job[2] == 0 && job->pixels.job[0] == pixels && job->pixels.job[1] == 0;
}

static void
test_waits(struct scene *s)
{
	const uint64_t vertices = s->bo[SCENE_VERTICES].gpu, out = s->bo[SCENE_OUT].gpu;
	const struct mm_gpu_ops *ops = s->gpu.fake->gpu.gpu.ops;
	uint64_t compute, other, picture;

	s->gpu.fake->slow = true;
	order_compute(s, s->texture, out);
	picture = order_picture(s, s->target, s->texture, vertices);
	test_check(order_waits(s, 0, 0, 0), "two that only read the same", 0);
	compute = order_compute(s, s->target, out + 4096);
	test_check(order_waits(s, picture, 0, 0), "a kernel that reads what is drawn", 0);
	other = order_picture(s, s->target, s->texture, out + 4096);
	test_check(order_waits(s, compute, 0, compute), "vertices a kernel writes, and a target it reads", 0);
	order_picture(s, s->tiles, s->texture, vertices);
	test_check(order_waits(s, 0, 0, 0), "nothing to do with each other", 0);
	order_picture(s, s->tiles, s->texture, s->bo[SCENE_TARGET].gpu);
	test_check(order_waits(s, other, 0, 0), "vertices out of what an earlier picture drew", 0);
	picture = order_picture(s, s->tiles, s->target, vertices);
	test_check(order_waits(s, 0, 0, 0), "pictures are coloured in their order: nobody waits for that", 0);
	order_compute(s, s->texture, s->bo[SCENE_TARGET].gpu);
	test_check(order_waits(s, picture, compute, 0), "a kernel that writes over what a picture and another kernel read", 0);
	order_compute(s, s->texture, vertices);
	test_check(order_waits(s, picture, 0, 0), "a kernel that writes over the vertices of a picture", 0);
	/* the draw reads vertices 4 to 7, of 16 bytes: right behind the one kernel, right before the other */
	order_compute(s, s->texture, out + 8192);
	other = order_compute(s, s->texture, out + 8192 + 1024 + 64);
	picture = order_picture(s, s->tiles, s->texture, out + 8192 + 1024 - 64);
	test_check(order_waits(s, 0, 0, 0), "vertices beside what kernels write", 0);
	compute = order_fill(s, s->texture);
	test_check(order_waits(s, picture, other, 0), "a texture that is written over", 0);
	picture = order_picture(s, s->tiles, s->texture, s->bo[SCENE_INDICES].gpu);
	test_check(order_waits(s, 0, 0, compute), "a texture that only colours need", 0);
	test_check(ops->wait(s->gpu.fake, s->line, ~0ull) == 0, "a wait", 0);
	order_compute(s, s->target, out);
	test_check(order_waits(s, 0, 0, 0), "everything is over", 0);
	s->gpu.fake->slow = false;
}

/* -- numbers -- */

static bool
order_all_over(const struct scene *s)
{
	return s->gpu.fake->over[0] == s->gpu.fake->last[0] && s->gpu.fake->over[1] == s->gpu.fake->last[1];
}

/* one number stands for both queues, and a pass without a job has one */
static void
test_one_line(struct scene *s)
{
	const struct mm_gpu_ops *ops = s->gpu.fake->gpu.gpu.ops;
	struct mm_pass *pass;
	uint64_t early, waits;

	s->gpu.fake->slow = true;
	order_picture(s, s->target, s->texture, s->bo[SCENE_VERTICES].gpu);
	early = s->line;
	order_compute(s, s->texture, s->bo[SCENE_OUT].gpu);
	test_check(ops->wait(s->gpu.fake, s->line, 0) == 1, "not yet", 0);
	test_check(ops->wait(s->gpu.fake, early, ~0ull) == 0 && s->gpu.fake->over[PVR_USER_COMPUTE] < s->gpu.fake->last[PVR_USER_COMPUTE], "only the first", 0);
	order_picture(s, s->target, s->texture, s->bo[SCENE_VERTICES].gpu);
	order_compute(s, s->texture, s->bo[SCENE_OUT].gpu);
	pass = mm_compute_begin(s->gpu.device);
	test_check(scene_submit(s, pass) == 0 && ops->wait(s->gpu.fake, s->line, ~0ull) == 0 && order_all_over(s), "a pass without a job, behind two that have one", 0);
	mm_pass_destroy_done(pass, true);
	waits = s->gpu.fake->stats.waits;
	test_check(ops->wait(s->gpu.fake, s->line, ~0ull) == 0 && s->gpu.fake->stats.waits == waits, "what is over is not asked for", 0);
	s->gpu.fake->slow = false;
}

/* which pass it was that failed */
static void
test_failure(struct scene *s)
{
	const struct mm_pass_desc desc = scene_pass(s);
	struct mm_pass *pass[3];

	for (unsigned i = 0; i < 3; i++) {
		pass[i] = mm_pass_begin(s->gpu.device, &desc);
		CHECK(pass[i] != NULL);
		if (i == 1) {
			s->gpu.fake->failed = PVR_USER_JOB(PVR_USER_PICTURES, s->gpu.fake->last[PVR_USER_PICTURES] + 1);
		}
		scene_submit(s, pass[i]);
	}
	test_check(s->gpu.fake->gpu.gpu.ops->wait(s->gpu.fake, s->line, ~0ull) == 0, "failed is over too", 0);
	for (unsigned i = 0; i < 3; i++) {
		test_check(mm_pass_chain_faulted(pass[i], 1) == (i == 1), "the pass that failed", i);
		mm_pass_destroy_done(pass[i], i != 1);
	}
	s->gpu.fake->failed = 0;
}

/* a place has more bits than its half of a number */
static void
test_many_jobs(struct scene *s)
{
	const struct mm_gpu_ops *ops = s->gpu.fake->gpu.gpu.ops;
	uint64_t *const last[3] = { s->gpu.fake->last, s->gpu.fake->over, s->gpu.fake->gpu.hazards.last };
	uint64_t first;

	for (unsigned i = 0; i < 3; i++) {
		last[i][PVR_USER_PICTURES] = 0x2fffffffeull;
		last[i][PVR_USER_COMPUTE] = 0xffffffffull;
	}
	s->gpu.fake->slow = true;
	order_picture(s, s->target, s->texture, s->bo[SCENE_VERTICES].gpu);
	first = s->line;
	for (unsigned i = 0; i < 3; i++) {
		order_picture(s, s->target, s->texture, s->bo[SCENE_VERTICES].gpu);
		order_compute(s, s->texture, s->bo[SCENE_OUT].gpu);
	}
	test_check(ops->wait(s->gpu.fake, first, ~0ull) == 0 && s->gpu.fake->over[0] == 0x2ffffffffull && s->gpu.fake->over[1] == 0xffffffffull, "a place before a carry", 0);
	test_check(ops->wait(s->gpu.fake, s->line, ~0ull) == 0 && order_all_over(s) && s->gpu.fake->last[0] == 0x300000002ull, "... and behind it", 0);
	s->gpu.fake->slow = false;
}

/* a job nobody remembers any more could have written anything */
static void
test_long_ago(struct scene *s)
{
	uint64_t first = 0, number;

	s->gpu.fake->over[0] = s->gpu.fake->last[0];
	s->gpu.fake->over[1] = s->gpu.fake->last[1];
	s->gpu.fake->slow = true;
	for (unsigned i = 0; i <= PVR_HAZARDS_JOBS; i++) {
		number = order_compute(s, s->texture, s->bo[SCENE_OUT].gpu + i * 1024);
		first = i == 0 ? number : first;
		test_check(i == PVR_HAZARDS_JOBS || order_waits(s, 0, 0, 0), "kernels that write one beside the other", i);
	}
	order_picture(s, s->tiles, s->texture, s->bo[SCENE_VERTICES].gpu);
	test_check(order_waits(s, first, 0, first), "a job so long ago that nobody knows what it did", 0);
	s->gpu.fake->slow = false;
}

/* -- scratch -- */

/* a job with nothing but scratch: what it is told, and what it waits for in its first half and its second */
static struct pvr_user_job
order_scratch(struct pvr_hazards *hazards, enum pvr_user_queue queue, uint32_t vertices, uint32_t fragments, uint64_t over)
{
	struct pvr_work work = { .job = { .queue = queue } };
	const uint64_t through[PVR_USER_QUEUES] = { over, over };
	uint64_t last[PVR_USER_QUEUES];

	if (queue == PVR_USER_COMPUTE) {
		work.job.grid.scratch = vertices;
	} else {
		work.job.pass.vertex_scratch = vertices;
		work.job.pass.fragment_scratch = fragments;
	}
	pvr_hazards_before(hazards, &work, through);
	pvr_hazards_behind(hazards, &work, PVR_USER_JOB(queue, hazards->last[queue] + 1), last);
	return work.job;
}

/* all jobs that can run at once have the same size, or shares would lie on top of each other */
static void
test_scratch(void)
{
	const uint64_t second = PVR_USER_JOB(PVR_USER_COMPUTE, 2), picture = PVR_USER_JOB(PVR_USER_PICTURES, 3);
	struct pvr_hazards hazards;
	struct pvr_user_job job;

	pvr_hazards_begin(&hazards);
	order_scratch(&hazards, PVR_USER_COMPUTE, 592, 0, 0);
	job = order_scratch(&hazards, PVR_USER_COMPUTE, 592, 0, 0);
	test_check(job.grid.scratch == 592 && job.vertices.job[0] == 0, "two that have as much scratch", job.grid.scratch);
	job = order_scratch(&hazards, PVR_USER_COMPUTE, 0, 0, 0);
	test_check(job.grid.scratch == 0 && job.vertices.job[0] == 0, "one without scratch", job.grid.scratch);
	job = order_scratch(&hazards, PVR_USER_COMPUTE, 1024, 0, 0);
	test_check(job.grid.scratch == 1024 && job.vertices.job[0] == second, "one that needs more waits for those with less", job.grid.scratch);
	job = order_scratch(&hazards, PVR_USER_COMPUTE, 592, 0, 1);
	test_check(job.grid.scratch == 1024 && job.vertices.job[0] == second, "... and so do those behind it, with as much as that", job.grid.scratch);
	job = order_scratch(&hazards, PVR_USER_COMPUTE, 1024, 0, 2);
	test_check(job.grid.scratch == 1024 && job.vertices.job[0] == 0, "... until they are through", job.grid.scratch);

	order_scratch(&hazards, PVR_USER_PICTURES, 0, 592, 0);
	order_scratch(&hazards, PVR_USER_PICTURES, 592, 0, 0);
	order_scratch(&hazards, PVR_USER_PICTURES, 592, 592, 0);
	job = order_scratch(&hazards, PVR_USER_PICTURES, 592, 800, 0);
	test_check(job.pass.vertex_scratch == 592 && job.vertices.job[0] == 0, "vertices that have as much", job.pass.vertex_scratch);
	test_check(job.pass.fragment_scratch == 800 && job.pixels.job[0] == picture, "pixels that have more", job.pass.fragment_scratch);
	job = order_scratch(&hazards, PVR_USER_PICTURES, 608, 0, 0);
	test_check(job.pass.vertex_scratch == 608 && job.vertices.job[0] == PVR_USER_JOB(PVR_USER_PICTURES, 4), "vertices that have more", job.pass.vertex_scratch);
	test_check(job.pass.fragment_scratch == 0 && job.pixels.job[0] == 0, "... and pixels without", job.pass.fragment_scratch);
	pvr_hazards_end(&hazards);
}

/* -- used again -- */

/* something like a home screen: some passes with some draws each, one of them into tiles only, and a kernel */
static void
order_frame(struct scene *s, unsigned passes, unsigned draws)
{
	struct mm_pass *all[8];
	const uint32_t constant = 1;
	struct mm_dispatch dispatch = order_dispatch(s, &constant);

	CHECK(passes < 8);
	for (unsigned i = 0; i < passes; i++) {
		struct mm_pass_desc desc = scene_pass(s);
		struct mm_draw d = scene_draw(s);
		float tint[4] = { 1, 1, 1, 1 };

		desc.colors[1] = (struct mm_pass_color){ .image = i == 0 ? s->tiles : NULL, .load = MM_LOAD_CLEAR };
		all[i] = mm_pass_begin(s->gpu.device, &desc);
		CHECK(all[i] != NULL);
		for (unsigned k = 0; k < draws; k++) {
			tint[3] = (float)k;
			d.buffers[1][0].cpu = tint;
			d.scissor[2] = 100 + k % 3;
			d.scissor[3] = 50;
			CHECK(mm_pass_draw(all[i], &d));
		}
		scene_submit(s, all[i]);
	}
	all[passes] = mm_compute_begin(s->gpu.device);
	CHECK(mm_pass_dispatch(all[passes], &dispatch));
	scene_submit(s, all[passes]);
	for (unsigned i = 0; i <= passes; i++) {
		mm_pass_destroy_done(all[i], true);
	}
}

static void
test_frames(struct scene *s)
{
	struct mm_draw_stats stats;
	uint64_t made, code;

	order_frame(s, 5, 40);
	made = s->gpu.fake->stats.creates;
	order_frame(s, 5, 40);
	test_check(s->gpu.fake->stats.creates == made, "a frame like the last one asks for no memory", (long)(s->gpu.fake->stats.creates - made));
	code = s->gpu.device->blocks.kept[PVR_ROOM_SHADERS] != NULL;
	for (unsigned i = 0; i < 100; i++) {
		order_frame(s, 5, 2);
	}
	/* 500 passes at up to 768 bytes of code each */
	test_check(code != 0 && s->gpu.fake->stats.creates - made <= 8, "blocks for code", (long)(s->gpu.fake->stats.creates - made));
	mm_device_draw_stats(s->gpu.device, &stats);
	test_check(stats.draws >= 1400 && stats.passes >= 612 && stats.pass_bytes > 0, "what the device counts", (long)stats.draws);
}

/* code is written where there was none, never over other code */
static void
test_code_stays(struct scene *s)
{
	const struct mm_pass_desc desc = scene_pass(s);
	uint64_t block = 0;
	uint32_t end = 0;

	for (unsigned i = 0; i < 300; i++) {
		struct mm_pass *pass = mm_pass_begin(s->gpu.device, &desc);
		const struct pvr_room *room = &pass->own.rooms.room[PVR_ROOM_SHADERS];

		test_check(room->gpu != block || (pass->own.started[PVR_ROOM_SHADERS] == end && room->used > end), "code written over other code", i);
		block = room->gpu;
		end = room->used;
		mm_pass_destroy_done(pass, true);
	}
}

/* nothing a pass reads is used again while the GPU may read it */
static void
test_not_yet(struct scene *s)
{
	const struct mm_pass_desc desc = scene_pass(s);
	struct mm_draw d = scene_draw(s);
	struct mm_pass *first = mm_pass_begin(s->gpu.device, &desc), *second = mm_pass_begin(s->gpu.device, &desc);

	CHECK(first != NULL && second != NULL && mm_pass_draw(first, &d) && mm_pass_draw(second, &d));
	for (unsigned kind = 0; kind < PVR_ROOMS; kind++) {
		const struct pvr_room *a = &first->own.rooms.room[kind], *b = &second->own.rooms.room[kind];

		test_check(a->gpu == 0 || a->gpu != b->gpu, "two passes in one block", kind);
	}
	mm_pass_destroy(first);
	mm_pass_destroy(second);
}

/* a pass whose job failed: the GPU may still be at its memory, which is the kernel's from here on */
static void
test_not_over(struct scene *s)
{
	struct mm_pass_desc desc = scene_pass(s);
	struct mm_draw d = scene_draw(s);
	const uint64_t made = s->gpu.fake->stats.creates, gone = s->gpu.fake->stats.closes;
	struct mm_pass *pass;
	unsigned has = 1;                       /* the memory of the target that has none */

	desc.colors[1] = (struct mm_pass_color){ .image = s->tiles, .load = MM_LOAD_CLEAR };
	pass = mm_pass_begin(s->gpu.device, &desc);
	CHECK(pass != NULL && mm_pass_draw(pass, &d));
	scene_submit(s, pass);
	for (unsigned kind = 0; kind < PVR_ROOMS; kind++) {
		has += pass->own.block[kind] != NULL;
	}
	mm_pass_destroy_done(pass, false);
	test_check(has > 1 && s->gpu.fake->stats.closes - gone == has, "memory of a failed pass", (long)(s->gpu.fake->stats.closes - gone));
	test_check(s->gpu.fake->stats.creates == made, "... and nothing new", (long)(s->gpu.fake->stats.creates - made));
}

/* -- how long it takes -- */

static double
order_now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
	return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}

/* PVR_TIME=1, and without sanitizers: the CPU's time for the frames of order_frame() */
static void
order_time(struct scene *s)
{
	static const unsigned draws[3] = { 10, 40, 200 };

	for (unsigned i = 0; i < 3; i++) {
		double begin;

		order_frame(s, 5, draws[i]);
		begin = order_now();
		for (unsigned n = 0; n < 2000; n++) {
			order_frame(s, 5, draws[i]);
		}
		printf("pvr-driver-test: a frame of 5 passes with %u draws each and a dispatch: %.4f ms\n", draws[i], (order_now() - begin) / 2000);
	}
}

void
test_passes_in_order(void)
{
	struct scene s;

	scene_begin(&s);
	test_dispatches(&s);
	test_waits(&s);
	test_one_line(&s);
	test_failure(&s);
	test_long_ago(&s);
	test_scratch();
	test_frames(&s);
	test_code_stays(&s);
	test_not_yet(&s);
	test_not_over(&s);
	test_many_jobs(&s);
	if (getenv("PVR_TIME") != NULL) {
		order_time(&s);
	}
	scene_end(&s);
}
