/* SPDX-License-Identifier: MIT-0 */
/* Several at once, how long things take, and last what goes wrong on purpose. */
#include "ask_work.h"

#include "mmd_abi.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TIME_WIDTH      1080u   /* the Pixel 10's display */
#define TIME_HEIGHT     2424u

/* another connection, as another program has one */
static bool
time_another(const struct ask_gpu *gpu, struct ask_gpu *other)
{
	return ask_connect(other, gpu->name);
}

static bool
time_store_is_right(struct ask_gpu *gpu, uint32_t seed)
{
	enum { N = 1024 };
	uint32_t in[N];
	struct NmbBuffer *out = ask_buffer(gpu, NULL, sizeof(in));
	const uint32_t *is = ask_bytes_of(out);

	for (uint32_t i = 0; i < N; i++) {
		in[i] = seed * 65599 + i;
	}
	if (!ask_kernel(gpu, &(struct ask_kernel){ .name = "ask_store", .buffers = { ask_buffer(gpu, in, sizeof(in)), out }, .threads = { N } })) {
		return false;
	}
	for (uint32_t i = 0; i < N; i++) {
		if (is[i] != ((in[i] * 0x01000193u) ^ i)) {
			return false;
		}
	}
	return true;
}

static bool
put_two(struct ask_gpu *gpu, struct ask_answer *a)
{
	const uint32_t none = 0, rounds = gpu->model ? 6 : 50;
	struct ask_gpu other;
	uint32_t wrong = 0;

	if (!time_another(gpu, &other)) {
		return false;
	}
	for (uint32_t r = 0; r < rounds; r++) {
		wrong += !time_store_is_right(r & 1 ? &other : gpu, r);
	}
	ask_words_known(a, "jobs that went wrong, in turns from two connections", &wrong, &none, 1);
	return true;
}

/* -- how long -- */

/* a model takes far longer for each turn, and what it takes is of no interest */
static struct ask_kernel
time_long(struct ask_gpu *gpu, const uint32_t *turns)
{
	const uint32_t threads = gpu->model ? 32 : 65536;

	return (struct ask_kernel){ .name = "ask_long", .buffers = { ask_buffer(gpu, NULL, 4 * threads) }, .bytes = turns, .bytes_n = 4, .bytes_at = 1, .threads = { threads } };
}

static bool
put_speed(struct ask_gpu *gpu, struct ask_answer *a)
{
	const struct ask_kernel nothing = { .name = "ask_store", .buffers = { ask_buffer(gpu, NULL, 128), ask_buffer(gpu, NULL, 128) }, .threads = { 32 } };
	struct NmbTexture *screen = ask_target(gpu, ASK_BGRA8, gpu->model ? 32 : TIME_WIDTH, gpu->model ? 32 : TIME_HEIGHT);
	const struct NmbRenderPassDescriptor pass = ask_pass_of(screen, NULL);
	const uint32_t grid[2] = { 1, 1 }, turns = 1000;
	struct ask_draw layers[10];
	struct ask_kernel k = time_long(gpu, &turns);
	double from;

	for (unsigned i = 0; i < 10; i++) {
		layers[i] = (struct ask_draw){ .vertex = "ask_mosaic", .fragment = "ask_color", .bytes = grid, .bytes_n = 8, .blend = 2, .primitive = ASK_TRIANGLES, .count = 6 };
	}
	/* once for the compiler, which is not what is asked about */
	if (!ask_kernel(gpu, &nothing) || !ask_kernel(gpu, &k) || !ask_pass(gpu, &pass, layers, 10)) {
		return false;
	}
	from = ask_now_ms();
	for (unsigned i = 0; i < 100; i++) {
		ask_kernel(gpu, &nothing);
	}
	ask_says(a, "a job with next to nothing to do, there and back: %.3f ms", (ask_now_ms() - from) / 100);
	from = ask_now_ms();
	for (unsigned i = 0; i < 20; i++) {
		ask_pass(gpu, &pass, NULL, 0);
	}
	ask_says(a, "the whole screen cleared: %.2f ms", (ask_now_ms() - from) / 20);
	from = ask_now_ms();
	for (unsigned i = 0; i < 20; i++) {
		ask_pass(gpu, &pass, layers, 10);
	}
	ask_says(a, "ten blended layers of the whole screen: %.2f ms (8.3 ms is a picture at 120 Hz)", (ask_now_ms() - from) / 20);
	from = ask_now_ms();
	ask_kernel(gpu, &k);
	ask_says(a, "65536 threads of 1000 turns: %.2f ms", ask_now_ms() - from);
	return true;
}

