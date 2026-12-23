/* SPDX-License-Identifier: MIT-0 */
/* A pass: what is made of its targets, at its start, at its end and when the core's lists are full. */
#include "pvr_stream_test.h"

static struct pvr_rooms rooms;
static struct pvr_picture picture;
static struct fake fakes[2];
static struct pvr_shader shader[2];
static struct pvr_bindings bindings[2];

static const struct pvr_picture_state plain = { .width = 300, .height = 200,
	.target = { [0] = { .pixel = PVR_PIXEL_BGRA8_UNORM, .starts = PVR_START_CLEAR, .stores = true, .image = { 0xb800010000ull, 0 } } } };

/* the job a state becomes, with nothing drawn */
static struct pvr_user_job
job_of(const struct pvr_picture_state *s)
{
	struct pvr_user_job job;
	enum pvr_result result;

	WITH_ROOM(&rooms, result, pvr_picture_begin(&picture, s, &rooms, say));
	CHECK(result == PVR_OK);
	WITH_ROOM(&rooms, result, pvr_picture_end(&picture, &job, say));
	CHECK(result == PVR_OK && job.queue == PVR_USER_PICTURES && job.size == sizeof(job));
	CHECK(job.pass.width == s->width && job.pass.height == s->height && job.pass.samples_log2 == s->samples_log2);
	CHECK(walk_draws(job.pass.root, (s->width + 31) / 32, (s->height + 31) / 32, NULL, NULL) == 0);
	return job;
}

/* ... and with a draw whose fragment shader has atomics */
static void
test_atomics(void)
{
	struct pvr_user_job job;
	enum pvr_result result;

	WITH_ROOM(&rooms, result, pvr_picture_begin(&picture, &plain, &rooms, say));
	CHECK(result == PVR_OK);
	picture.list.fragment_atomics = true;
	WITH_ROOM(&rooms, result, pvr_picture_end(&picture, &job, say));
	CHECK(result == PVR_OK && job.pass.flags == (PVR_USER_EVERYWHERE | PVR_USER_PASS_ATOMICS));
}

static bool
refused(const struct pvr_picture_state *s)
{
	struct pvr_say say = { 0 };
	const struct pvr_rooms was = rooms;

	return pvr_picture_begin(&picture, s, &rooms, &say) == PVR_NO && say.why != NULL && memcmp(&was, &rooms, sizeof(was)) == 0;
}

/* one image of the end of a tile, and the program that starts what stores it */
static void
look_stores(const struct pvr_user_stores *got, const struct pvr_store *want, uint32_t n, uint32_t width, uint32_t height)
{
	uint32_t w[PVR_TILE_END_WORDS], image[6];
	const uint32_t words = pvr_tile_end(w, want, n), *launch = memory_in(PVR_ROOM_PROGRAMS, got->program, 9);

	CHECK(got->images == n && launch[1] == 0);
	CHECK(memcmp(memory_in(PVR_ROOM_SHADERS, launch[0] << 2, words), w, words * 4) == 0);
	for (uint32_t i = 0; i < n; i++) {
		pvr_target_image(image, &want[i], width, height);
		CHECK(memcmp(got->image[i], image, sizeof(image)) == 0);
	}
}

static void
test_targets(void)
{
	const struct pvr_store bgra = { .va = 0xb800010000ull, .pack = PVR_PACK_8_8_8_8, .normalised = true, .swizzle = { 2, 1, 0, 3 } };
	const struct pvr_store half = { .va = 0xb800200000ull, .pack = PVR_PACK_F16_F16_F16_F16, .halves = true, .word = 1, .swizzle = { 0, 1, 2, 3 } };
	const struct pvr_store wide = { .va = 0xb800300000ull, .stride = 320, .pack = PVR_PACK_32, .word = 3, .swizzle = { 0, 5, 5, 5 } };
	struct pvr_picture_state s = plain;
	struct pvr_user_job job;
	struct pvr_store all[8];
	uint8_t at[PVR_STORES_MOST];

	job = job_of(&s);
	look_stores(&job.pass.end, &bgra, 1, 300, 200);
	look_stores(&job.pass.spill, &bgra, 1, 300, 200);
	CHECK(job.pass.flags == PVR_USER_EVERYWHERE && job.pass.pixel_words == 1 && job.pass.background.launch == 0);

	/* one that is not kept: nothing at the end, but all of them when the lists are full */
	s.target[2] = (struct pvr_picture_target){ .pixel = PVR_PIXEL_RGBA16_FLOAT, .image = { half.va, 0 } };
	s.target[5] = (struct pvr_picture_target){ .pixel = PVR_PIXEL_R32_UINT, .starts = PVR_START_IMAGE, .stores = true, .image = { wide.va, 320 } };
	CHECK(pvr_picture_words(&s, at) == 4 && at[0] == 0 && at[2] == 1 && at[5] == 3);
	job = job_of(&s);
	all[0] = bgra; all[1] = wide;
	look_stores(&job.pass.end, all, 2, 300, 200);
	all[1] = half; all[2] = wide;
	look_stores(&job.pass.spill, all, 3, 300, 200);
	CHECK(job.pass.pixel_words == 4 && job.pass.flags == PVR_USER_EVERYWHERE);

	/* the corner of a level that is larger, and a level so small that it is packed */
	s = plain;
	s.target[0].image = (struct pvr_target_place){ bgra.va + 4, 0, 1024, 2048 };
	all[0] = bgra;
	all[0].va += 4;
	all[0].width = 1024;
	all[0].height = 2048;
	job = job_of(&s);
	look_stores(&job.pass.end, all, 1, 300, 200);
	CHECK((job.pass.end.image[0][0] >> 24 & 31) == 10 && job.pass.end.image[0][5] == 1023 && job.pass.end.image[0][3] == 299);

	/* four samples made one, and the four thrown away */
	s = plain;
	s.samples_log2 = 2;
	s.target[0].starts = PVR_START_IMAGE;
	s.target[0].stores = false;
	s.target[0].resolved = (struct pvr_target_place){ 0xb800400000ull, 0 };
	job = job_of(&s);
	all[0] = bgra;
	all[0].va = 0xb800400000ull;
	all[0].averages = true;
	look_stores(&job.pass.end, all, 1, 300, 200);
	look_stores(&job.pass.spill, &bgra, 1, 300, 200);
	CHECK(job.pass.flags == PVR_USER_EVERYWHERE);
	/* ... and kept */
	s.target[0].stores = true;
	job = job_of(&s);
	all[1] = all[0];
	all[0] = bgra;
	look_stores(&job.pass.end, all, 2, 300, 200);
}

