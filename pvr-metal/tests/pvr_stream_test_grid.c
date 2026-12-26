/* SPDX-License-Identifier: MIT-0 */
/* Compute lists: thousands of dispatches and barriers at random, read back with every register of each. */
#include "pvr_stream_test.h"

#include "hakios.pvr_scratch.h"
#include "pvr_tiny.h"

#define KERNELS         9u
#define DISPATCHES      4000u

static struct pvr_rooms rooms;
static struct fake fakes[KERNELS];
static struct pvr_shader shader[KERNELS];
static struct pvr_kernel kernel[KERNELS];
static struct pvr_grid_parts parts;
static struct pvr_grid grid;
static uint32_t groups_at[KERNELS];

struct asked {
	uint32_t kernel, seed;
	struct pvr_dispatch_state s;
	bool barrier;                           /* one in front of it that has something to wait for */
};
static struct asked *asked;

static void
kernels_make(void)
{
	/* registers before how many groups there are, and all of them; 0 and 0: nobody asks */
	static const uint32_t place[KERNELS][2] = {
		{ 0, 0 }, { 0, 10 }, { 1, 0 }, { 1, 70 }, { 65, 480 }, { 63, 66 }, { 128, 200 }, { 477, 480 }, { 1, 480 },
	};
	enum pvr_result result;

	WITH_ROOM(&rooms, result, pvr_grid_parts_make(&parts, &rooms, say));
	CHECK(result == PVR_OK);
	for (uint32_t i = 0; i < KERNELS; i++) {
		struct pvr_program *p = &fakes[i].program;
		const bool own = i == 3 || i == 6;

		groups_at[i] = place[i][0] != 0 ? place[i][0] - (place[i][0] == 1) : 480;
		if (groups_at[i] == 480) {
			fake_make(&fakes[i], 20 * i + 7, place[i][1]);
		} else {
			/* numbers alone, with the groups' in the middle of them */
			const uint32_t n = place[i][1] != 0 ? place[i][1] : 3;

			fake_make(&fakes[i], 20 * i + 7, 0);
			p->shared_words = n;
			p->shared[p->n_shared++] = (struct pvr_shared){ .kind = PVR_SHARED_GROUPS, .at = groups_at[i], .words = 3 };
			if (own) {
				p->shared[p->n_shared++] = (struct pvr_shared){ .kind = PVR_SHARED_GROUP_MEMORY, .at = groups_at[i] + 4, .words = 2 };
				p->shared[p->n_shared++] = (struct pvr_shared){ .kind = PVR_SHARED_GROUP_BYTES, .at = groups_at[i] + 6, .words = 1 };
			}
			for (uint32_t at = 0; at < n; at++) {
				if (at < groups_at[i] || at >= groups_at[i] + (own ? 7 : 3)) {
					p->shared[p->n_shared++] = (struct pvr_shared){ .kind = PVR_SHARED_NUMBER, .index = at * i, .at = at, .words = 1 };
				}
			}
		}
		p->group_bytes = own ? 500 : 0;
		p->local_ids = i % 2 == 0;
		p->meets = i == 5;
		p->atomics = i == 6;
		p->scratch_bytes = i == 7 ? 4000 : i == 8 ? 900 : 0;
		WITH_ROOM(&rooms, result, pvr_shader_place(&shader[i], p, &rooms, say));
		CHECK(result == PVR_OK);
		WITH_ROOM(&rooms, result, pvr_kernel_make(&kernel[i], &shader[i], &parts, &rooms, say));
		CHECK(result == PVR_OK);
	}
}

static void
random_dispatch(struct asked *a)
{
	static const uint32_t sizes[][3] = { { 1, 1, 1 }, { 8, 8, 1 }, { 128, 1, 1 }, { 4, 4, 4 }, { 1024, 1, 1 }, { 5, 3, 2 }, { 1, 300, 1 }, { 32, 32, 1 } };

	*a = (struct asked){ .kernel = random_below(KERNELS), .seed = random_below(50) };
	a->s = (struct pvr_dispatch_state){ .kernel = &kernel[a->kernel],
		.groups = { 1 + random_below(9), 1 + random_below(1000), 1 + random_below(3) }, .group_memory = 0xb9123456000ull + 0x10000ull * a->seed,
		.group_bytes = 512 + 16 * random_below(200) };
	memcpy(a->s.size, sizes[random_below(8)], sizeof(a->s.size));
}

