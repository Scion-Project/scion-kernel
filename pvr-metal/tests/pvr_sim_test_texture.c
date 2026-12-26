/* SPDX-License-Identifier: MIT-0 */
/* The simulator's images: states as state/ makes them, texels where a shader looks for them, and what has to stop a run. */
#include "pvr_sim_test.h"

#include "pvr_image.h"
#include "pvr_layout.h"
#include "pvr_sampler.h"

#define STATES_AT       0xf000000000ull
#define TEXELS_AT       0x1200000000ull
#define IMAGE_HANDLE    4u
#define SAMPLER_HANDLE  9u

static uint32_t states[64];
static uint8_t texels[4096];

static void *
place(uint64_t address, unsigned bytes)
{
	if (address >= STATES_AT && address - STATES_AT + bytes <= sizeof(states)) {
		return (uint8_t *)states + (address - STATES_AT);
	}
	if (address >= TEXELS_AT && address - TEXELS_AT + bytes <= sizeof(texels)) {
		return texels + (address - TEXELS_AT);
	}
	return NULL;
}

static bool
texture_read(void *owner, uint64_t address, void *out, unsigned bytes)
{
	const void *from = place(address, bytes);

	(void)owner;
	if (from != NULL) {
		memcpy(out, from, bytes);
	}
	return from != NULL;
}

static bool
texture_write(void *owner, uint64_t address, const void *in, unsigned bytes)
{
	void *to = place(address, bytes);

	(void)owner;
	if (to != NULL) {
		memcpy(to, in, bytes);
	}
	return to != NULL;
}

static uint32_t f(float v) { uint32_t w; memcpy(&w, &v, 4); return w; }
static float result(unsigned i) { float v; memcpy(&v, &sim.temp[16 + i].value, 4); return v; }

static struct pvr_image
flat(enum pvr_pixel pixel, uint32_t width, uint32_t height)
{
	return (struct pvr_image){ .type = PVR_IMAGE_2D, .pixel = pixel, .width = width, .height = height, .depth = 1, .layers = 1,
		.levels = 1, .level_count = 1, .swizzle = { 0, 1, 2, 3 }, .address = TEXELS_AT };
}

/* the states in memory, their handles and the pack word in shared 0 to 2, `n` temporaries filled */
static void
with(const struct pvr_image *image, const struct pvr_sampler *sampler, unsigned n, const uint32_t *values)
{
	memset(states, 0, sizeof(states));
	CHECK(pvr_image_state(image, states + 4u * IMAGE_HANDLE));
	CHECK(pvr_sampler_state(sampler, states + 4u * SAMPLER_HANDLE));
	start(n, values);
	sim.memory = (struct pvr_sim_memory){ NULL, texture_read, texture_write };
	pvr_sim_give(&sim.shared[0], IMAGE_HANDLE);
	pvr_sim_give(&sim.shared[1], SAMPLER_HANDLE);
	pvr_sim_give(&sim.shared[2], pvr_pixel_info(image->pixel)->pack);
}

static struct pvr_instruction
look(enum pvr_texture_op op, unsigned axes, bool as_float)
{
	struct pvr_instruction in = pvr_make_texture(op, temp(16), temp(0), shared(0), shared(1));

	in.field[PVR_AXES] = axes - 1u;
	in.field[PVR_AS_FLOAT] = as_float;
	in.field[PVR_LOD_HOW] = PVR_LOD_GIVEN;
	in.field[PVR_LOD_BANK] = PVR_BANK_NONE;
	in.field[PVR_LOD_EACH] = 1;
	in.field[PVR_PARTS] = op == PVR_TEXTURE_GATHER ? 0 : 3;
	return in;
}

static void
looked(struct pvr_instruction in)
{
	program_words = 0;
	put_with(in, PVR_ISSUE_FINE0, 1, 0);
	put_with(pvr_make_move(temp(30), temp(16)), PVR_ISSUE_SYNC0, 0, 0);
	end(1);
}

#define GOES() do { \
	if (!run()) { \
		fprintf(stderr, "%s: line %d: stopped: %s\n", __FILE__, __LINE__, sim.wrong); \
		exit(1); \
	} \
} while (0)
#define NEAR(i, value) do { if (fabsf(result(i) - (value)) >= 1e-5f) fprintf(stderr, "%g\n", (double)result(i)); CHECK(fabsf(result(i) - (value)) < 1e-5f); } while (0)

static struct pvr_sampler
linear(enum pvr_address_mode mode)
{
	return (struct pvr_sampler){ .mag_linear = true, .min_linear = true, .mip_linear = true, .address = { mode, mode, mode },
		.compare = PVR_SAMPLER_ALWAYS, .border = PVR_BORDER_WHITE, .anisotropy = 1, .most_level = 15.0f };
}