static void
test_flags(void)
{
	struct pvr_picture_state s = plain;
	struct pvr_user_job job;

	/* what is there and stays where nothing is drawn */
	s.target[0].starts = PVR_START_IMAGE;
	CHECK(job_of(&s).pass.flags == 0);
	s.depth = (struct pvr_picture_plane){ .here = true, .starts = PVR_START_CLEAR };
	s.depth_address = 0xb801000000ull;
	s.depth_bytes = 12345;
	s.depth_width = 400;
	s.depth_height = 500;
	s.clear_depth = 0.25f;
	job = job_of(&s);
	CHECK(job.pass.flags == PVR_USER_DEPTH && job.pass.depth == s.depth_address && job.pass.depth_bytes == 12345 && job.pass.depth_width == 400 && job.pass.depth_height == 500 && job.pass.depth_clear == 0x3e800000);
	s.depth.stores = true;
	CHECK(job_of(&s).pass.flags == (PVR_USER_DEPTH | PVR_USER_DEPTH_STORES | PVR_USER_EVERYWHERE));
	s.depth.starts = PVR_START_IMAGE;
	CHECK(job_of(&s).pass.flags == (PVR_USER_DEPTH | PVR_USER_DEPTH_STORES | PVR_USER_DEPTH_LOADS));
	s.stencil = (struct pvr_picture_plane){ .here = true, .starts = PVR_START_IMAGE };
	s.stencil_address = 0xb802000000ull;
	s.clear_stencil = 0x5a;
	job = job_of(&s);
	CHECK(job.pass.flags == (PVR_USER_DEPTH | PVR_USER_DEPTH_STORES | PVR_USER_DEPTH_LOADS | PVR_USER_STENCIL | PVR_USER_STENCIL_LOADS));
	CHECK(job.pass.stencil == s.stencil_address && job.pass.stencil_clear == 0x5a);
	s.stencil = (struct pvr_picture_plane){ .here = true, .starts = PVR_START_CLEAR, .stores = true };
	CHECK(job_of(&s).pass.flags == (PVR_USER_DEPTH | PVR_USER_DEPTH_STORES | PVR_USER_DEPTH_LOADS | PVR_USER_STENCIL | PVR_USER_STENCIL_STORES |
	    PVR_USER_EVERYWHERE));
	/* the value as the image has it: halves up, and nothing outside 0 to 1 */
	s.depth_kind = PVR_DEPTH_16;
	s.clear_depth = 0.5f;
	CHECK(job_of(&s).pass.depth_clear == 0x8000);
	s.clear_depth = 7;
	CHECK(job_of(&s).pass.depth_clear == 0xffff);
	s.clear_depth = -7;
	CHECK(job_of(&s).pass.depth_clear == 0);
	s.depth_kind = PVR_DEPTH_24_STENCIL_8;
	s.clear_depth = 1;
	CHECK(job_of(&s).pass.depth_clear == 0xffffff);
}

