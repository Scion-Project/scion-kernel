/* SPDX-License-Identifier: MIT-0 */
/* Grids of threads that are not whole threadgroups, through Metal's own call: they go to the core in up to eight pieces, and no
 * thread may see that (tests/air/grid.py). What each has to be told was measured on Apple's GPU: its place in the whole grid,
 * the size its group really has, and how many groups there are with the smaller ones counted. */
#include "driver_test.h"

#include "../core/pvr_core.h"
#include "../pvr_fake_memory.h"
#include "../pvr_stream_test.h"

#include "encode/pieces.h"
#include "mm_objects.h"
#include "mmd_abi.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GRID_WORDS      24u             /* of a thread */
#define GRID_THREADS    6000u
#define GRID_RANDOM     60u

struct grids {
	NmbDevice *device;
	struct pvr_core core;
	NmbQueue *queue;
	NmbBuffer *out;
	NmbComputePipeline *pipeline;
};

/* -- the pieces themselves -- */

/* every group is in one piece, and in the one its size is */
static void
test_pieces_of(const uint64_t threads[3], const uint64_t size[3])
{
	struct mo_piece piece[MO_PIECES_MOST];
	const unsigned n = mo_pieces(piece, threads, size);
	uint64_t all = 0;

	test_check(n >= 1 && n <= MO_PIECES_MOST && !piece[0].at.follows, "pieces of a grid", n);
	for (unsigned i = 0; i < n; i++) {
		uint64_t in = 1;

		for (unsigned s = 0; s < 3; s++) {
			const uint64_t groups = threads[s] / size[s] + (threads[s] % size[s] != 0);
			const uint32_t first = piece[i].at.first_group[s], last = first + piece[i].groups[s] - 1;
			const uint64_t to = (last + 1ull) * size[s] < threads[s] ? (last + 1ull) * size[s] : threads[s];

			in *= (uint64_t)piece[i].groups[s] * piece[i].size[s];
			test_check(piece[i].groups[s] != 0 && last < groups && piece[i].at.all_groups[s] == groups && piece[i].at.all_threads[s] == threads[s], "a grid", s);
			test_check(piece[i].at.first_thread[s] == first * size[s] && to - last * size[s] == piece[i].size[s], "where a piece is", s);
		}
		test_check(piece[i].at.follows == (i != 0), "a piece behind another", i);
		for (unsigned k = 0; k < i; k++) {
			test_check(memcmp(piece[k].at.first_group, piece[i].at.first_group, 12) != 0, "a piece twice", i);
		}
		all += in;
	}
	test_check(all == threads[0] * threads[1] * threads[2], "threads of all pieces", (long)all);
}

static void
test_pieces(void)
{
	static const uint64_t far[2][3] = { { 0xffffffffu, 1, 1 }, { 1024, 1, 1 } };

	for (unsigned i = 0; i < 20000; i++) {
		const uint64_t threads[3] = { 1 + test_random() % 100u, 1 + test_random() % 20u, 1 + test_random() % 9u };
		const uint64_t size[3] = { 1 + test_random() % 40u, 1 + test_random() % 9u, 1 + test_random() % 5u };

		test_pieces_of(threads, size);
	}
	test_pieces_of(far[0], far[1]);
}

/* -- on the core -- */

static void
grids_open(struct grids *g)
{
	NmbLibrary *library;
	NmbFunction *function;
	const void *code;
	size_t size;

	memset(g, 0, sizeof(*g));
	g->device = mmd_device_open("fake", NULL);
	CHECK(g->device != NULL);
	pvr_fake_memory((struct pvr_fake *)mm_objects_gpu(g->device));
	pvr_core_begin(&g->core, (struct pvr_fake *)mm_objects_gpu(g->device), &mm_objects_mm_device(g->device)->parts);
	g->queue = mmd_queue_new(g->device);
	g->out = mmd_buffer_new(g->device, GRID_THREADS * GRID_WORDS * 4, 0, NULL);
	code = test_code("pvr_grid_cs", &size);
	library = mmd_library_new(g->device, code, size, true);
	function = library != NULL ? mmd_function_new(library, "pvr_grid_cs") : NULL;
	g->pipeline = function != NULL ? mmd_compute_pipeline_new(g->device, function) : NULL;
	if (g->queue == NULL || g->out == NULL || g->pipeline == NULL) {
		fprintf(stderr, "pvr_grid_cs: %s\n", mmd_last_error());
		exit(1);
	}
	mmd_function_release(function);
	mmd_library_release(library);
}

