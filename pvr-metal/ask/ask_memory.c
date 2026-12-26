/* SPDX-License-Identifier: MIT-0 */
/* Memory: small and crooked pieces of it, atomics, what a group shares, and whether each side sees what the other wrote. */
#include "ask_work.h"

#include "mmd_abi.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool
put_bytes(struct ask_gpu *gpu, struct ask_answer *a)
{
	enum { N = 204 };
	static float in[N][3], sums[N];
	static uint8_t bytes[N + 4];
	static uint16_t shorts[N];
	struct NmbBuffer *out[3] = { ask_buffer(gpu, NULL, sizeof(bytes)), ask_buffer(gpu, NULL, sizeof(shorts)), ask_buffer(gpu, NULL, sizeof(sums)) };
	const struct ask_kernel k = { .name = "ask_bytes", .buffers = { NULL, out[0], out[1], out[2] }, .threads = { N } };
	struct ask_kernel with = k;

	memset(ask_bytes_of(out[0]), 0xee, sizeof(bytes));
	memset(bytes, 0xee, sizeof(bytes));
	for (unsigned i = 0; i < N; i++) {
		in[i][0] = (float)i;
		in[i][1] = (float)(300 * i);
		in[i][2] = 0.5f;
		bytes[i] = (uint8_t)i;
		shorts[i] = (uint16_t)(300 * i);
		sums[i] = in[i][0] + in[i][1] * in[i][2];
	}
	with.buffers[0] = ask_buffer(gpu, in, sizeof(in));
	if (!ask_kernel(gpu, &with)) {
		return false;
	}
	ask_words_known(a, "bytes", ask_bytes_of(out[0]), (const uint32_t *)bytes, sizeof(bytes) / 4);
	ask_words_known(a, "shorts", ask_bytes_of(out[1]), (const uint32_t *)shorts, sizeof(shorts) / 4);
	ask_floats_known(a, "three packed floats", 0, ask_bytes_of(out[2]), sums, N);
	return true;
}

static bool
put_askew(struct ask_gpu *gpu, struct ask_answer *a)
{
	uint8_t in[64];
	uint32_t should[16];
	struct NmbBuffer *out = ask_buffer(gpu, NULL, sizeof(should));

	for (unsigned i = 0; i < 64; i++) {
		in[i] = (uint8_t)(i * 7 + 1);
	}
	for (unsigned i = 0; i < 16; i++) {
		memcpy(&should[i], in + i, 4);
	}
	if (!ask_kernel(gpu, &(struct ask_kernel){ .name = "ask_askew", .buffers = { ask_buffer(gpu, in, 64), out }, .threads = { 16 } })) {
		return false;
	}
	ask_words_known(a, "a word from any byte on", ask_bytes_of(out), should, 16);
	return true;
}

static void
memory_some(uint32_t *to, uint32_t n)
{
	for (uint32_t i = 0; i < n; i++) {
		to[i] = (i * 2654435761u) >> 7;
	}
}

static bool
put_scratch(struct ask_gpu *gpu, struct ask_answer *a)
{
	enum { N = 4096 };
	uint32_t in[256], *should = calloc(N, 4);
	struct NmbBuffer *out = ask_buffer(gpu, NULL, 4 * N);

	memory_some(in, 256);
	for (uint32_t i = 0; i < N; i++) {
		for (uint32_t k = 0; k < 64; k++) {
			const uint32_t at = (k * 7 + in[i & 255]) & 63;

			should[i] = should[i] * 31 + in[(i + at) & 255] + at;
		}
	}
	if (!ask_kernel(gpu, &(struct ask_kernel){ .name = "ask_scratch", .buffers = { ask_buffer(gpu, in, sizeof(in)), out }, .threads = { N } })) {
		return false;
	}
	ask_words_known(a, "out of an array of its own", ask_bytes_of(out), should, N);
	return true;
}

static bool
put_atomics(struct ask_gpu *gpu, struct ask_answer *a)
{
	enum { N = 2048, WORDS = 4 + N / 32 };
	uint32_t in[256], should[WORDS] = { 0, 0, ~0u, 0 };
	const float sum = N * 0.5f;
	struct NmbBuffer *all = ask_buffer(gpu, should, sizeof(should)), *floats = ask_buffer(gpu, NULL, 4);

	memory_some(in, 256);
	for (uint32_t i = 0; i < N; i++) {
		const uint32_t v = in[i & 255];

		should[0] += v;
		should[1] = v > should[1] ? v : should[1];
		should[2] = v < should[2] ? v : should[2];
		should[3] ^= v + i;
		should[4 + i / 32] |= 1u << (i & 31);
	}
	if (!ask_kernel(gpu, &(struct ask_kernel){ .name = "ask_atomics", .buffers = { all, ask_buffer(gpu, in, sizeof(in)), floats }, .threads = { N } })) {
		return false;
	}
	ask_words_known(a, "sum, most, least, xor, or", ask_bytes_of(all), should, WORDS);
	ask_floats_known(a, "a sum of floats", 0, ask_bytes_of(floats), &sum, 1);
	return true;
}