/* while a long kernel of one connection runs, a small picture of another: how long it waits */
static bool
put_long(struct ask_gpu *gpu, struct ask_answer *a)
{
	const uint32_t turns = 20000;
	const struct ask_kernel k = time_long(gpu, &turns);
	struct NmbCommandBuffer *commands = mmd_command_buffer_new(gpu->queue);
	struct ask_gpu other;
	struct NmbRenderPassDescriptor pass;
	double from, picture, both;

	if (!time_another(gpu, &other) || !ask_kernel_in(gpu, commands, &k)) {
		return false;
	}
	pass = ask_pass_of(ask_target(&other, ASK_BGRA8, 256, 256), NULL);
	if (!ask_pass(&other, &pass, NULL, 0)) {
		return false;
	}
	from = ask_now_ms();
	if (!mmd_command_buffer_commit(commands) || !ask_pass(&other, &pass, NULL, 0)) {
		return false;
	}
	picture = ask_now_ms() - from;
	if (mmd_command_buffer_wait(commands, 0) != 0 || mmd_command_buffer_status(commands) != 4) {
		return false;
	}
	both = ask_now_ms() - from;
	ask_says(a, "a small picture was done after %.2f ms, the long kernel before it after %.2f ms", picture, both);
	return true;
}

/* -- wrong on purpose -- */

/* it has to fail, in the time the kernel gives it, and what comes behind it has to work */
static bool
time_fails(struct ask_gpu *gpu, struct ask_answer *a, const struct ask_kernel *k)
{
	struct NmbCommandBuffer *commands = mmd_command_buffer_new(gpu->queue);
	const uint32_t should[2] = { 5, 1 };
	const double from = ask_now_ms();
	struct ask_gpu next;
	uint32_t is[2];
	char why[200] = "";

	if (!ask_kernel_in(gpu, commands, k) || !mmd_command_buffer_commit(commands)) {
		return false;
	}
	mmd_command_buffer_wait(commands, 0);
	is[0] = (uint32_t)mmd_command_buffer_status(commands);
	mmd_command_buffer_error(commands, why, sizeof(why));
	ask_says(a, "over after %.0f ms: %s", ask_now_ms() - from, why);
	is[1] = time_another(gpu, &next) && time_store_is_right(&next, 1);
	ask_words_known(a, "its status (5: failed), and whether the next job works", is, should, 2);
	return true;
}

static bool
put_fault(struct ask_gpu *gpu, struct ask_answer *a)
{
	const uint64_t far = 0x700000000ull;
	const struct ask_kernel k = { .name = "ask_nowhere", .buffers = { ask_buffer(gpu, NULL, 64) }, .bytes = &far, .bytes_n = 8, .bytes_at = 1, .threads = { 32 } };

	return time_fails(gpu, a, &k);
}

static bool
put_hang(struct ask_gpu *gpu, struct ask_answer *a)
{
	const struct ask_kernel k = { .name = "ask_endless", .buffers = { ask_buffer(gpu, NULL, 64) }, .threads = { 32 } };

	return time_fails(gpu, a, &k);
}

static const struct ask_question time_questions[] = {
	{ "two", "two connections take turns", "one of them gets the other's memory or none: address spaces, or what is emptied between two contexts (drivers/gpu/pvr/mmu)", put_two, 0 },
	{ "speed", "a job there and back, the whole screen cleared and drawn, plain arithmetic", "numbers for the log", put_speed, 0 },
	{ "long", "how long a picture waits for a long kernel of somebody else", "as long as the kernel takes: jobs are not put aside for each other (switching contexts is off)", put_long,
	    ASK_NO_MODEL },
	{ "fault", "a kernel that writes where no memory is", "the next job does not work: what the kernel does after a fault (drivers/gpu/pvr/recovery)", put_fault, ASK_NO_MODEL | ASK_RISKY },
	{ "hang", "a kernel that does not end", "the next job does not work, or it takes far longer than five seconds: drivers/gpu/pvr/recovery", put_hang, ASK_NO_MODEL | ASK_RISKY },
};

const struct ask_questions ask_about_time = { time_questions, ASK_COUNT(time_questions) };