/* 4 x 4 floats: the value is x + 10 y; level 1 behind them, 2 x 2, all 100; level 2, 200 */
static struct pvr_image
steps(void)
{
	struct pvr_image image = flat(PVR_PIXEL_R32_FLOAT, 4, 4);
	struct pvr_layout l;

	CHECK(pvr_layout_make(&l, image.pixel, (struct pvr_size){ 4, 4, 1 }, false, 3));
	for (uint32_t level = 0; level < 3; level++) {
		for (uint32_t i = 0; i < 16u >> 2 * level; i++) {
			uint32_t side = 4u >> level;
			float value = level == 0 ? (float)(i % side + 10 * (i / side)) : 100.0f * (float)level;

			memcpy(texels + pvr_layout_texel(&l, level, i % side, i / side, 0), &value, 4);
		}
	}
	image.levels = image.level_count = 3;
	return image;
}

static void
test_filters(void)
{
	struct pvr_image image = steps();
	struct pvr_sampler s = linear(PVR_ADDRESS_CLAMP);
	struct pvr_instruction in = look(PVR_TEXTURE_SAMPLE, 2, true);

	/* halfway between (1, 2) and its neighbours to the right and below */
	with(&image, &s, 3, (const uint32_t[]){ f(0.5f), f(0.75f), f(0.0f) });
	looked(in);
	GOES();
	NEAR(0, 26.5f);
	CHECK(result(1) == 0.0f && result(2) == 0.0f && result(3) == 1.0f);
	/* at the corner, by how it goes on there */
	with(&image, &s, 3, (const uint32_t[]){ f(0.0f), f(0.125f), f(0.0f) });
	looked(in);
	GOES();
	NEAR(0, 0.0f);
	s = linear(PVR_ADDRESS_REPEAT);
	with(&image, &s, 3, (const uint32_t[]){ f(0.0f), f(0.125f), f(0.0f) });
	looked(in);
	GOES();
	NEAR(0, 1.5f);
	s = linear(PVR_ADDRESS_BORDER);
	with(&image, &s, 3, (const uint32_t[]){ f(0.0f), f(0.125f), f(0.0f) });
	looked(in);
	GOES();
	NEAR(0, 0.5f);
	/* mirrored: 1.125 is 0.875, the middle of the last texel */
	s = linear(PVR_ADDRESS_MIRROR);
	with(&image, &s, 3, (const uint32_t[]){ f(1.125f), f(-0.125f), f(0.0f) });
	looked(in);
	GOES();
	NEAR(0, 3.0f);
	s = linear(PVR_ADDRESS_MIRROR_CLAMP);
	with(&image, &s, 3, (const uint32_t[]){ f(-0.375f), f(7.0f), f(0.0f) });
	looked(in);
	GOES();
	NEAR(0, 31.0f);
	/* the nearest */
	s = linear(PVR_ADDRESS_REPEAT);
	s.mag_linear = false;
	with(&image, &s, 3, (const uint32_t[]){ f(-0.2f), f(0.49f), f(0.0f) });
	looked(in);
	GOES();
	NEAR(0, 13.0f);
}

static void
test_levels(void)
{
	struct pvr_image image = steps();
	struct pvr_sampler s = linear(PVR_ADDRESS_CLAMP);
	struct pvr_instruction in = look(PVR_TEXTURE_SAMPLE, 2, true);
	const uint32_t values[] = { f(0.125f), f(0.125f), f(1.25f) };

	with(&image, &s, 3, values);
	looked(in);
	GOES();
	NEAR(0, 125.0f);
	s.bias = 0.5f;
	with(&image, &s, 3, values);
	looked(in);
	GOES();
	NEAR(0, 175.0f);
	s.bias = 0.0f;
	s.most_level = 1.0f;
	with(&image, &s, 3, values);
	looked(in);
	GOES();
	NEAR(0, 100.0f);
	s.most_level = 15.0f;
	s.mip_linear = false;
	with(&image, &s, 3, values);
	looked(in);
	GOES();
	NEAR(0, 100.0f);
	/* the same for all of them; and by slopes: two texels from one to the next, level 1 */
	with(&image, &s, 2, values);
	pvr_sim_give(&sim.shared[3], f(2.0f));
	in.field[PVR_LOD_EACH] = 0;
	in.field[PVR_LOD_BANK] = PVR_BANK_SHARED;
	in.field[PVR_LOD] = 3;
	looked(in);
	GOES();
	NEAR(0, 200.0f);
	with(&image, &s, 6, (const uint32_t[]){ f(0.125f), f(0.125f), f(0.25f), f(0.0f), f(0.0f), f(0.5f) });
	in.field[PVR_LOD_BANK] = PVR_BANK_NONE;
	in.field[PVR_LOD] = 0;
	in.field[PVR_LOD_HOW] = PVR_LOD_GRADIENTS;
	looked(in);
	GOES();
	NEAR(0, 100.0f);
	/* only the second level seen: what a shader calls level 0 */
	image.first_level = 1;
	image.level_count = 1;
	s = linear(PVR_ADDRESS_BORDER);
	in = look(PVR_TEXTURE_SAMPLE, 2, true);
	with(&image, &s, 3, (const uint32_t[]){ f(0.875f), f(0.875f), f(0.0f) });
	looked(in);
	GOES();
	NEAR(0, 56.6875f);
}