/* -- groups -- */

/* `across` x `down` threads in groups of `wide` x `high` */
static bool
memory_meets_in(struct ask_gpu *gpu, struct ask_answer *a, const char *what, uint32_t across, uint32_t down, uint32_t wide, uint32_t high)
{
	const uint32_t n = across * down;
	uint32_t *should = calloc(n, 4);
	struct NmbBuffer *out = ask_buffer(gpu, NULL, 4ull * n);
	const struct ask_kernel k = { .name = "ask_meets", .buffers = { out }, .group_memory = (4 * wide * high + 15) & ~15u, .threads = { across, down }, .group = { wide, high } };

	/* the one before it got what it itself left */
	for (uint32_t i = 0; i < n; i++) {
		should[i] = (i * 3 + 1) ^ 0x5a5a5a5a;
	}
	if (!ask_kernel(gpu, &k)) {
		return false;
	}
	ask_words_known(a, what, ask_bytes_of(out), should, n);
	return true;
}

static bool
memory_meets(struct ask_gpu *gpu, struct ask_answer *a, const char *what, uint32_t size)
{
	return memory_meets_in(gpu, a, what, 24 * size, 1, size, 1);
}

static bool
put_meets(struct ask_gpu *gpu, struct ask_answer *a)
{
	return memory_meets(gpu, a, "groups of 16", 16) && memory_meets(gpu, a, "groups of 32", 32) && memory_meets(gpu, a, "groups of 100", 100) &&
	    memory_meets(gpu, a, "groups of 512", 512);
}

/* the groups at the ends of the grid are smaller, and are sent as grids of their own: none may use the memory of one that still runs */
static bool
put_uneven(struct ask_gpu *gpu, struct ask_answer *a)
{
	return memory_meets_in(gpu, a, "100 in groups of 32", 100, 1, 32, 1) && memory_meets_in(gpu, a, "1000 in groups of 300", 1000, 1, 300, 1) &&
	    memory_meets_in(gpu, a, "3 in a group of 16", 3, 1, 16, 1) && memory_meets_in(gpu, a, "61 x 37 in groups of 8 x 8", 61, 37, 8, 8) &&
	    memory_meets_in(gpu, a, "130 x 70 in groups of 32 x 16", 130, 70, 32, 16);
}

static bool
put_together(struct ask_gpu *gpu, struct ask_answer *a)
{
	enum { N = 96, EACH = 10 };
	static const char *const names[EACH] = { "its lane", "lanes", "sum", "sum before it", "most", "the first one's", "shuffled", "ballot", "or", "least float" };
	uint32_t in[N], row[N];
	struct NmbBuffer *out[2] = { ask_buffer(gpu, NULL, 4 * N * EACH), ask_buffer(gpu, NULL, 4 * N) };
	const uint32_t *all = ask_bytes_of(out[0]);

	memory_some(in, N);
	if (!ask_kernel(gpu, &(struct ask_kernel){ .name = "ask_together", .buffers = { ask_buffer(gpu, in, sizeof(in)), out[0] }, .threads = { N }, .group = { 32 } }) ||
	    !ask_kernel(gpu, &(struct ask_kernel){ .name = "ask_apart", .buffers = { ask_buffer(gpu, in, sizeof(in)), out[1] }, .threads = { N }, .group = { 32 } })) {
		return false;
	}
	for (unsigned i = 0; i < EACH; i++) {
		for (unsigned t = 0; t < N; t++) {
			row[t] = all[t * EACH + i];
		}
		ask_words(a, names[i], row, N);
	}
	ask_words(a, "sum of those that go the same way", ask_bytes_of(out[1]), N);
	return true;
}

/* -- who sees what -- */