/* Whether workgroups that run at once can leave a task of each without temporary registers: 480 of them, in eights, and 128
 * units of shared ones that say how many workgroups there are (hakios.pvr_cdm.h) */
static bool
can_stop(const struct seen_dispatch *seen, uint32_t instances, uint32_t registers)
{
	const uint32_t units = seen->block[seen->arguments != 0 ? 5 : 6] & 0x7ff, tasks = (instances + 127) / 128;
	const uint32_t groups = units != 0 ? 128 / units : 128;

	return groups > 1 && groups * (tasks - 1) >= 480 / ((registers + 7) / 8 * 8);
}

static void
look(const struct seen_dispatch *seen, uint32_t n, void *with)
{
	const struct asked *a = &asked[n];
	const struct fake *fake = &fakes[a->kernel];
	const struct pvr_program *p = &fake->program;
	const uint32_t at = groups_at[a->kernel], instances = a->s.size[0] * a->s.size[1] * a->s.size[2];
	static struct pvr_bindings b;
	uint32_t setup[PVR_TINY_WORDS];

	CHECK(n < *(const uint32_t *)with);
	CHECK(seen->fences == a->barrier && seen->flushes == a->barrier);
	CHECK(seen->shared_blocks == (p->shared_words != 0) && seen->shared.n >= p->shared_words);
	CHECK(memcmp(seen->groups, a->s.groups, 12) == 0 && memcmp(seen->size, a->s.size, 12) == 0 && seen->arguments == a->s.arguments);
	CHECK(seen->shader == shader[a->kernel].code && seen->temps_high == (p->temps + 1) / 2 * 2);
	CHECK(seen->ids == p->local_ids && seen->meets == p->meets && seen->own == (p->group_bytes != 0));
	CHECK(!p->meets || instances <= 128 || !can_stop(seen, instances, p->temps + (seen->block[0] >> 12 & 0x7f) * 2));
	CHECK((seen->block[0] >> 20 & 1) == (instances % 128 == 0 || (p->meets && instances > 128)));
	if (seen->own) {
		const uint32_t words = pvr_tiny_group(setup, at + 4, at + 6);

		CHECK(memcmp(memory_in(PVR_ROOM_SHADERS, seen->setup, words), setup, words * 4) == 0 && seen->setup_temps_high == 4);
	} else {
		CHECK(seen->setup == parts.nothing && seen->setup_temps_high == 0);
	}
	fake_bindings(&b, a->seed);
	fake_look(&seen->shared, fake, &shader[a->kernel], &b);
	if (at != 480) {
		CHECK(memcmp(&seen->shared.word[at], a->s.groups, 12) == 0);
	}
	if (seen->own) {
		CHECK(seen->shared.word[at + 4] == (uint32_t)a->s.group_memory && seen->shared.word[at + 5] == a->s.group_memory >> 32 &&
		    seen->shared.word[at + 6] == a->s.group_bytes);
	}
}

