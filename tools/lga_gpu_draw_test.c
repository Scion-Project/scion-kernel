/* SPDX-License-Identifier: MIT-0 */
/*
 * drivers/soc/lga/gpu/hakios.lga_gpu_draw.h on a computer: the kernel's first pictures sent the whole way, on the phone of
 * tools/lga_gpu_phone_model.h with tools/pvr_draw_model.h's core. What the job's words mean is tools/pvr_triangle_test.c's
 * to prove; the core here finds them through the page tables and paints the triangle itself, right, wrong, late or not at
 * all. tools/lga-gpu-draw-test.sh builds and runs it, and again against headers with one mistake in each.
 */
#include <stdio.h>

static int checks, failed;
#define CHECK(x) do { checks++; if (!(x)) { failed++; if (failed < 20) printf("lga_gpu_draw_test: FAILED line %d: %s\n", __LINE__, #x); } } while (0)

#include "lga_gpu_phone_model.h"
#include "pvr_program_model.h"
#include "hakios.lga_gpu_draw.h"

static struct lga_gpu_draw d;
static struct pvr_client_memory memory[PVR_CLIENT_MEMORIES];

/* the display's memory: a frame that starts in the middle of a page, and what is around it */
#define FRAME_PA        0xa0003000ull
#define FRAME_PAGE      0xa0000000ull
#define FRAME_BYTES     (1088 * 2424 * 4)
static uint32_t frame[(FRAME_BYTES + 0x8000) / 4];

static struct {
	enum { PAINT, NOTHING, GROUND, LATE, LATE_WRONG } does;
	uint32_t painted, fail_at;
	bool dirty;                             /* what was painted is still in the cache */
	uint32_t width, height, stride;
	uint64_t va;                            /* of the picture */
	uint32_t context;
} core;

static void
pixel(uint32_t x, uint32_t y, uint32_t colour)
{
	uint64_t entry = 0;
	const uint64_t pa = draw_walk(core.context, core.va + 4ull * (y * core.stride + x), false, &entry);

	CHECK((entry >> 1 & 1) == 0);           /* it may write there */
	if (pa >= FRAME_PAGE && pa < FRAME_PAGE + sizeof(frame)) {
		frame[(pa - FRAME_PAGE) / 4] = colour;
	} else {
		CHECK(pa >= fw.reserved_pa + PVR71_MAIN_HEAP && pa < fw.reserved_pa + PVR71_RAW_SIZE);
		mem[(pa - fw.reserved_pa) / 4] = colour;
	}
}

static void
paint(void)
{
	for (uint32_t y = 0; y < core.height; y++) {
		const double down = (y + 0.5) / core.height - 0.125;
		for (uint32_t x = 0; x < core.width; x++) {
			const double off = (x + 0.5) / core.width - 0.5;
			const bool in = down >= 0 && down <= 0.75 && (off < 0 ? -off : off) <= down / 2;
			pixel(x, y, in && core.does != GROUND ? 0xffff8040 : 0xff002080);
		}
	}
	if (core.does == LATE_WRONG) pixel(0, 0, 0);
}

/* the kernel's words, by the addresses the job has */
static uint32_t
word_at(uint32_t cx, uint64_t va)
{
	uint64_t entry = 0;
	const uint64_t pa = draw_walk(cx, va, false, &entry);

	CHECK(pa >= fw.reserved_pa + PVR71_MAIN_HEAP && pa < fw.reserved_pa + PVR71_RAW_SIZE && (entry >> 1 & 1) != 0);
	return pa < fw.reserved_pa || pa >= fw.reserved_pa + PVR71_RAW_SIZE ? 0 : mem[(pa - fw.reserved_pa) / 4];
}

static bool
sort(uint32_t cx, uint32_t body, uint32_t size)
{
	const uint64_t root = m64(body + 0x18);

	/* the job names the root, and every piece is there, with something in it */
	CHECK(root >> 49 == 1 && (root & 0xffffffffff) == d.job.pass.root && word_at(cx, d.job.pass.root) != 0);
	for (uint32_t i = 0; i < PVR_TRIANGLE_PIECES; i++) {
		static const uint64_t heap[PVR_TRIANGLE_PIECES + 1] = { PVR_HEAP_GENERAL_BASE, PVR_HEAP_PDS_BASE, PVR_HEAP_USC_BASE, PVR_HEAP_LISTS_BASE,
			PVR_HEAP_RECORDS_BASE, PVR_HEAP_STATES_BASE };
		const uint64_t va = d.client.memory[i].at.range.va;
		CHECK(va >= heap[i] && va < heap[i + 1] && word_at(cx, va) != 0);
	}
	return draw_sort(cx, body, size);
}