/* the CPU writes, the GPU copies, the CPU reads, over and over in the same memory: an old value is a cache nobody wrote out */
static bool
put_seen(struct ask_gpu *gpu, struct ask_answer *a)
{
	enum { N = 4096 };
	const uint32_t rounds = gpu->model ? 4 : 200, none[2] = { 0, 0 };
	struct NmbBuffer *in = ask_buffer(gpu, NULL, 4 * N), *out = ask_buffer(gpu, NULL, 4 * N);
	const struct ask_kernel k = { .name = "ask_store", .buffers = { in, out }, .threads = { N } };
	uint32_t *from = ask_bytes_of(in), old[2] = { 0, 0 };
	const uint32_t *to = ask_bytes_of(out);

	for (uint32_t r = 1; r <= rounds; r++) {
		for (uint32_t i = 0; i < N; i++) {
			from[i] = r * 0x10001u + i;
		}
		if (!ask_kernel(gpu, &k)) {
			return false;
		}
		for (uint32_t i = 0; i < N; i++) {
			const uint32_t last = (((r - 1) * 0x10001u + i) * 0x01000193u) ^ i;

			if (to[i] != ((from[i] * 0x01000193u) ^ i)) {
				old[to[i] == last ? 0 : 1]++;
			}
		}
	}
	ask_words_known(a, "words from the round before, and others", old, none, 2);
	return true;
}

/* one kernel after the other in the same command buffer, the second one reading what the first one wrote */
static bool
put_after(struct ask_gpu *gpu, struct ask_answer *a)
{
	enum { N = 20000, STEPS = 6 };
	struct NmbCommandBuffer *commands = NULL;
	struct NmbBuffer *chain[2] = { ask_buffer(gpu, NULL, 4 * N), ask_buffer(gpu, NULL, 4 * N) };
	uint32_t *should = calloc(N, 4);
	bool good = true;

	/* each a job of its own, then all of them in one */
	for (unsigned step = 0; step < 2 * STEPS && good; step++) {
		const struct ask_kernel k = { .name = "ask_store", .buffers = { chain[step & 1], chain[~step & 1] }, .threads = { N } };

		for (uint32_t i = 0; i < N; i++) {
			should[i] = (should[i] * 0x01000193u) ^ i;
		}
		if (step < STEPS) {
			good = ask_kernel(gpu, &k);
			continue;
		}
		commands = commands != NULL ? commands : mmd_command_buffer_new(gpu->queue);
		good = ask_kernel_in(gpu, commands, &k);
	}
	if (!good || !ask_done(commands)) {
		return false;
	}
	ask_words_known(a, "twelve in a row", ask_bytes_of(chain[0]), should, N);
	return true;
}

static const struct ask_question memory_questions[] = {
	{ "bytes", "threads store bytes and shorts of words they share, and read three packed floats", "a neighbour's byte lost: a store of less than a word is not one step", put_bytes, 0 },
	{ "seen", "200 rounds: the CPU writes, the GPU reads and writes, the CPU reads",
	    "words of the round before: caches. Their share says whose: whole lines of 64 bytes are the CPU's, of 128 the GPU's (PVR_USER_SYNC, drivers/gpu/pvr/user)", put_seen, 0 },
	{ "after", "one kernel reads what the one before it wrote, in a job of its own and in the same one", "the fence between two kernels of a list (stream/pvr_grid.c)", put_after, 0 },
	{ "scratch", "an array of a thread's own, too big for registers", "the scratch memory's address or its size for each thread (compiler/ir/pvr_scratch.c)", put_scratch, 0 },
	{ "atomics", "2048 threads at one word", "a sum too small: the operation is not the one that was meant, or not one step", put_atomics, 0 },
	{ "meets", "threads of a group wait for each other, in groups of half a task, one, some and sixteen",
	    "right up to 32 and wrong above: the barrier counts something else than tasks (stream/pvr_grid.c). No answer at all: it waits for ever", put_meets, 0 },
	{ "uneven", "the same in grids that their groups do not divide",
	    "`meets` right and this wrong: the smaller groups at the ends share memory with whole ones (driver/pass/pvr_pass_compute.c, pvr_dispatch_behind), or are told a wrong size", put_uneven, 0 },
	{ "together", "what the 32 threads of a task tell each other, and who counts when only some go one way", "the row's instruction (compiler/nir/pvr_nir_subgroup.c)", put_together, 0 },
	{ "askew", "words that start at any byte, which Metal forbids and shaders do", "the low bits of an address are cut off: nothing to change, but shaders that do it differ from Apple's", put_askew, 0 },
};

const struct ask_questions ask_about_memory = { memory_questions, ASK_COUNT(memory_questions) };