static void
test_many(uint32_t n)
{
	static struct pvr_bindings b;
	struct pvr_say say_, *say = &say_;
	struct pvr_user_job job;
	enum pvr_result result;
	uint32_t made = 0, fences = 0, flags = 0;
	bool waits = false;

	pvr_grid_begin(&grid, &rooms, &parts);
	while (made < n) {
		struct asked *a = &asked[made];
		struct pvr_dispatch_state s;

		for (uint32_t again = random_below(6); again < 2; again++) {    /* two of them are one */
			WITH_ROOM(&rooms, result, pvr_grid_barrier(&grid, say));
			CHECK(result == PVR_OK);
			waits |= made != 0;
		}
		random_dispatch(a);
		a->barrier = waits;
		fake_bindings(&b, a->seed);
		a->s.bindings = &b;
		s = a->s;
		flags |= (a->kernel == 6 ? PVR_USER_GRID_ATOMICS : 0) |
		    (a->kernel == 5 && s.size[0] * s.size[1] * s.size[2] > 128 ? PVR_USER_GRID_WAITS : 0);
		if (random_below(5) == 0) {     /* nothing in one direction: nothing at all */
			s.groups[random_below(3)] = 0;
			CHECK(pvr_grid_dispatch(&grid, &s, say) == PVR_OK);
			s = a->s;
		}
		if (random_below(3) == 0) {     /* what is said here does not count then */
			s.arguments = a->s.arguments = memory_put(a->s.groups, 3);
			memset(s.groups, 0xee, sizeof(s.groups));
		}
		WITH_ROOM(&rooms, result, pvr_grid_dispatch(&grid, &s, say));
		CHECK(result == PVR_OK);
		waits = false;
		made++;
	}
	if (n == 30) {
		WITH_ROOM(&rooms, result, pvr_grid_barrier(&grid, say));
	}
	WITH_ROOM(&rooms, result, pvr_grid_end(&grid, &job, say));
	CHECK(result == PVR_OK && job.queue == PVR_USER_COMPUTE && job.size == sizeof(job));
	CHECK(walk_grid(job.grid.list, &parts, look, &n, &fences) == n);
	CHECK(fences == (n == 0 ? 1u : 2u));
	CHECK(n < 1000 || job.grid.scratch == 4000);
	CHECK(job.grid.flags == flags && (n < 1000 || flags == PVR_USER_GRID_FLAGS));
}

static void
test_refused(void)
{
	static struct pvr_bindings b;
	const struct pvr_dispatch_state good = { .kernel = &kernel[3], .bindings = &b, .groups = { 1, 1, 1 }, .size = { 8, 1, 1 },
		.group_memory = 0xb900000000ull, .group_bytes = 512 };
	struct pvr_say say_ = { 0 }, *say = &say_;
	struct pvr_dispatch_state s = good;
	enum pvr_result result;

	pvr_grid_begin(&grid, &rooms, &parts);
#define REFUSED(change) do { s = good; change; say->why = NULL; \
	CHECK(pvr_grid_dispatch(&grid, &s, say) == PVR_NO && say->why != NULL && !grid.running); } while (0)
	REFUSED(s.group_memory = 0);
	REFUSED(s.group_bytes = 496);
	REFUSED(s.group_bytes = 520);
	REFUSED(s.size[0] = 1025);
	REFUSED(s.size[1] = 0);
	REFUSED((s.size[0] = 64, s.size[1] = 17));
	REFUSED(s.arguments = 0xb800000002ull);
	REFUSED(s.arguments = 1ull << 40);
	REFUSED(s.kernel = &kernel[7]);
	s = good;
	WITH_ROOM(&rooms, result, pvr_grid_dispatch(&grid, &s, say));
	CHECK(result == PVR_OK && grid.running);

	/* memory of its own, and nobody is told where */
	struct fake lone;
	struct pvr_shader placed;
	struct pvr_kernel made;

	fake_make(&lone, 1, 0);
	lone.program.group_bytes = 64;
	WITH_ROOM(&rooms, result, pvr_shader_place(&placed, &lone.program, &rooms, say));
	CHECK(result == PVR_OK && pvr_kernel_make(&made, &placed, &parts, &rooms, say) == PVR_NO);
}

/* a shader that asks for everything there is to know about its place, as a grid and as a part of one */
static const enum pvr_shared_kind place_kinds[] = {
	PVR_SHARED_GROUP_SIZE, PVR_SHARED_GROUPS, PVR_SHARED_GRID, PVR_SHARED_FIRST_GROUP, PVR_SHARED_FIRST_INSTANCE,
};
#define PLACE_KINDS     (sizeof(place_kinds) / sizeof(place_kinds[0]))

static void
place_look(const struct seen_dispatch *seen, uint32_t n, void *with)
{
	static const uint32_t want[2][PLACE_KINDS][3] = {
		{ { 8, 4, 2 }, { 5, 6, 7 }, { 40, 24, 14 }, { 0, 0, 0 }, { 0, 0, 0 } },
		{ { 8, 4, 2 }, { 11, 12, 13 }, { 85, 46, 25 }, { 1, 2, 3 }, { 21, 22, 23 } },
	};

	CHECK(n < 2);
	CHECK(seen->groups[0] == 5 && seen->groups[1] == 6 && seen->groups[2] == 7);
	CHECK(memcmp(seen->shared.word, want[n], sizeof(want[n])) == 0);
	++*(uint32_t *)with;
}

