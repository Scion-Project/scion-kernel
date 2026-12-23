/* SPDX-License-Identifier: MIT-0 */
/*
 * The kernel's first picture (drivers/gpu/pvr/job/hakios.pvr_triangle_job.h) on a computer: its words read back by the
 * reader of pvr-metal/tests, its shaders run on the simulated core, the triangle they give coloured pixel by pixel, and
 * the job's own look at the result. Then results that are wrong in every way a phone could make them.
 * Run by tools/pvr-triangle-test.sh.
 */
#include <math.h>
#include "pvr_stream_test.h"
#include "pvr_triangle_core.h"
#include "hakios.pvr_take.h"
#include "hakios.pvr_triangle_job.h"

unsigned checks;

#define TARGET_VA       (PVR_HEAP_GENERAL_BASE + 0x700000000ull)

static struct pvr_rooms rooms;
static uint8_t written[PVR_TRIANGLE_PIECES][PVR_TRIANGLE_PIECE / 4];
static uint32_t *image;
static struct pvr_triangle_target target;

static void
put(void *ctx, uint32_t piece, uint32_t off, uint32_t word)
{
	struct pvr_room *r = &rooms.room[piece];

	(void)ctx;
	CHECK(piece < PVR_TRIANGLE_PIECES && (off & 3) == 0 && off < PVR_TRIANGLE_PIECE && !written[piece][off / 4]);
	written[piece][off / 4] = 1;
	memcpy(r->cpu + off, &word, 4);
	r->used = off + 4 > r->used ? off + 4 : r->used;
}

static float
f(uint32_t bits)
{
	float v;

	memcpy(&v, &bits, 4);
	return v;
}

/* a program that starts a shader of fragments: the shader's words, and what else is in the start */
static const uint32_t *
started(uint32_t launch, uint32_t *temps, uint32_t *high)
{
	const uint32_t *w = memory_in(PVR_ROOM_PROGRAMS, launch, 9);

	CHECK((launch & 15) == 0 && launch != 0 && w[8] == 0xf4001002);
	*temps = (w[1] >> 1 & 0x7f) * 2;
	*high = w[1] & ~0xffu;
	return memory_in(PVR_ROOM_SHADERS, w[0] << 2, 1);
}

/* -- the picture, as the core would make it -- */

static uint32_t corner[3][4], orange, blue;
static float place[6];
static uint32_t draws;

static void
one_draw(const struct seen *s, uint32_t n, void *with)
{
	const uint32_t *w, all[2] = { target.width << 16, target.height << 16 };
	uint32_t temps, high;

	(void)n; (void)with;
	draws++;
	CHECK(s->numbers[0] == 3 && s->numbers[1] == 1 && s->numbers[2] == 0 && s->numbers[3] == 0 && !s->indexed && s->shape == 0x200080);
	CHECK(memcmp(s->scissor, all, 8) == 0 && memcmp(s->viewport, all, 8) == 0 && s->samples == 1 && s->outputs == 4 && s->restart == 0);
	/* the program that starts a vertex finds its data four words on */
	w = memory_in(PVR_ROOM_PROGRAMS, s->vertex_data, s->vertex_data_words + 2);
	CHECK(s->vertex_code == s->vertex_data + 16 && s->vertex_data_words == 8);
	CHECK(w[4] == pvr_pds_out(PVR_PDS_INPUTS, 192, 4, 0) && w[5] == pvr_pds_out(PVR_PDS_SHADER, 6, 5, PVR_PDS_LAST | PVR_PDS_TASK));
	CHECK(s->vertex.there[0] && s->vertex.there[1] && !s->vertex.there[2]);
	for (uint32_t i = 0; i < 3; i++) {
		core_vertex(memory_in(PVR_ROOM_SHADERS, w[2] << 2, 1), (w[3] >> 1 & 0x7f) * 2, s->inputs, s->vertex.word, i, corner[i]);
	}
	/* the state: always seen, no depth kept, both sides the same, nothing left out, all tiles */
	CHECK(s->state_words == 23 && s->state[2] == 0x002e0f00 && s->state[3] == 0x0e000000);
	CHECK(s->state[6] == (0x80000000u | (target.width - 1) / 32) && s->state[7] == (target.height - 1) / 32);
	for (uint32_t i = 0; i < 6; i++) {
		place[i] = f(s->state[8 + i]);
	}
	CHECK(s->state[15] >> 24 == 4 && s->state[16] == 0 && (s->state[19] & 3) == 0);
	CHECK((s->record[2] & 0x100) != 0 && (s->record[2] >> 10 & 0xfff) == 0 && s->record[3] == 0 && s->record[0] >> 31 == 0);
	CHECK(s->fragment.there[0] && s->fragment.there[1] && !s->fragment.there[2]);
	w = started(s->record[0] << 4, &temps, &high);
	CHECK(high == 0);
	orange = core_fragment(w, temps, s->fragment.word);
}