/* the two shaders for the start of a tile: which, with what, and how much of a pixel they give */
static void
test_starts(void)
{
	struct pvr_picture_state s = plain;
	enum pvr_result result;

	for (uint32_t i = 0; i < 2; i++) {
		fake_make(&fakes[i], 11 * i + 1, i * 90);
		fake_bindings(&bindings[i], i + 5);
		WITH_ROOM(&rooms, result, pvr_shader_place(&shader[i], &fakes[i].program, &rooms, say));
		CHECK(result == PVR_OK);
	}
	s.target[1] = (struct pvr_picture_target){ .pixel = PVR_PIXEL_RGBA32_FLOAT, .image = { 0xb800700000ull, 0 } };
	for (uint32_t samples = 0; samples < 4; samples++) {
		for (uint32_t first = 0; first < 2; first++) {
			struct pvr_user_job job;

			s.samples_log2 = (uint8_t)samples;
			s.start = (struct pvr_picture_start){ &shader[first], &bindings[first] };
			s.again = (struct pvr_picture_start){ &shader[!first], &bindings[!first] };
			job = job_of(&s);
			for (uint32_t k = 0; k < 2; k++) {
				const struct pvr_user_background *b = k == 0 ? &job.pass.background : &job.pass.again;
				const uint32_t which = k ^ first, *launch = memory_in(PVR_ROOM_PROGRAMS, b->launch, 9);
				struct registers r = { .n = b->shared_registers };

				CHECK(launch[0] == shader[which].code >> 2 && launch[1] >> 16 == 0x1f && (launch[1] & 1) == (samples != 0));
				CHECK((launch[1] & 0xfffe) == (fakes[which].program.temps + 1) / 2 * 2);
				CHECK(b->shared_registers == which * 90);
				if (which != 0) {
					walk_loads(&r, b->shared_code, b->shared_data, b->shared_data_words);
				}
				fake_look(&r, &fakes[which], &shader[which], &bindings[which]);
			}
		}
	}
	s.start.shader = &shader[0];
	shader[0].scratch = 592;
	CHECK(refused(&s));
	s.start.shader = NULL;
	s.again.shader = &shader[0];
	CHECK(refused(&s));
}

static void
test_refused(void)
{
	struct pvr_picture_state s;

#define REFUSED(change) do { s = plain; change; CHECK(refused(&s)); } while (0)
	REFUSED(s.width = 0);
	REFUSED(s.width = 8193);
	REFUSED(s.height = 0);
	REFUSED(s.height = 8193);
	REFUSED(s.samples_log2 = 4);
	REFUSED(s.target[0].image.address = 0);
	REFUSED(s.target[0].image.address += 2);
	REFUSED((s.target[0].image.stride = 304, s.target[0].image.address += 128));
	REFUSED(s.target[0].image.stride = 301);
	REFUSED(s.target[0].image.width = 299);
	REFUSED(s.target[0].image.height = 199);
	REFUSED(s.depth_width = 299);
	REFUSED(s.depth_height = 199);
	REFUSED(s.target[0].resolved.address = 0xb800500000ull);
	REFUSED((s.samples_log2 = 1, s.target[0].resolved.address = 0xb800500012ull));
	REFUSED(s.target[0].pixel = PVR_PIXEL_EAC_RG11_UNORM);
	REFUSED(s.depth.here = true);
	REFUSED(s.stencil.here = true);
	s = plain;
	s.target[1] = s.target[2] = s.target[0];
	s.target[1].pixel = s.target[2].pixel = PVR_PIXEL_RGBA32_FLOAT;
	CHECK(refused(&s));
	/* nine stores: five targets kept as they are, and four of them once more with one sample */
	s = plain;
	s.samples_log2 = 1;
	for (uint32_t i = 0; i < 5; i++) {
		s.target[i] = s.target[0];
		s.target[i].resolved.address = i < 3 ? 0xb800600000ull : 0;
	}
	job_of(&s);
	s.target[3].resolved.address = 0xb800600000ull;
	CHECK(refused(&s));
}

static void
test_formats(void)
{
	struct pvr_store store;

	for (uint32_t pixel = 0; pixel < PVR_PIXELS; pixel++) {
		const struct pvr_pixel_info *info = pvr_pixel_info((enum pvr_pixel)pixel);
		const uint32_t words = pvr_pixel_store((enum pvr_pixel)pixel, &store);

		if (words == 0) {
			CHECK(info == NULL || info->pack == PVR_PACK_NONE);
			continue;
		}
		CHECK(words <= 4 && words * 4 >= info->bytes);
		for (uint32_t i = 0; i < 4; i++) {
			CHECK(store.swizzle[i] < words * (store.pack == PVR_PACK_32 || !store.normalised ? 4 : 4) || store.swizzle[i] == 5);
		}
	}
	CHECK(pvr_pixel_store(PVR_PIXEL_RGB10A2_UNORM, &store) == 2 && store.halves && store.normalised);
	CHECK(pvr_pixel_store(PVR_PIXEL_R8_UNORM, &store) == 1 && store.swizzle[0] == 0 && store.swizzle[1] == 5 && !store.srgb);
	CHECK(pvr_pixel_store(PVR_PIXEL_BGRA8_SRGB, &store) == 2 && store.srgb && store.swizzle[0] == 2);
	CHECK(pvr_pixel_store(PVR_PIXEL_RG32_FLOAT, &store) == 2 && store.pack == PVR_PACK_32_32);
}

void
test_pictures(void)
{
	memory_begin(&rooms);
	test_formats();
	test_targets();
	test_flags();
	test_atomics();
	test_starts();
	test_refused();
}
