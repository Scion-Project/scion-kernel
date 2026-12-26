/* SPDX-License-Identifier: MIT-0 */
/*
 * The makers of pvr-metal/stream on this machine: what they write is read back by a reader of its own
 * (pvr_stream_walk.c) and compared with what was asked for. No shader runs but the driver's own small ones, on the
 * simulated core; the words themselves are compared with measured ones by tools/pvr_graphics_test.c and
 * tools/pvr_program_test.c.
 */
#include "pvr_stream_test.h"

#include "hakios.pvr_scratch.h"

#include <math.h>

unsigned checks;

/* -- what a shader is given -- */

static float
half_value(uint32_t h)
{
	const int e = h >> 10 & 31;
	const float m = (float)(h & 1023);

	return (h >> 15 ? -1.0f : 1.0f) * (e == 0 ? ldexpf(m, -24) : ldexpf(1024 + m, e - 25));
}

static uint32_t
one_half(float f)
{
	struct fake fake = { .program = { .shared_words = 2, .n_shared = 1, .shared = fake.shared },
		.shared = { { .kind = PVR_SHARED_BLEND_HALVES, .words = 2 } } };
	struct pvr_bindings b = { .blend_color = { 0, f, 1, -2 } };
	uint32_t word[2];

	pvr_shared_words(word, &fake.program, 0, &b, NULL);
	CHECK((word[0] & 0xffff) == 0 && word[1] == 0xc0003c00);
	return word[0] >> 16;
}

static void
test_halves(void)
{
	for (uint32_t h = 0; h < 0x7bff; h++) {
		const float f = half_value(h), next = half_value(h + 1), middle = f + (next - f) / 2;

		CHECK(one_half(f) == h && one_half(-f) == (h | 0x8000));
		CHECK(one_half(middle) == h + (h & 1));
		CHECK(one_half(nextafterf(middle, 0)) == h && one_half(nextafterf(middle, 1e9f)) == h + 1);
	}
	CHECK(one_half(65504) == 0x7bff && one_half(nextafterf(65520, 0)) == 0x7bff && one_half(65520) == 0x7c00 && one_half(70000) == 0x7c00);
	CHECK(one_half(INFINITY) == 0x7c00 && one_half(-1e30f) == 0xfc00 && (one_half(NAN) & 0x7fff) > 0x7c00 && one_half(1e-30f) == 0);
}

void
test_bindings(void)
{
	static const struct pvr_shared all[] = {
		{ PVR_SHARED_TEXTURE, 5, 0, 1 }, { PVR_SHARED_TEXTURE_SIZE, 5, 1, 4 }, { PVR_SHARED_TEXTURE_PACK, 5, 5, 2 },
		{ PVR_SHARED_SAMPLER, 3, 7, 1 }, { PVR_SHARED_SAMPLER_FETCH, 0, 8, 1 }, { PVR_SHARED_SCRATCH, 0, 9, 2 },
		{ PVR_SHARED_SCRATCH_STRIDE, 0, 11, 1 }, { PVR_SHARED_BLEND_COLOR, 0, 12, 4 }, { PVR_SHARED_GROUPS, 0, 16, 3 },
		{ PVR_SHARED_GROUP_SIZE, 0, 19, 3 }, { PVR_SHARED_GROUP_MEMORY, 0, 22, 2 }, { PVR_SHARED_GROUP_BYTES, 0, 24, 1 },
		/* what nobody has */
		{ PVR_SHARED_BUFFER, 32, 26, 2 }, { PVR_SHARED_TEXTURE, 128, 28, 1 }, { PVR_SHARED_SAMPLER, 16, 29, 1 },
		{ PVR_SHARED_BUFFER_BYTES, 32, 30, 1 },
	};
	struct fake fake = { .program = { .shared_words = 32, .n_shared = sizeof(all) / sizeof(all[0]), .shared = fake.shared } };
	static struct pvr_bindings b;
	const struct pvr_grid_words grid = { .groups = { 1, 2, 3 }, .size = { 4, 5, 6 }, .group_memory = 0xb812345678ull, .group_bytes = 2048 };
	static const uint32_t want[32] = { 77, 640, 480, 6, 9, 13, 1, 55, 66, 0x40000, 0xba, 0x200000, 0x3f800000, 0x3f000000, 0, 0xbf800000,
		1, 2, 3, 4, 5, 6, 0x12345678, 0xb8, 2048 };
	uint32_t word[33] = { [32] = 0x1234 };

	memcpy(fake.shared, all, sizeof(all));
	memset(&b, 0xee, sizeof(b));
	b.texture[5] = (struct pvr_texture_words){ .handle = 77, .size = { 640, 480, 6, 9 }, .pack = { 13, 1 } };
	b.sampler[3] = 55;
	b.sampler_fetch = 66;
	b.scratch = 0xba00040000ull;
	b.blend_color[0] = 1; b.blend_color[1] = 0.5f; b.blend_color[2] = 0; b.blend_color[3] = -1;
	pvr_shared_words(word, &fake.program, 0, &b, &grid);
	CHECK(memcmp(word, want, sizeof(want)) == 0 && word[32] == 0x1234);
	CHECK(pvr_handle(0xf000004560ull) == 0x456);
	test_halves();
}

/* -- shaders -- */

void
test_shaders(void)
{
	static struct pvr_rooms rooms;
	static struct fake fake;
	struct pvr_shader shader;
	struct pvr_say say_ = { 0 }, *say = &say_;
	enum pvr_result result;

	memory_begin(&rooms);
	for (uint32_t n = 0; n <= PVR_SHAREDS_MOST; n += 1 + n / 7) {
		fake_make(&fake, 1000 + n, n);
		WITH_ROOM(&rooms, result, pvr_shader_place(&shader, &fake.program, &rooms, say));
		CHECK(result == PVR_OK && shader.shared_loads == (n + 63) / 64 && (shader.code & 63) == 0);
		CHECK(memcmp(memory_in(PVR_ROOM_SHADERS, shader.code, fake.program.count), fake.words, fake.program.count * 4) == 0);
	}
	/* the core fetches ahead of what it runs: however small the shaders, there is always something behind the last */
	fake_make(&fake, 3, 0);
	for (uint32_t i = 0; i < 2 * PIECE / 64; i++) {
		WITH_ROOM(&rooms, result, pvr_shader_place(&shader, &fake.program, &rooms, say));
		CHECK(result == PVR_OK && PIECE - rooms.room[PVR_ROOM_SHADERS].used >= 256);
	}
	fake_make(&fake, 1, 481);
	CHECK(pvr_shader_place(&shader, &fake.program, &rooms, say) == PVR_NO);
	fake_make(&fake, 1, 4);
	fake.program.scratch_bytes = 16385;
	CHECK(pvr_shader_place(&shader, &fake.program, &rooms, say) == PVR_NO);
	fake.program.scratch_bytes = 1000;
	CHECK(pvr_shader_place(&shader, &fake.program, &rooms, say) == PVR_OK && shader.scratch == 1008);
	fake.program.words = NULL;
	fake.program.wrong = "why";
	CHECK(pvr_shader_place(&shader, &fake.program, &rooms, say) == PVR_NO && strcmp(say->why, "why") == 0);
}

int
main(void)
{
	test_tiny();
	test_bindings();
	test_shaders();
	test_draws();
	test_pictures();
	test_grids();
	printf("pvr-stream-test: %u checks, 0 wrong\n", checks);
	return 0;
}