static void
ground(const struct pvr_user_background *b)
{
	static struct registers r;
	uint32_t temps, high;
	const uint32_t *w = started(b->launch, &temps, &high);

	CHECK(high == 1u << 16 && b->shared_registers == 2);
	memset(&r, 0, sizeof(r));
	r.n = 2;
	walk_loads(&r, b->shared_code, b->shared_data, b->shared_data_words);
	CHECK(r.there[0] && r.there[1]);
	blue = core_fragment(w, temps, r.word);
}

/* a tile's end puts a pixel's word to memory as the job and the shader say */
static uint32_t
packed(uint32_t pixel, const uint32_t image_words[6])
{
	uint32_t out = 0;

	for (uint32_t i = 0; i < 4; i++) {
		out |= (pixel >> 8 * (image_words[0] >> (10 + 3 * i) & 7) & 0xff) << 8 * i;
	}
	return out;
}

static void
stored(const struct pvr_user_stores *s)
{
	const struct pvr_store one = { .va = target.va, .pack = PVR_PACK_8_8_8_8, .normalised = true, .stride = target.stride };
	uint32_t expect[PVR_TILE_END_WORDS], temps, high;
	const uint32_t n = pvr_tile_end(expect, &one, 1), *w = started(s->program, &temps, &high);

	CHECK(s->images == 1 && temps == 0 && high == 0 && ((uintptr_t)w & 63) == ((uintptr_t)rooms.room[PVR_ROOM_SHADERS].cpu & 63));
	CHECK(memcmp(w, expect, n * 4) == 0);
	CHECK(s->image[0][2] == target.height - 1 && s->image[0][3] == target.width - 1 && s->image[0][5] == target.stride - 1);
	CHECK((s->image[0][0] >> 22 & 1) == 0);
}

/* which side of the line from a to b the point is */
static double
side(const double a[2], const double b[2], double x, double y)
{
	return (b[0] - a[0]) * (y - a[1]) - (b[1] - a[1]) * (x - a[0]);
}

static void
colour(const uint32_t image_words[6])
{
	double at[3][2];

	for (uint32_t i = 0; i < 3; i++) {
		const double w = f(corner[i][3]);
		CHECK(w == 1.0 && f(corner[i][2]) == 0.5f);
		at[i][0] = place[0] + place[1] * (f(corner[i][0]) / w);
		at[i][1] = place[2] + place[3] * (f(corner[i][1]) / w);
	}
	CHECK(place[4] == 0 && place[5] == 1);
	for (uint32_t y = 0; y < target.height; y++) {
		for (uint32_t x = 0; x < target.width; x++) {
			const double a = side(at[0], at[1], x + 0.5, y + 0.5), b = side(at[1], at[2], x + 0.5, y + 0.5), c = side(at[2], at[0], x + 0.5, y + 0.5);
			const bool in = (a >= 0 && b >= 0 && c >= 0) || (a <= 0 && b <= 0 && c <= 0);
			image[y * target.stride + x] = packed(in ? orange : blue, image_words);
		}
	}
}