static bool
colours(uint32_t cx, uint32_t body, uint32_t size, bool spill)
{
	const struct pvr_buffer *b = &d.client.memory[PVR_TRIANGLE_PIECES].at;

	if (!draw_colour(cx, body, size, spill)) return false;
	core.context = cx;
	core.va = b->range.va + (d.job.pass.end.image[0][3] == 1079 ? FRAME_PA - FRAME_PAGE : 0);
	core.height = d.job.pass.end.image[0][2] + 1;
	core.width = d.job.pass.end.image[0][3] + 1;
	core.stride = d.job.pass.end.image[0][5] + 1;
	core.painted++;
	{
		/* the shader that stores a tile knows that address */
		const struct pvr_store store = { .va = core.va, .pack = PVR_PACK_8_8_8_8, .normalised = true, .stride = core.stride };
		uint32_t w[PVR_TILE_END_WORDS];
		for (uint32_t i = 0, n = pvr_tile_end(w, &store, 1); i < n; i++) {
			CHECK(word_at(cx, d.client.memory[PVR_USER_SHADERS].at.range.va + PVR_TRIANGLE_TILE + 4 * i) == w[i]);
		}
	}
	if (core.does == PAINT || core.does == GROUND) paint();
	core.dirty = core.does == LATE || core.does == LATE_WRONG;
	return true;
}

static void
write_back(void)
{
	if (core.dirty) paint();
	core.dirty = false;
}

static void
core_there(void)
{
	draw_there(&boot.share, is_page, 14);
	fw.sort = sort;
	fw.colour = colours;
	fw.write_back = write_back;
}

static uint32_t pool_free;

static void
fresh_draw(bool guarded)
{
	fresh();
	pages_out = page_next = 0; no_pages = false;
	phone.ranges[0] = 1ull << 38 | 0x7ffffull << 19;                /* 16 KiB everywhere, as the model has it */
	mem[(boot.share.osdata + PVR71_OD_FIRMWARE) / 4] = guarded ? PVR71_OD_FW_TWO : 0;
	CHECK(lga_gpu_work_memory(&work, &whw, &boot) == NULL && lga_gpu_work_queues(&work) == NULL);
	memset(&core, 0, sizeof(core));
	memset(memory, 0, sizeof(memory));
	core_there();
	phone.restarted = core_there;
	pool_free = work.pool.taken;
}

static const char *
run(struct lga_gpu_draw_to to)
{
	const char *why;

	draw.last_free = 0;                     /* a context that is new, though its number is not */
	why = lga_gpu_draw_run(&work, &d, &pages, memory, to);
	/* pages zeroed for an address space that then was not made are nobody's */
	CHECK(fw.unflushed == 0 || (why != NULL && strstr(why, "address space") != NULL));
	CHECK(fw.wrong == 0 && draw.wrong == 0);
	return why;
}

/* everything is back where it was */
static bool
clean(void)
{
	return d.gone && pages_out == 0 && work.pool.taken == pool_free && work.lists.first == NULL && d.all.first == NULL;
}

static uint32_t
read_frame(void *ctx, uint32_t at)
{
	CHECK(ctx == &core && at < FRAME_BYTES / 4);
	return frame[(FRAME_PA - FRAME_PAGE) / 4 + at];
}

static const struct lga_gpu_draw_to into_memory, into_frame = { FRAME_PA, 1080, 2424, 1088, read_frame, &core, 0 };

static bool
says(const char *why, const char *what)
{
	if (why == NULL || strcmp(why, what) != 0) printf("lga_gpu_draw_test: \"%s\" instead of \"%s\"\n", why == NULL ? "nothing" : why, what);
	return why != NULL && strcmp(why, what) == 0;
}

static void
test_right(void)
{
	struct lga_gpu_draw_to to = into_memory;

	for (int guarded = 0; guarded < 2; guarded++) {
		fresh_draw(guarded);
		CHECK(run(into_memory) == NULL && clean() && !d.late && d.ms < 100 && core.painted == 1);
		CHECK(d.seen.other == 0 && d.seen.orange > 256 * 256 / 4 && d.seen.orange + d.seen.blue == 256 * 256 && core.width == 256 && core.stride == 256);
		/* and again, with the same memory */
		CHECK(run(into_memory) == NULL && clean() && core.painted == 2);
	}
	/* many: more than a queue holds */
	fresh_draw(true);
	to.pictures = 60;
	CHECK(run(to) == NULL && clean() && core.painted == 60 && d.ms > 0 && draw.coloured == 60);
	/* into a frame: only there, and the pages around it as they were */
	fresh_draw(true);
	memset(frame, 0x77, sizeof(frame));
	CHECK(run(into_frame) == NULL && clean() && core.width == 1080 && core.height == 2424 && core.stride == 1088);
	CHECK(frame[(FRAME_PA - FRAME_PAGE) / 4 - 1] == 0x77777777 && frame[(FRAME_PA - FRAME_PAGE) / 4 + 1080] == 0x77777777);
	CHECK(frame[(FRAME_PA - FRAME_PAGE + FRAME_BYTES) / 4] == 0x77777777 && d.seen.orange + d.seen.blue == 1080 * 2424);
	/* in the GPU's cache until told */
	fresh_draw(true);
	core.does = LATE;
	CHECK(run(into_memory) == NULL && clean() && d.late && d.seen.other == 0 && d.seen.orange > 0);
}