static void
test_gathers(void)
{
	struct pvr_image image = steps();
	struct pvr_sampler s = linear(PVR_ADDRESS_CLAMP);
	struct pvr_instruction in = look(PVR_TEXTURE_GATHER, 2, true);

	with(&image, &s, 3, (const uint32_t[]){ f(0.5f), f(0.5f), f(0.0f) });
	looked(in);
	GOES();
	CHECK(result(0) == 11.0f && result(1) == 12.0f && result(2) == 21.0f && result(3) == 22.0f);
	/* one to the right, one up */
	in.field[PVR_OFFSETS] = 1;
	with(&image, &s, 4, (const uint32_t[]){ f(0.5f), f(0.5f), f(0.0f), PVR_OFFSET(0, 1) | PVR_OFFSET(1, -1) });
	looked(in);
	GOES();
	CHECK(result(0) == 2.0f && result(1) == 3.0f && result(2) == 12.0f && result(3) == 13.0f);
	/* 12 against each: less */
	in.field[PVR_OFFSETS] = 0;
	in.field[PVR_COMPARES] = 1;
	s.compare = PVR_SAMPLER_LESS;
	image.levels = image.level_count = 1;
	with(&image, &s, 4, (const uint32_t[]){ f(0.5f), f(0.5f), f(12.0f), f(0.0f) });
	looked(in);
	GOES();
	CHECK(result(0) == 0.0f && result(1) == 0.0f && result(2) == 1.0f && result(3) == 1.0f);
	/* and filtered */
	in = look(PVR_TEXTURE_SAMPLE, 2, true);
	in.field[PVR_COMPARES] = 1;
	in.field[PVR_PARTS] = 0;
	looked(in);
	GOES();
	NEAR(0, 0.5f);
}

static void
test_fetches(void)
{
	struct pvr_image image = flat(PVR_PIXEL_RGBA8_UINT, 3, 2);
	struct pvr_instruction in = look(PVR_TEXTURE_SAMPLE, 2, false);
	struct pvr_layout l;

	memset(texels, 0x77, sizeof(texels));
	image.array = true;
	image.layers = 2;
	CHECK(pvr_layout_make(&l, image.pixel, (struct pvr_size){ 3, 2, 1 }, false, 1));
	memcpy(texels + l.layer + pvr_layout_texel(&l, 0, 2, 1, 0), &(uint32_t){ 0x44332211 }, 4);
	in.field[PVR_FETCH] = 1;
	in.field[PVR_LAYER] = 1;
	with(&image, &pvr_sampler_fetch, 4, (const uint32_t[]){ 2, 1, 1, 0 });
	looked(in);
	GOES();
	CHECK(sim.temp[16].value == 0x11 && sim.temp[17].value == 0x22 && sim.temp[18].value == 0x33 && sim.temp[19].value == 0x44);
	/* outside of it, everywhere: 0 */
	for (unsigned way = 0; way < 4; way++) {
		uint32_t at[4] = { way == 0 ? 3 : way == 3 ? UINT32_MAX : 2, way == 1 ? 2 : 1, way == 2 ? 2 : 1, 0 };

		with(&image, &pvr_sampler_fetch, 4, at);
		looked(in);
		GOES();
		CHECK(sim.temp[16].value == 0 && sim.temp[19].value == 0);
	}
	with(&image, &pvr_sampler_fetch, 4, (const uint32_t[]){ 2, 1, 1, 1 });
	looked(in);
	stops("a level the image does not have");
	in.field[PVR_AS_FLOAT] = 1;
	in.field[PVR_AXES] = 0;
	with(&image, &pvr_sampler_fetch, 4, (const uint32_t[]){ 2, 1, 0, 0 });
	looked(in);
	stops("not what the instruction takes it for");
}