static uint32_t
read_image(void *ctx, uint32_t at)
{
	(void)ctx;
	CHECK(at < target.stride * target.height);
	return image[at];
}

static const char *
look(struct pvr_triangle_seen *seen)
{
	return pvr_triangle_look(&target, read_image, NULL, seen);
}

static void
test_picture(uint32_t width, uint32_t height, uint32_t stride)
{
	struct pvr_triangle_memory m = { .put = put };
	struct pvr_triangle_seen seen;
	struct pvr_user_job job;
	static struct pvr_pass pass;
	const char *why;

	memory_begin(&rooms);
	memory_more(&rooms, PVR_ROOM_RECORDS);          /* not where the heap starts */
	memset(written, 0, sizeof(written));
	for (uint32_t i = 0; i < PVR_TRIANGLE_PIECES; i++) {
		m.va[i] = rooms.room[i].gpu;
	}
	target = (struct pvr_triangle_target){ TARGET_VA, width, height, stride };
	image = malloc((size_t)stride * height * 4);
	CHECK(image != NULL);
	memset(image, 0xa5, (size_t)stride * height * 4);
	memset(&job, 0x5a, sizeof(job));
	CHECK(pvr_triangle_job(&m, &target, &job));
	CHECK(job.queue == PVR_USER_PICTURES && job.size == sizeof(job) && job.vertices.job[0] == 0 && job.pixels.job[3] == 0);
	CHECK(pvr_user_pass_take(&pass, &job.pass) && pass.everywhere && pass.pixel_words == 1 && pass.samples_log2 == 0);
	CHECK(!pass.depth.depth.here && !pass.depth.stencil.here && pass.vertex_shared == 2 && pass.vertex_scratch == 0);
	CHECK((job.pass.root & 15) == 0 && pass.width == width && pass.height == height);
	draws = 0;
	CHECK(walk_draws(job.pass.root, (width + 31) / 32, (height + 31) / 32, one_draw, NULL) == 1 && draws == 1);
	ground(&job.pass.background);
	ground(&job.pass.again);
	stored(&job.pass.end);
	stored(&job.pass.spill);

	why = look(&seen);
	CHECK(why != NULL && strcmp(why, "nothing of it is in memory") == 0 && seen.x == 0 && seen.y == 0 && seen.found == 0xa5a5a5a5);
	colour(job.pass.end.image[0]);
	why = look(&seen);
	if (why != NULL) {
		fprintf(stderr, "%ux%u: %s: %08x at %u, %u\n", width, height, why, seen.found, seen.x, seen.y);
	}
	CHECK(why == NULL && seen.other == 0 && seen.orange + seen.blue == width * height);
	/* 9 / 32 of the picture */
	CHECK(fabs((double)seen.orange / (width * height) - 9.0 / 32) < 1.0 / 32);
}

/* -- pictures that came out wrong -- */

static void
change(uint32_t x, uint32_t y, uint32_t to, const char *what)
{
	struct pvr_triangle_seen seen;
	uint32_t *at = &image[y * target.stride + x];
	const uint32_t was = *at;
	const char *why;

	*at = to;
	why = look(&seen);
	CHECK(what == NULL ? why == NULL : why != NULL && strcmp(why, what) == 0 && seen.x == x && seen.y == y && seen.found == to);
	*at = was;
}