static void
test_parts(void)
{
	static struct pvr_bindings b;
	const struct pvr_part part = { .groups = { 11, 12, 13 }, .instances = { 85, 46, 25 }, .first_group = { 1, 2, 3 }, .first_instance = { 21, 22, 23 } };
	struct pvr_say say_ = { 0 }, *say = &say_;
	struct pvr_dispatch_state s;
	struct pvr_shader placed;
	struct pvr_kernel asks;
	struct pvr_user_job job;
	struct fake fake;
	enum pvr_result result;
	uint32_t looked = 0, fences;

	fake_make(&fake, 3, 0);
	fake.program.shared_words = 3 * PLACE_KINDS;
	for (uint32_t i = 0; i < PLACE_KINDS; i++) {
		fake.program.shared[fake.program.n_shared++] = (struct pvr_shared){ .kind = place_kinds[i], .at = 3 * i, .words = 3 };
	}
	WITH_ROOM(&rooms, result, pvr_shader_place(&placed, &fake.program, &rooms, say));
	CHECK(result == PVR_OK);
	WITH_ROOM(&rooms, result, pvr_kernel_make(&asks, &placed, &parts, &rooms, say));
	CHECK(result == PVR_OK);
	s = (struct pvr_dispatch_state){ .kernel = &asks, .bindings = &b, .groups = { 5, 6, 7 }, .size = { 8, 4, 2 } };
	pvr_grid_begin(&grid, &rooms, &parts);
	WITH_ROOM(&rooms, result, pvr_grid_dispatch(&grid, &s, say));
	CHECK(result == PVR_OK);
	s.part = &part;
	WITH_ROOM(&rooms, result, pvr_grid_dispatch(&grid, &s, say));
	CHECK(result == PVR_OK);
	/* how big the grid is only the core reads then */
	s.arguments = 0xb800000000ull;
	CHECK(pvr_grid_dispatch(&grid, &s, say) == PVR_NO);
	s.part = NULL;
	CHECK(pvr_grid_dispatch(&grid, &s, say) == PVR_NO);
	s.part = &part;
	s.kernel = &kernel[0];
	CHECK(pvr_grid_dispatch(&grid, &s, say) == PVR_NO);
	WITH_ROOM(&rooms, result, pvr_grid_end(&grid, &job, say));
	CHECK(result == PVR_OK && walk_grid(job.grid.list, &parts, place_look, &looked, &fences) == 2 && looked == 2);
}

/* what the kernel is told of the shaders: 128 instances of a group are in one task, and nobody in it waits for another */
static void
test_told(void)
{
	static const struct { uint32_t kernel, instances, flags; } told[] = {
		{ 5, 128, 0 }, { 5, 130, PVR_USER_GRID_WAITS }, { 4, 256, 0 }, { 6, 1, PVR_USER_GRID_ATOMICS }, { 6, 256, PVR_USER_GRID_ATOMICS },
	};
	static struct pvr_bindings b;

	for (uint32_t i = 0; i < sizeof(told) / sizeof(told[0]); i++) {
		const struct pvr_dispatch_state s = { .kernel = &kernel[told[i].kernel], .bindings = &b, .groups = { 1, 1, 1 },
			.size = { told[i].instances, 1, 1 }, .group_memory = 0xb900000000ull, .group_bytes = 512 };
		struct pvr_user_job job;
		enum pvr_result result;

		pvr_grid_begin(&grid, &rooms, &parts);
		WITH_ROOM(&rooms, result, pvr_grid_dispatch(&grid, &s, say));
		CHECK(result == PVR_OK);
		WITH_ROOM(&rooms, result, pvr_grid_end(&grid, &job, say));
		CHECK(result == PVR_OK && job.grid.flags == told[i].flags);
	}
}

void
test_grids(void)
{
	memory_begin(&rooms);
	asked = calloc(DISPATCHES, sizeof(*asked));
	CHECK(asked != NULL);
	kernels_make();
	test_many(0);
	test_many(1);
	test_many(30);
	test_many(DISPATCHES);
	test_told();
	test_refused();
	test_parts();
	free(asked);
}