/* each side of a cube has its number; layers of cubes, too */
static void
test_cubes(void)
{
	static const float way[6][3] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
	struct pvr_image image = flat(PVR_PIXEL_R32_FLOAT, 1, 1);
	struct pvr_sampler s = linear(PVR_ADDRESS_CLAMP);
	struct pvr_instruction in = look(PVR_TEXTURE_SAMPLE, 3, true);

	image.type = PVR_IMAGE_CUBE;
	image.array = true;
	image.layers = 2;
	s.mag_linear = false;
	for (unsigned side = 0; side < 12; side++) {
		memcpy(texels + side * PVR_LAYER_ALIGN, &(float){ (float)side }, 4);
	}
	in.field[PVR_LAYER] = 1;
	for (unsigned side = 0; side < 12; side++) {
		with(&image, &s, 5, (const uint32_t[]){ f(way[side % 6][0]), f(way[side % 6][1]), f(way[side % 6][2]), f((float)(side / 6)), f(0.0f) });
		looked(in);
		GOES();
		NEAR(0, (float)side);
	}
}

/* beyond the edge of a cube is the side behind it, beyond its corner the three around it; and slopes go over an edge */
static void
test_cube_edges(void)
{
	/* a texel is 10 * side + x + 2 y: +z is 40, the left of +x (its right neighbour) 0, +y above both 20 */
	static const struct { float way[3], is; } looks[] = {
		{ { 1, 0.5f, 1 }, (41 + 0) / 2.0f }, { { 1, -0.5f, 1 }, (43 + 2) / 2.0f }, { { -0.5f, 1, 1 }, (40 + 22) / 2.0f },
		{ { -1, 0.5f, 1 }, (40 + 11) / 2.0f }, { { 0.5f, -1, 1 }, (43 + 31) / 2.0f }, { { 1, 0.5f, -1 }, (50 + 1) / 2.0f },
		{ { 1, 1, 1 }, (41 + 0 + 23) / 3.0f }, { { 0.5f, 0.5f, 1 }, 41 },
	};
	struct pvr_image image = flat(PVR_PIXEL_R32_FLOAT, 2, 2);
	struct pvr_sampler s = linear(PVR_ADDRESS_CLAMP);
	struct pvr_instruction in = look(PVR_TEXTURE_SAMPLE, 3, true);
	static const uint32_t nothing[1][3];
	static struct pvr_sim quad[4];
	struct pvr_layout l;

	image.type = PVR_IMAGE_CUBE;
	CHECK(pvr_layout_make(&l, image.pixel, (struct pvr_size){ 2, 2, 1 }, false, 1));
	for (uint32_t i = 0; i < 24; i++) {
		memcpy(texels + i / 4u * l.layer + pvr_layout_texel(&l, 0, i & 1u, i >> 1 & 1u, 0), &(float){ (float)(10u * (i / 4u) + i % 4u) }, 4);
	}
	for (unsigned i = 0; i < sizeof(looks) / sizeof(looks[0]); i++) {
		with(&image, &s, 4, (const uint32_t[]){ f(looks[i].way[0]), f(looks[i].way[1]), f(looks[i].way[2]), f(0.0f) });
		looked(in);
		GOES();
		NEAR(0, looks[i].is);
	}
	/* four pixels across the edge between +z and +x, close to each other: level 0 for all, and not the smallest there is */
	image.levels = image.level_count = 2;
	CHECK(pvr_layout_make(&l, image.pixel, (struct pvr_size){ 2, 2, 1 }, false, 2));
	for (uint32_t i = 0; i < 30; i++) {
		uint32_t at = i < 24 ? i / 4u * l.layer + pvr_layout_texel(&l, 0, i & 1u, i >> 1 & 1u, 0) :
		    (i - 24u) * l.layer + pvr_layout_texel(&l, 1, 0, 0, 0);

		memcpy(texels + at, &(float){ i < 24 ? 1.0f : 100.0f }, 4);
	}
	in.field[PVR_LOD_HOW] = PVR_LOD_OWN;
	in.field[PVR_LOD_EACH] = 0;
	in.field[PVR_OF_FRAGMENT] = 1;
	with(&image, &s, 3, (const uint32_t[]){ 0, f(0.5f), 0 });
	sim.coefficient = nothing;
	looked(in);
	for (unsigned i = 0; i < 4; i++) {
		quad[i] = sim;
		pvr_sim_give(&quad[i].temp[0], f(i % 2 != 0 ? 1.0f : 0.9f));
		pvr_sim_give(&quad[i].temp[2], f(i % 2 != 0 ? 0.9f : 1.0f));
	}
	sim.coefficient = NULL;
	CHECK(pvr_sim_run_task(quad, 4, program, program_words));
	for (unsigned i = 0; i < 4; i++) {
		CHECK(fabsf(pvr_sim_as_float(quad[i].temp[16].value) - 1.0f) < 1e-5f);
	}
}