static void
grids_close(struct grids *g)
{
	pvr_core_end(&g->core);
	mmd_compute_pipeline_release(g->pipeline);
	mmd_buffer_release(g->out);
	mmd_queue_release(g->queue);
	mmd_device_release(g->device);
	pvr_fake_memory(NULL);
}

static void
grids_run(struct grids *g, const uint64_t threads[3], const uint64_t size[3])
{
	NmbCommandBuffer *cb = mmd_command_buffer_new(g->queue);
	NmbEncoder *e = mmd_compute_encoder_new(cb);

	memset(mmd_buffer_contents(g->out), 0, GRID_THREADS * GRID_WORDS * 4);
	test_check(mmd_compute_set_pipeline(e, g->pipeline) && mmd_encoder_set_buffer(e, 0, g->out, 0, 0) && mmd_compute_set_threadgroup_memory(e, 16, 0) &&
	    mmd_compute_dispatch(e, threads, size, true) && mmd_encoder_end(e) && mmd_command_buffer_commit(cb) && mmd_command_buffer_wait(cb, 10000) == 0,
	    mmd_last_error(), 0);
	mmd_command_buffer_release(cb);
}

static void
grids_look(struct grids *g, const uint64_t threads[3], const uint64_t size[3])
{
	const uint32_t *got = mmd_buffer_contents(g->out);

	for (uint32_t i = 0; i < threads[0] * threads[1] * threads[2]; i++, got += GRID_WORDS) {
		const uint32_t at[3] = { i % (uint32_t)threads[0], i / (uint32_t)threads[0] % (uint32_t)threads[1], i / (uint32_t)(threads[0] * threads[1]) };
		uint32_t want[GRID_WORDS] = { 0 }, index = 0, together = 1;

		for (int s = 2; s >= 0; s--) {
			const uint32_t all = (uint32_t)threads[s], whole = (uint32_t)size[s], group = at[s] / whole;
			const uint32_t is = all - group * whole < whole ? all - group * whole : whole;

			want[s] = at[s];
			want[3 + s] = all;
			want[6 + s] = group;
			want[9 + s] = at[s] % whole;
			want[12 + s] = is;
			want[15 + s] = (all + whole - 1) / whole;
			index = index * is + at[s] % whole;
			together *= is;
		}
		want[18] = index;
		want[19] = together;
		want[20] = 1;
		for (unsigned w = 0; w < GRID_WORDS; w++) {
			test_check(got[w] == want[w], "what a thread of a grid is told", w * 1000000L + i);
		}
	}
}

/* more than one task a group, and groups of one thread at a corner */
static const uint64_t grids_given[][2][3] = {
	{ { 8, 4, 2 }, { 4, 2, 1 } }, { { 10, 7, 3 }, { 4, 3, 2 } }, { { 3, 2, 1 }, { 4, 3, 2 } }, { { 65, 1, 1 }, { 64, 1, 1 } }, { { 1, 1, 1 }, { 32, 1, 1 } },
	{ { 300, 3, 1 }, { 200, 2, 1 } }, { { 33, 33, 1 }, { 32, 32, 1 } }, { { 17, 16, 9 }, { 16, 8, 4 } }, { { 70, 1, 5 }, { 8, 8, 2 } },
};

void
test_grids_of_threads(void)
{
	static struct grids g;

	test_pieces();
	grids_open(&g);
	for (unsigned i = 0; i < sizeof(grids_given) / sizeof(grids_given[0]); i++) {
		grids_run(&g, grids_given[i][0], grids_given[i][1]);
		grids_look(&g, grids_given[i][0], grids_given[i][1]);
	}
	for (unsigned i = 0; i < GRID_RANDOM; i++) {
		const uint64_t threads[3] = { 1 + test_random() % 40u, 1 + test_random() % 12u, 1 + test_random() % 6u };
		const uint64_t size[3] = { 1 + test_random() % 40u, 1 + test_random() % 6u, 1 + test_random() % 3u };

		grids_run(&g, threads, size);
		grids_look(&g, threads, size);
	}
	grids_close(&g);
}