static void
test_wrong(void)
{
	struct lga_gpu_draw_to to;

	fresh_draw(true);
	core.does = NOTHING;
	CHECK(says(run(into_memory), "nothing of it is in memory") && clean() && !d.late);
	CHECK(d.seen.found == LGA_GPU_DRAW_BEFORE);
	core.does = GROUND;
	CHECK(says(run(into_memory), "there is the ground, and no triangle") && clean());
	/* still wrong behind the cache: what was seen first is said */
	core.does = LATE_WRONG;
	CHECK(says(run(into_memory), "nothing of it is in memory") && clean() && !d.late);
	/* the cache is not written back */
	fresh_draw(true);
	core.does = LATE;
	fw.hold_write_back = true;
	{
		const uint32_t start = phone.now;
		CHECK(says(run(into_memory), "nothing of it is in memory") && clean() && phone.starts == 2 && phone.now - start < 3 * LGA_GPU_DRAW_MS);
	}
	/* ... and never emptied: the core is started again for it, and what lost its power has nothing left */
	fresh_draw(true);
	core.does = PAINT;
	fw.hold_drop = true;
	{
		const uint32_t start = phone.now;
		CHECK(run(into_memory) == NULL && clean() && phone.starts == 3 && phone.now - start < LGA_GPU_DRAW_MS);
	}
	/* no such place */
	fresh_draw(true);
	to = into_frame;
	to.stride = 1079;
	CHECK(says(run(to), "the place for the picture is not one the core can draw to") && clean() && core.painted == 0);
}

static void
test_trouble(void)
{
	static const uint32_t say[7] = { PVR71_MSG_RESET, 0, 0, 1, 0, 1, 0 };
	struct lga_gpu_draw_to to = into_memory;
	uint32_t at[8000], n = 0;

	/* it hangs, and the firmware ends it */
	fresh_draw(true);
	fw.hang_job = (LGA_GPU_QUEUES + 2) << 16 | 1;
	memcpy(phone.say, say, sizeof(say));
	phone.say[2] = LGA_GPU_QUEUES + 2;
	phone.say_n = 7; phone.say_on_hang = true; phone.say_times = 1;
	CHECK(says(run(into_memory), "a picture was given up") && clean() && phone.starts == 1);
	/* one of many */
	to.pictures = 60;
	fw.hang_job = (LGA_GPU_QUEUES + 2) << 16 | 3;
	phone.say_times = 1;
	phone.now += 100000;
	CHECK(says(run(to), "a picture was given up") && clean());
	CHECK(run(into_memory) == NULL && clean());
	/* a firmware that stands still is started again, and the picture is lost */
	fresh_draw(true);
	fw.hold_jobs = true;
	CHECK(run(into_memory) != NULL && phone.starts >= 2);
	/* ... and one that does not start again is the end: nothing is given back */
	fresh_draw(true);
	fw.hold_jobs = true;
	phone.no_start = 5;
	n = phone.now;
	CHECK(run(into_memory) != NULL && work.recovery.health == PVR_LOST && !d.gone && pvr_pool_is_used(&work.pool, d.memory / PVR_POOL_PAGE));
	CHECK(phone.now - n < LGA_GPU_DRAW_MS);
	n = 0;
	memset(memory, 0, sizeof(memory));
	CHECK(says(run(into_memory), "no room for an address space for pictures"));
	/* no memory for triangles */
	fresh_draw(true);
	no_pages = true;
	CHECK(says(run(into_memory), "no room for what a picture needs") && clean());
	/* no room at all */
	fresh_draw(true);
	while (n < 8000 && (at[n] = pvr_pool_take(&work.pool, 1)) != 0) n++;
	fw.unflushed = 0;
	pool_free = work.pool.taken;
	CHECK(says(run(into_memory), "no room for a picture's memory") && work.pool.taken == pool_free);
	/* room for the job and not for its address space */
	{
		uint32_t give = 0;
		for (; give < 89; give++) CHECK(pvr_pool_give(&work.pool, at[n - 1 - give], 1) == 0);  /* the last: side by side */
		pool_free = work.pool.taken;
		CHECK(says(run(into_memory), "no room for an address space for pictures") && work.pool.taken == pool_free);
	}
}

int
main(void)
{
	mem = malloc(PVR71_RAW_SIZE);
	test_right();
	test_wrong();
	test_trouble();
	free(mem);
	printf("lga_gpu_draw_test: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