static void
test_wrong(void)
{
	static const char neither[] = "there are pixels that are neither of its colours", moved[] = "the triangle is not where it belongs";
	struct pvr_triangle_seen seen;
	uint32_t *right;
	const size_t bytes = (size_t)target.stride * target.height * 4;
	const uint32_t w = target.width, h = target.height, o = PVR_TRIANGLE_ORANGE, b = PVR_TRIANGLE_BLUE;

	/* one pixel: a component off by one is the core's to choose, by two is not */
	change(w / 2, h / 2, o - 0x01000101, NULL);
	change(w / 2, h / 2, o + 0x0101, NULL);
	change(w / 2, h / 2, o + 0x02, neither);
	change(w / 2, h / 2, o - 0x02000000, neither);
	change(0, 0, b + 0x010101, NULL);
	change(0, 0, b - 0x0200, neither);
	change(w - 1, h - 1, o, moved);
	change(w / 2, h / 2, b, moved);
	/* on the edges either is right, two pixels off it is not */
	for (uint32_t y = h / 8 + 3; y < h * 7 / 8 - 2; y += 7) {
		const double half = (y + 0.5 - h / 8.0) / (h * 0.75) * (w * 0.375);
		const uint32_t left = (uint32_t)(w / 2.0 - half), last = (uint32_t)(w / 2.0 + half);
		change(left, y, o, NULL);
		change(left, y, b, NULL);
		change(last, y, o, NULL);
		change(last, y, b, NULL);
		change(left - 2, y, o, moved);
		change(last + 2, y, o, moved);
		if (half > 3) {
			change(left + 2, y, b, moved);
			change(last - 2, y, b, moved);
		}
	}
	change(w / 2, h / 8 - 2, o, moved);
	change(w / 2, h * 7 / 8 + 2, o, moved);
	change(w / 2, h * 7 / 8 - 3, b, moved);

	right = malloc(bytes);
	CHECK(right != NULL);
	memcpy(right, image, bytes);
	for (uint32_t i = 0; i < target.stride * h; i++) {
		image[i] = b;
	}
	CHECK(strcmp(look(&seen), "there is the ground, and no triangle") == 0 && seen.orange == 0 && seen.blue == w * h);
	/* the wrong way up, and a row of tiles that never came */
	for (uint32_t y = 0; y < h; y++) {
		memcpy(&image[y * target.stride], &right[(h - 1 - y) * target.stride], w * 4);
	}
	CHECK(strcmp(look(&seen), moved) == 0);
	memcpy(image, right, bytes);
	memset(&image[32 * target.stride], 0, 32 * target.stride * 4);
	CHECK(strcmp(look(&seen), neither) == 0 && seen.y == 32 && seen.x == 0 && seen.other == 32 * w);
	free(right);
}

static void
test_refused(void)
{
	static const struct pvr_triangle_target bad[] = {
		{ TARGET_VA + 128, 64, 64, 64 }, { TARGET_VA, 31, 64, 64 }, { TARGET_VA, 64, 31, 64 }, { TARGET_VA, 64, 64, 62 },
		{ TARGET_VA, 64, 64, 65 }, { TARGET_VA, PVR_PASS_SIDE_MOST + 1, 64, PVR_PASS_SIDE_MOST + 2 }, { TARGET_VA, 64, PVR_PASS_SIDE_MOST + 1, 64 },
	};
	const struct pvr_triangle_memory m = { .va = { PVR_HEAP_GENERAL_BASE, PVR_HEAP_PDS_BASE, PVR_HEAP_USC_BASE, PVR_HEAP_LISTS_BASE, PVR_HEAP_RECORDS_BASE } };
	struct pvr_user_job job = { .queue = 7 };

	for (uint32_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		CHECK(!pvr_triangle_job(&m, &bad[i], &job) && job.queue == 7);
	}
}

int
main(void)
{
	static const uint32_t size[][3] = { { 32, 32, 32 }, { 33, 47, 64 }, { 64, 64, 66 }, { 1080, 2424, 1088 }, { 700, 33, 1024 }, { 129, 1000, 130 } };

	for (uint32_t i = 0; i < sizeof(size) / sizeof(size[0]); i++) {
		test_picture(size[i][0], size[i][1], size[i][2]);
		free(image);
	}
	test_picture(200, 160, 256);
	test_wrong();
	free(image);
	test_refused();
	printf("pvr_triangle_test: %u checks, 0 failed\n", checks);
	return 0;
}