static void
store(uint32_t axes, bool waits)
{
	struct pvr_instruction in = pvr_make_store_texel(temp(24), temp(20));

	program_words = 0;
	put_with(pvr_make_pack(temp(24), temp(4), shared(2)), PVR_ISSUE_FINE1, 0, 0);
	put_with(pvr_make_texel(axes, temp(20), temp(0), shared(0)), PVR_ISSUE_FINE0, waits ? 3 : 2, 0);
	in.field[PVR_WHEN] = PVR_IF_CLEAR;
	put_with(in, PVR_ISSUE_SYNC1, 0, 0);
	end(2);
}

static void
test_stores(void)
{
	struct pvr_image image = flat(PVR_PIXEL_BGRA8_UNORM, 5, 4);
	uint32_t values[8] = { 4, 3, 1, 0, f(1.0f), f(0.5f), f(-2.0f), f(0.2f) }, kept;
	struct pvr_layout l;

	memset(texels, 0xee, sizeof(texels));
	CHECK(pvr_layout_make(&l, image.pixel, (struct pvr_size){ 5, 4, 1 }, false, 1));
	with(&image, &pvr_sampler_fetch, 8, values);
	store(3, true);
	GOES();
	memcpy(&kept, texels + pvr_layout_texel(&l, 0, 4, 3, 0), 4);
	CHECK(kept == 0x33ff8000);
	/* beside the image: nothing is stored */
	memset(texels, 0xee, sizeof(texels));
	values[0] = 5;
	with(&image, &pvr_sampler_fetch, 8, values);
	store(3, true);
	GOES();
	for (unsigned i = 0; i < sizeof(texels); i++) {
		CHECK(texels[i] == 0xee);
	}
	/* a layer; four whole registers */
	image = flat(PVR_PIXEL_RGBA32_UINT, 5, 4);
	image.array = true;
	image.layers = 2;
	values[0] = 4;
	CHECK(pvr_layout_make(&l, image.pixel, (struct pvr_size){ 5, 4, 1 }, false, 1));
	with(&image, &pvr_sampler_fetch, 8, values);
	store(7, true);
	GOES();
	CHECK(memcmp(texels + l.layer + pvr_layout_texel(&l, 0, 4, 3, 0), values + 4, 16) == 0);
	with(&image, &pvr_sampler_fetch, 8, values);
	store(7, false);
	stops("before it was waited for");
	with(&image, &pvr_sampler_fetch, 8, values);
	store(1, true);
	stops("nothing can be stored to like that");
	with(&image, &pvr_sampler_fetch, 8, values);
	pvr_sim_give(&sim.shared[2], 0x32100000u | 1u << 9);
	store(7, true);
	stops("bits that are not known");
}

static void
test_waits(void)
{
	struct pvr_image image = steps();
	struct pvr_sampler s = linear(PVR_ADDRESS_CLAMP);
	const uint32_t values[] = { f(0.5f), f(0.5f), f(0.0f) };

	with(&image, &s, 3, values);
	put_with(look(PVR_TEXTURE_SAMPLE, 2, true), PVR_ISSUE_FINE0, 0, 0);
	put_with(pvr_make_move(temp(30), temp(16)), PVR_ISSUE_SYNC0, 0, 0);
	end(1);
	stops("before its result was waited for");
	/* a coordinate written again while the texture may still look at it */
	with(&image, &s, 3, values);
	put_with(look(PVR_TEXTURE_SAMPLE, 2, true), PVR_ISSUE_FINE0, 0, 0);
	put_with(pvr_make_move(temp(0), PVR_ZERO), PVR_ISSUE_SYNC0, 0, 0);
	end(1);
	stops("may not have read yet");
	/* and the result of one while another is on its way there */
	with(&image, &s, 3, values);
	put_with(look(PVR_TEXTURE_SAMPLE, 2, true), PVR_ISSUE_FINE0, 0, 0);
	put_with(look(PVR_TEXTURE_SAMPLE, 2, true), PVR_ISSUE_FINE0, 0, 0);
	end(1);
	stops("while another result is on its way");
}

void
test_textures(void)
{
	test_filters();
	test_levels();
	test_gathers();
	test_fetches();
	test_cubes();
	test_cube_edges();
	test_stores();
	test_waits();
}
