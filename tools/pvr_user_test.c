/* SPDX-License-Identifier: MIT-0 */
/*
 * What programs can ask of a PowerVR core and what comes of it (drivers/gpu/pvr/user, drivers/gpu/pvr/compute) on a
 * computer, against the models of the firmware and the sorting unit in tools/pvr_fw_model.h and tools/pvr_draw_model.h.
 * tools/pvr-user-test.sh builds and runs it, and again against the headers with one mistake in each.
 */
#include "pvr_draw_model.h"

static int checks, failed;
#define CHECK(x) do { checks++; if (!(x)) { failed++; if (failed < 20) printf("pvr_user_test: FAILED line %d: %s\n", __LINE__, #x); } } while (0)

#define PA 0xb9f00000ull
#define P(n) PVR_USER_JOB(PVR_USER_PICTURES, n)
#define G(n) PVR_USER_JOB(PVR_USER_COMPUTE, n)
static const struct pvr_share_io io = { wr32, rd32, NULL };
static struct pvr_share share;
static struct pvr_pool pool;
static struct pvr_forget forget;
static struct pvr_lists lists;
static uint32_t ids, shift;
static uint64_t ranges[4];

#include "pvr_program_model.h"
#include "hakios.pvr_shown.h"

static struct pvr_client c[3];
static struct pvr_client_memory memory[3][PVR_CLIENT_MEMORIES];

/* -- one step of the kernel's loop -- */
static void
look(void)
{
	bool again;
	for (int i = 0; i < 3; i++) if (c[i].vm.memctx != 0) pvr_client_look(&c[i], &share);
	do {
		again = false;
		for (int i = 0; i < 3; i++) if (c[i].vm.memctx != 0 && pvr_forget_wanted(&forget, c[i].vm.holds_after)) again = true;
		if (again) CHECK(pvr_forget_send(&forget, &share, flush) >= 0);
	} while (again);
	CHECK(fw.unflushed == 0);
}

static void
step(void)
{
	struct pvr_fwmsg g;
	look();
	fw_run(&share);
	while (pvr_fwmsg_take(&io, &share, &g, flush) == 1) {
		CHECK(pvr_lists_message(&lists, &io, &share, &g, flush) == PVR_LISTS_ANSWERED);
		fw_run(&share);
	}
	look();
}

static int
open_client(int i, bool guarded, bool trusted)
{
	memset(memory[i], 0, sizeof(memory[i]));
	return pvr_client_open(&c[i], &pool, &forget, PA, ranges, guarded, &lists, &ids, &pages, &client_io, memory[i], trusted, flush);
}

static void
fresh(bool guarded)
{
	static const struct pvr_share_cfg cfg = { PA, 300000000u, 38400000u, 60000u, 3u, 3u, 0x13c000u };
	memset(mem, 0, PVR71_RAW_SIZE);
	memset(&fw, 0, sizeof(fw));
	memset(&lists, 0, sizeof(lists));
	memset(c, 0, sizeof(c));
	memset(piece, 0, sizeof(piece));
	fw.reserved_pa = PA;
	ids = 100; pages_out = page_next = pieces_back = 0; no_pages = false;
	CHECK(pvr_share_build(&io, &cfg, &share) == PVR_SHARE_OK && pvr_pool_init(&pool, &io, share.end) == 0 && pvr_forget_init(&forget, &pool) == 0);
	ranges[0] = (uint64_t)(shift == 14 ? 1 : 0) << 38 | 0x7ffffull << 19;
	draw_there(&share, is_page, shift);
	CHECK(open_client(0, guarded, false) == 0);
}

/* the end of a connection; how many steps */
static uint32_t
end(int i)
{
	uint32_t n = 0;
	bool gone = false;
	pvr_client_end(&c[i]);
	CHECK(c[i].held == 0);
	while (n < 60 && !(gone = pvr_client_gone(&c[i]))) { step(); n++; }
	CHECK(gone && c[i].bytes == 0);
	for (uint32_t k = 0; k < PVR_CLIENT_MEMORIES; k++) if (memory[i][k].state != PVR_MEMORY_NONE) { CHECK(false); break; }
	memset(&c[i], 0, sizeof(c[i]));
	return n;
}

static void
all_gone(void)
{
	CHECK(pages_out == 0 && pool.taken == 1 && lists.first == NULL && fw.wrong == 0 && draw.wrong == 0);
	for (int i = 0; i < 16; i++) CHECK(!piece[i].out);
}

/* sent as the kernel sends: again after a step, for as long as it says later */
static int
submit(int i, struct pvr_user_job *j)
{
	int why = 0;
	for (int n = 0; n < 40; n++) {
		why = pvr_client_submit(&c[i], &share, j);
		CHECK(why != 0 || fw.unflushed == 0);
		flush(NULL);
		if (why != PVR_CLIENT_LATER) break;
		look();
		fw_run(&share);
	}
	return why;
}

/* what a program says of a picture against what the kernel makes of it, and everything that is refused */
static void
test_take(void)
{
	struct pvr_user_job j = a_picture(200, 100);
	struct pvr_user_pass *u = &j.pass, was;
	struct pvr_pass p, want;
	static uint32_t a[PVR_FRAGMENT_WORDS], b[PVR_FRAGMENT_WORDS];
	uint32_t i;
	*u = (struct pvr_user_pass){ .width = 200, .height = 100, .samples_log2 = 2, .pixel_words = 3, .root = PVR_HEAP_GENERAL_BASE + 0x40, .vertex_shared = 70,
		.flags = 0xff, .vertex_scratch = 592, .fragment_scratch = 1024, .end = u->end, .spill = u->spill,
		.background = { 1, 2, 3, 4, 5 }, .again = { 6, 7, 8, 9, 10 }, .depth_kind = 1, .depth_clear = 0x123456, .stencil_clear = 0xab, .depth_bytes = 0x8000,
		.depth_width = 256, .depth_height = 128, .depth = PVR_HEAP_GENERAL_BASE + 0x100000, .stencil = PVR_HEAP_GENERAL_BASE + 0x100000 };
	u->end.program = 0x44; u->spill.program = 0x55;
	want = (struct pvr_pass){ .width = 200, .height = 100, .samples_log2 = 2, .pixel_words = 3, .root = PVR_HEAP_GENERAL_BASE + 0x40, .vertex_shared = 70,
		.vertex_scratch = 592, .fragment_scratch = 1024, .everywhere = true, .atomics = true, .end = { .program = 0x44, .images = 1 }, .spill = { .program = 0x55, .images = 2 },
		.background = { 1, 2, 3, 4, 5 }, .again = { 6, 7, 8, 9, 10 },
		.depth = { .kind = PVR_DEPTH_24_STENCIL_8, .depth = { true, true, true }, .stencil = { true, true, true }, .va = PVR_HEAP_GENERAL_BASE + 0x100000,
			.stencil_va = PVR_HEAP_GENERAL_BASE + 0x100000, .width = 256, .height = 128, .bytes = 0x8000, .clear = 0x123456, .clear_stencil = 0xab } };
	memcpy(want.end.image[0], u->end.image[0], 24); memcpy(want.spill.image, u->spill.image, 48);
	was = *u;
	CHECK(pvr_user_pass_take(&p, u));
	pvr_pass_geometry(a, &p); pvr_pass_geometry(b, &want);
	CHECK(memcmp(a, b, PVR_GEOMETRY_WORDS * 4) == 0 && p.regions == 0 && p.borders == 0 && p.zeros == 0);
	pvr_pass_fragment(a, &p); pvr_pass_fragment(b, &want);
	CHECK(memcmp(a, b, sizeof(a)) == 0);
	pvr_pass_fragment_spill(a, &p); pvr_pass_fragment_spill(b, &want);
	CHECK(memcmp(a, b, sizeof(a)) == 0);
	for (i = 1; i < 0x100; i <<= 1) {                /* each flag says one thing */
		u->flags = i | (i & 0xc ? 2 : i & 0x60 ? 0x10 : 0);
		u->depth = u->flags & 2 ? was.depth : 0; u->stencil = u->flags & 0x10 ? was.stencil : 0;
		CHECK(pvr_user_pass_take(&p, u));
		CHECK(p.everywhere == (i == 1) && p.atomics == (i == 0x80) && p.depth.depth.here == ((i & 0xe) != 0) && p.depth.depth.loads == (i == 4) && p.depth.depth.stores == (i == 8));
		CHECK(p.depth.stencil.here == ((i & 0x70) != 0) && p.depth.stencil.loads == (i == 0x20) && p.depth.stencil.stores == (i == 0x40));
	}
#define REFUSED(change) do { *u = was; change; CHECK(!pvr_user_pass_take(&p, u)); *u = was; } while (0)
#define TAKEN(change) do { *u = was; change; CHECK(pvr_user_pass_take(&p, u)); *u = was; } while (0)
	REFUSED(u->width = 0); REFUSED(u->height = 0); REFUSED(u->width = 8193); REFUSED(u->height = 8193); REFUSED(u->width = 0xffffffff);
	REFUSED(u->samples_log2 = 4); REFUSED(u->samples_log2 = 256); REFUSED(u->pixel_words = 9); REFUSED(u->pixel_words = 256);
	REFUSED(u->flags = 0x100); REFUSED(u->flags |= 0x80000000);
	REFUSED(u->vertex_shared = 0x1001); REFUSED(u->vertex_scratch = 600); REFUSED(u->fragment_scratch = 0x10000);
	REFUSED(u->root = 0); REFUSED(u->root = PVR_HEAP_LISTS_BASE); REFUSED(u->root++); REFUSED(u->root = PVR_HEAP_GENERAL_BASE - 16);
	REFUSED(u->root = PVR_HEAP_GENERAL_BASE + PVR_HEAP_GENERAL_SIZE); REFUSED(u->root = PVR_MMU_KEEPS_BASE); REFUSED(u->root |= 1ull << 49);
	TAKEN(u->root = PVR_HEAP_GENERAL_BASE + PVR_HEAP_GENERAL_SIZE - 16);
	/* a ninth image, with words behind the eighth that would do for one: only the count is wrong */
	*u = was;
	for (i = 1; i < 8; i++) memcpy(u->end.image[i], u->end.image[0], sizeof(u->end.image[0]));
	u->spill.program = 0x100; u->spill.images = 0;
	u->spill.image[0][0] = u->height - 1; u->spill.image[0][1] = u->width - 1; u->spill.image[0][2] = 0; u->spill.image[0][3] = u->width;
	u->end.images = 8;
	CHECK(pvr_user_pass_take(&p, u));
	u->end.images = 9;
	/* ... and not written behind the array first: the sanitizers take an array at a structure's end for one without */
	CHECK(!pvr_user_pass_take(&p, u) && p.spill.program == 0);
	REFUSED(u->end.images = 9); REFUSED(u->spill.images = 9); REFUSED(u->end.images = 2); REFUSED(u->spill.images = 3);
	REFUSED(u->end.image[0][0] |= 8); REFUSED(u->end.image[0][0] &= ~0x100u); REFUSED(u->end.image[0][0] |= 1u << 9); REFUSED(u->end.image[0][1] |= 4);
	REFUSED(u->spill.image[1][1] |= 1u << 31); REFUSED(u->end.image[0][2]++); REFUSED(u->end.image[0][2] = 199); REFUSED(u->end.image[0][3]--); REFUSED(u->end.image[0][4] = 1);
	REFUSED(u->end.image[0][5] = 198); REFUSED(u->end.image[0][5] = 0x10000); REFUSED(u->end.image[0][5] = 0xffffffff); TAKEN(u->end.image[0][5] = 199);
	REFUSED(u->background.shared_data_words = 0x1001); REFUSED(u->background.shared_registers = 0x1001); REFUSED(u->again.shared_registers = 0x80000000);
	REFUSED(u->depth_kind = 4); REFUSED(u->stencil_clear = 256); REFUSED(u->depth_bytes = 0x40000001);
	REFUSED(u->depth_width = 199); REFUSED(u->depth_height = 99); REFUSED(u->depth_width = 8193); REFUSED(u->depth_height = 8193); TAKEN(u->depth_width = u->depth_height = 0);
	REFUSED(u->depth = 0); REFUSED(u->depth = PVR_MMU_KEEPS_BASE); REFUSED(u->depth += 8); REFUSED(u->stencil = PVR_MMU_PAGES_BASE); REFUSED(u->stencil = 0);
	REFUSED(u->flags &= ~2u); REFUSED(u->flags &= ~0x10u);
	REFUSED((u->flags = 0x70, u->depth_bytes = 0)); REFUSED((u->flags = 0x74, u->depth = 0)); REFUSED((u->flags = 0x78, u->depth = 0));
}

static void
test_memory(void)
{
	static const uint64_t base[6] = { 0xb800000000, 0xda00000000, 0xe000000000, 0xeb00000000, 0xed00000000, 0xf000000000 };
	uint32_t h[8], x, mc;
	uint64_t entry;
	fresh(true);
	/* each kind in its own heap, all of it where it should be, and no writing where it was said */
	for (uint32_t i = 0; i < 6; i++) {
		struct piece *p = a_piece(i, 0x4000 * (i + 1), i & 1 ? 0x4000 : 0x8000);
		CHECK(pvr_client_add(&c[0], i, p->size, i == 2, p, &h[i]) == 0 && h[i] == i + 1);
		CHECK(memory[0][h[i] - 1].at.range.va >= base[i] && memory[0][h[i] - 1].at.range.va < base[i] + 0x1000000);
	}
	CHECK(c[0].bytes == 21 * 0x4000 && c[0].held == 6 && !pvr_vm_settled(&c[0].vm) && pvr_client_busy(&c[0]));
	step();
	CHECK(pvr_vm_settled(&c[0].vm) && !pvr_client_busy(&c[0]));
	mc = c[0].vm.memctx;
	mem[(share.end + 0x68) / 4] = 0x40000000u | mc;         /* a context for draw_walk(), in nobody's memory */
	for (uint32_t i = 0; i < 6; i++) for (uint64_t off = 0; off < piece[i].size; off += 0x1000) {
		uint64_t len;
		CHECK(draw_walk(share.end, memory[0][i].at.range.va + off, false, &entry) == where(NULL, &piece[i], off & ~0x3fffull, &len) + (off & 0x3fff));
		CHECK((entry >> 1 & 1) == (i == 2));
	}
	/* a second one with its own tables */
	CHECK(open_client(1, true, false) == 0);
	CHECK(pvr_client_add(&c[1], 0, 0x4000, false, a_piece(6, 0x4000, 0x4000), &x) == 0 && x == 1);
	CHECK(memory[1][0].at.range.va == memory[0][0].at.range.va);
	step();
	mem[(share.end + 0x68) / 4] = 0x40000000u | c[1].vm.memctx;
	CHECK(draw_walk(share.end, memory[1][0].at.range.va, false, NULL) == piece[6].pa && draw_walk(share.end, memory[0][1].at.range.va, false, NULL) == 0);
	mem[(share.end + 0x68) / 4] = 0;
	/* refused, and whose the memory is then */
	x = 5;
	CHECK(pvr_client_add(&c[0], 6, 0x4000, false, &piece[7], &x) == PVR_CLIENT_BAD && x == 0);
	CHECK(pvr_client_add(&c[0], 0, 0, false, &piece[7], &x) == PVR_CLIENT_BAD && pvr_client_add(&c[0], 0, 0x5000, false, &piece[7], &x) == PVR_CLIENT_BAD);
	CHECK(pvr_client_add(&c[0], 0, PVR_CLIENT_BYTES_MOST + 0x4000, false, &piece[7], &x) == PVR_CLIENT_BAD);
	CHECK(pvr_client_add(&c[0], 0, PVR_CLIENT_BYTES_MOST, false, &piece[7], &x) == PVR_CLIENT_NO_ROOM);
	CHECK(pvr_client_add(&c[0], 4, 0x1000000, false, &piece[7], &x) == PVR_CLIENT_NO_ROOM && x == 0 && c[0].bytes == 21 * 0x4000 && c[0].held == 6);
	/* memory that is not in whole pages: what was mapped of it goes the long way */
	a_piece(7, 0xc000, 0x4000)->pa += 0x1000;
	CHECK(pvr_client_add(&c[0], 0, 0xc000, false, &piece[7], &x) == PVR_CLIENT_BAD && x != 0 && pvr_client_held(&c[0], x) == NULL && piece[7].out);
	step(); step();
	CHECK(!piece[7].out && piece[7].back == 1 && c[0].bytes == 21 * 0x4000);
	a_piece(7, 0xc000, 0x6000);
	CHECK(pvr_client_add(&c[0], 0, 0xc000, false, &piece[7], &x) == PVR_CLIENT_BAD && x != 0);
	step(); step();
	/* handles that are none */
	CHECK(pvr_client_free(&c[0], 0) == PVR_CLIENT_BAD && pvr_client_free(&c[0], 7) == PVR_CLIENT_BAD && pvr_client_free(&c[0], 4097) == PVR_CLIENT_BAD && pvr_client_free(&c[0], 0xffffffff) == PVR_CLIENT_BAD);
	/* back only when the GPU has forgotten it; the handle at once nobody's */
	fw.hold_forget = true;
	CHECK(pvr_client_free(&c[0], 2) == 0 && pvr_client_free(&c[0], 2) == PVR_CLIENT_BAD && c[0].held == 5);
	CHECK(pvr_client_free(&c[0], 4) == 0 && pvr_client_free(&c[0], 3) == 0);
	step(); step();
	CHECK(piece[1].out && piece[2].out && piece[3].out && pvr_client_busy(&c[0]) && c[0].bytes == 21 * 0x4000);
	fw.hold_forget = false;
	step(); step();
	CHECK(!piece[1].out && !piece[2].out && !piece[3].out && piece[0].out && piece[4].out && c[0].goes == 0 && c[0].bytes == 12 * 0x4000);
	(void)end(0); (void)end(1);
	all_gone();
	/* as many as there can be */
	fresh(true);
	a_piece(0, 0x4000, 0x4000);
	for (uint32_t i = 0; i < 4096; i++) { CHECK(pvr_client_add(&c[0], 0, 0x4000, false, &piece[0], &x) == 0 && x == i + 1); }
	CHECK(pvr_client_add(&c[0], 0, 0x4000, false, &piece[0], &x) == PVR_CLIENT_NO_ROOM && x == 0);
	CHECK(pvr_client_free(&c[0], 9) == 0);
	step(); step();
	piece[0].out = true;
	CHECK(pvr_client_add(&c[0], 0, 0x4000, false, &piece[0], &x) == 0 && x == 9);
	c[0].bytes = PVR_CLIENT_BYTES_MOST - 0x4000;
	CHECK(pvr_client_free(&c[0], 10) == 0);
	step(); step();
	piece[0].out = true;
	c[0].bytes = PVR_CLIENT_BYTES_MOST - 0x4000;
	CHECK(pvr_client_add(&c[0], 0, 0x8000, false, &piece[0], &x) == PVR_CLIENT_NO_ROOM && pvr_client_add(&c[0], 0, 0x4000, false, &piece[0], &x) == 0 && x == 10);
}

/* taken and given back for as long as one likes: the tables of a program do not grow with it, and nobody goes without */
static void
test_again_and_again(void)
{
	uint32_t h, taken = 0;
	fresh(true);
	for (uint32_t i = 0; i < 3000; i++) {
		CHECK(pvr_client_add(&c[0], i % 6 == 4 ? 0 : i % 6, 0xa00000, false, a_piece(0, 0xa00000, 0xa00000), &h) == 0 && pvr_client_free(&c[0], h) == 0);
		step(); step();
		CHECK(!piece[0].out);
		if (i == 5) taken = pool.taken;
	}
	CHECK(pool.taken == taken);
	/* one that wants every table there is: half are for the others */
	a_piece(0, 0x10000000, 0x10000000);
	for (h = 1; h != 0;) {
		c[0].bytes = 0;                                         /* more memory than one can have */
		if (pvr_client_add(&c[0], 0, 0x10000000, false, &piece[0], &h) != 0) break;
	}
	CHECK(h != 0 && c[0].vm.mmu.tables - pvr_pool_left(&pool) <= 2 && pvr_pool_left(&pool) > 3000);
	CHECK(open_client(1, true, false) == 0 && pvr_client_add(&c[1], 0, 0x4000, false, a_piece(1, 0x4000, 0x4000), &h) == 0);
}

/* a job that was done while the cache was written back for the one before it: that did not write back what this one left */
static void
test_done_since(void)
{
	struct pvr_user_job k = a_grid();
	fresh(true);
	fw.compute = core_grid;
	fw.hold_write_back = true;
	CHECK(submit(0, &k) == 0 && k.number == G(1));
	step();
	CHECK(c[0].compute.writing == 1 && submit(0, &k) == 0 && k.number == G(2));
	fw.hold_write_back = false;
	fw_run(&share);
	look();
	CHECK(c[0].compute.queue.done == 2 && pvr_client_job(&c[0], G(1)) == PVR_USER_DONE && pvr_client_job(&c[0], G(2)) == PVR_USER_NOT_YET);
	step();
	CHECK(pvr_client_job(&c[0], G(2)) == PVR_USER_DONE);
	(void)end(0);
	all_gone();
}

/* a picture's two halves wait each for its own, and nothing is sent or made too early */
static void
test_halves(void)
{
	struct pvr_user_job j = a_picture(64, 64), k = a_grid();
	uint32_t sorted, coloured;
	fresh(true);
	fw.compute = core_grid;
	k.grid.scratch = 5;
	CHECK(pvr_client_submit(&c[0], &share, &k) == PVR_CLIENT_BAD && c[0].compute.phase == PVR_COMPUTE_NONE);
	k = a_grid();
	CHECK(pvr_client_submit(&c[0], &share, &k) == PVR_CLIENT_LATER && c[0].line[1].sent == 0);      /* its first memory, as a picture's */
	CHECK(submit(0, &k) == 0 && k.number == G(1));
	fw.hang_job = c[0].compute.queue.id << 16 | 1;
	sorted = draw.sorted; coloured = draw.coloured;
	j.pixels.job[0] = G(1);
	CHECK(submit(0, &j) == 0);
	step(); step();
	CHECK(draw.sorted == sorted + 1 && draw.coloured == coloured);
	j = a_picture(64, 64); j.vertices.job[0] = G(1);
	CHECK(submit(0, &j) == 0);
	step(); step();
	CHECK(draw.sorted == sorted + 1 && draw.coloured == coloured);
	fw.hang_job = 0;
	step(); step(); step();
	CHECK(draw.sorted == sorted + 2 && draw.coloured == coloured + 2);
	(void)end(0);
	all_gone();
}

/* room for small triangles given up for a larger picture's, and that never asked for again: it comes back all the same */
static void
test_given_up(void)
{
	struct pvr_user_job j = a_picture(64, 64), big = a_picture(4096, 4096);
	uint32_t going = 0;
	fresh(true);
	/* none is through before all are sent: each gets room of its own */
	CHECK(submit(0, &j) == 0);
	fw.hang_job = c[0].draw.fragment.id << 16 | 1;
	for (uint32_t i = 1; i < PVR_DRAW_TILES; i++) CHECK(submit(0, &j) == 0);
	fw.hang_job = 0;
	step(); step();
	for (uint32_t i = 0; i < PVR_DRAW_TILES && going == 0; i++) {
		(void)pvr_client_submit(&c[0], &share, &big);
		for (uint32_t k = 0; k < PVR_DRAW_TILES; k++) going += c[0].draw.tiles[k].phase > PVR_TILES_OPEN;
	}
	flush(NULL);
	CHECK(going == 1);
	for (int i = 0; i < 10; i++) step();
	for (uint32_t k = 0; k < PVR_DRAW_TILES; k++) CHECK(c[0].draw.tiles[k].phase <= PVR_TILES_OPEN);
	(void)end(0);
	all_gone();
}

/* a picture that hung is over at once, and its memory stays where it is for as long as the firmware has the context */
static void
test_over_not_gone(void)
{
	struct pvr_user_job j = a_picture(64, 64);
	uint32_t h;
	fresh(true);
	CHECK(pvr_client_add(&c[0], 0, 0x4000, false, a_piece(0, 0x4000, 0x4000), &h) == 0 && submit(0, &j) == 0);
	fw.hang_job = c[0].draw.fragment.id << 16 | 1;
	CHECK(pvr_client_free(&c[0], h) == 0);
	step();
	fw.stubborn = true;
	CHECK(pvr_client_kill(&c[0], false, c[0].draw.fragment.id, 0));
	flush(NULL);
	fw.hang_job = 0;
	for (int i = 0; i < 10; i++) step();
	CHECK(pvr_client_job(&c[0], P(1)) == PVR_USER_FAILED && piece[0].out && memory[0][0].state == PVR_MEMORY_GOES);
	fw.stubborn = false;
	for (int i = 0; i < 10; i++) step();
	CHECK(!piece[0].out);
	(void)end(0);
	all_gone();
}

/* a job sent behind the program's "I need it no more" can name the memory all the same, for as long as that is mapped */
static void
test_named_late(void)
{
	struct pvr_user_job k = a_grid();
	uint32_t h, ran;
	fresh(true);
	fw.compute = core_grid;
	CHECK(pvr_client_add(&c[0], 0, 0x10000, false, a_piece(0, 0x10000, 0x10000), &h) == 0);
	CHECK(submit(0, &k) == 0 && pvr_client_free(&c[0], h) == 0 && submit(0, &k) == 0);
	fw.hang_job = c[0].compute.queue.id << 16 | 2;
	for (int i = 0; i < 6; i++) step();
	CHECK(pvr_client_job(&c[0], G(1)) == PVR_USER_DONE && pvr_client_job(&c[0], G(2)) == PVR_USER_NOT_YET);
	CHECK(piece[0].out && fw.drops == 0 && memory[0][0].at.state == PVR_BUFFER_LEAVING && pvr_mmu_walk(&c[0].vm.mmu, memory[0][0].at.range.va, shift) == 0);
	/* one sent after that cannot: nobody waits for it */
	CHECK(submit(0, &k) == 0 && k.number == G(3));
	fw.hang_job = c[0].compute.queue.id << 16 | 3;
	ran = fw.n_ran;
	for (int i = 0; i < 4 && piece[0].out; i++) { CHECK(fw.ran_at_drop <= ran || !piece[0].out); step(); }
	CHECK(!piece[0].out && piece[0].back == 1 && pvr_client_job(&c[0], G(3)) == PVR_USER_NOT_YET);
	/* and the cache was emptied behind the last that could */
	CHECK(fw.n_ran == ran + 1 && fw.ran_at_drop == fw.n_ran);
	fw.hang_job = 0;
	step(); step();
	/* not back while the cache is not empty */
	CHECK(pvr_client_add(&c[0], 0, 0x10000, false, a_piece(0, 0x10000, 0x10000), &h) == 0);
	step(); step();
	fw.hold_drop = true;
	CHECK(pvr_client_free(&c[0], h) == 0);
	for (int i = 0; i < 6; i++) step();
	CHECK(piece[0].out);
	fw.hold_drop = false;
	step();
	CHECK(!piece[0].out);
	(void)end(0);
	all_gone();
}

static void
test_jobs(void)
{
	struct pvr_user_job j, k;
	uint32_t h, before;
	fresh(true);
	fw.compute = core_grid;
	grids = 0;
	CHECK(pvr_client_add(&c[0], 0, 0x10000, false, a_piece(0, 0x10000, 0x10000), &h) == 0);
	/* names: a queue and a place, from 1 */
	j = a_picture(1080, 2424);
	CHECK(pvr_client_submit(&c[0], &share, &j) == PVR_CLIENT_LATER);        /* its first memory is not known to hold yet */
	CHECK(submit(0, &j) == 0 && j.number == P(1) && pvr_client_job(&c[0], P(1)) == PVR_USER_NOT_YET && pvr_client_busy(&c[0]));
	k = a_grid();
	CHECK(submit(0, &k) == 0 && k.number == G(1) && PVR_USER_JOB_QUEUE(k.number) == 1);
	step();
	CHECK(pvr_client_job(&c[0], P(1)) == PVR_USER_DONE && draw.coloured == 1 && grids == 1);
	step();
	CHECK(pvr_client_job(&c[0], G(1)) == PVR_USER_DONE && !pvr_client_busy(&c[0]));
	CHECK(pvr_client_job(&c[0], 0) == PVR_CLIENT_BAD && pvr_client_job(&c[0], P(2)) == PVR_CLIENT_BAD && pvr_client_job(&c[0], PVR_USER_JOB(2, 1)) == PVR_CLIENT_BAD && pvr_client_job(&c[0], ~0ull) == PVR_CLIENT_BAD);
	/* compute is over when the cache was written back, not before */
	fw.hold_write_back = true;
	CHECK(submit(0, &k) == 0 && k.number == G(2));
	step(); step();
	CHECK(c[0].compute.queue.done == 2 && pvr_client_job(&c[0], G(2)) == PVR_USER_NOT_YET);
	fw.hold_write_back = false;
	step();
	CHECK(pvr_client_job(&c[0], G(2)) == PVR_USER_DONE);
	/* across the queues: a picture's second half waits for a grid that waits for a picture that hangs */
	fw.hang_job = c[0].draw.fragment.id << 16 | 2;
	CHECK(submit(0, &j) == 0 && j.number == P(2));
	k = a_grid(); k.vertices.job[0] = P(2); k.vertices.job[3] = P(1);
	CHECK(submit(0, &k) == 0 && k.number == G(3));
	CHECK(pvr_client_free(&c[0], h) == 0);
	step(); step(); step();
	CHECK(fw.hung && grids == 2 && pvr_client_job(&c[0], G(3)) == PVR_USER_NOT_YET && piece[0].out);        /* in use, as far as anybody knows */
	j = a_picture(1080, 2424); j.pixels.job[1] = G(3); j.vertices.job[2] = P(2);
	CHECK(submit(0, &j) == 0 && j.number == P(3));
	step();
	CHECK(draw.sorted == 2);                /* the hang is at its end: its vertices are through, the next one's wait */
	fw.hang_job = 0;
	step(); step(); step(); step();
	CHECK(grids == 3 && draw.coloured == 3 && pvr_client_job(&c[0], P(3)) == PVR_USER_DONE && pvr_client_job(&c[0], G(3)) == PVR_USER_DONE && !piece[0].out);
	before = fw.n_ran;
	CHECK(before == 3 + 3 + 3);
	/* refused */
#define NOT_SENT(change) do { change; CHECK(submit(0, &j) == PVR_CLIENT_BAD); } while (0)
	j = a_picture(64, 64); NOT_SENT(j.size--); j = a_picture(64, 64); NOT_SENT(j.queue = 2); j = a_picture(64, 64); NOT_SENT(j.queue = 0xffffffff);
	j = a_picture(64, 64); NOT_SENT(j.pass.width = 0); j = a_picture(64, 64); NOT_SENT(j.vertices.job[0] = P(4)); j = a_picture(64, 64); NOT_SENT(j.pixels.job[3] = G(4));
	j = a_picture(64, 64); NOT_SENT(j.vertices.job[0] = P((1ull << 32) + 1));      /* a queue's own numbers have 32 bits */
	j = a_picture(64, 64); NOT_SENT(j.vertices.job[0] = PVR_USER_JOB(2, 1)); j = a_picture(64, 64); NOT_SENT(j.vertices.job[0] = PVR_USER_JOB(1, 0));
	j = a_grid(); NOT_SENT(j.grid.list = 0); j = a_grid(); NOT_SENT(j.grid.list += 8); j = a_grid(); NOT_SENT(j.grid.list = PVR_MMU_KEEPS_BASE);
	j = a_grid(); NOT_SENT(j.grid.scratch = 5); j = a_grid(); NOT_SENT(j.grid.flags = 4); j = a_grid(); NOT_SENT(j.grid.flags = 0x80000001); j = a_grid(); NOT_SENT(j.vertices.job[1] = G(4));
	CHECK(c[0].line[0].sent == 3 && c[0].line[1].sent == 3);
	/* more than fit at once: later, and then they do */
	fw.hang_job = c[0].draw.fragment.id << 16 | 4;
	j = a_picture(64, 64);
	for (before = 0; before < 24; before++) CHECK(submit(0, &j) == 0);
	for (; before < 100 && pvr_client_submit(&c[0], &share, &j) == 0; before++) step();
	CHECK(before < 30);
	flush(NULL);
	step();
	CHECK(pvr_client_submit(&c[0], &share, &j) == PVR_CLIENT_LATER && c[0].line[0].sent == 3 + before);
	flush(NULL);
	fw.hang_job = 0;
	CHECK(submit(0, &j) == 0 && j.number == P(4 + before));
	step(); step();
	CHECK(pvr_client_job(&c[0], j.number) == PVR_USER_DONE);
	/* a grid with scratch */
	j = a_grid(); j.grid.scratch = 592;
	CHECK(submit(0, &j) == 0);
	step(); step();
	/* what its shaders do, in the firmware's bits */
	CHECK(grid_flags == 0);
	j = a_grid(); j.grid.flags = PVR_USER_GRID_ATOMICS;
	CHECK(submit(0, &j) == 0); step(); step();
	CHECK(grid_flags == 0x20);
	j = a_grid(); j.grid.flags = PVR_USER_GRID_WAITS;
	CHECK(submit(0, &j) == 0); step(); step();
	CHECK(grid_flags == 0x2);
	(void)end(0);
	all_gone();
	/* no second catalogue: not from a program */
	fresh(false);
	j = a_picture(64, 64);
	CHECK(submit(0, &j) == PVR_CLIENT_BAD && c[0].draw.phase == PVR_DRAW_NONE);
	CHECK(open_client(1, false, true) == 0 && submit(1, &j) == 0);
	step(); step();
	CHECK(pvr_client_job(&c[1], P(1)) == PVR_USER_DONE);
	(void)end(0); (void)end(1);
	all_gone();
	/* no memory for the queues, and then there is some */
	fresh(true);
	fw.compute = core_grid;
	no_pages = true;
	j = a_picture(64, 64); k = a_grid();
	CHECK(submit(0, &j) == PVR_CLIENT_NO_ROOM && submit(0, &k) == PVR_CLIENT_NO_ROOM);
	step(); step();
	no_pages = false;
	CHECK(submit(0, &j) == 0 && j.number == P(1) && submit(0, &k) == 0 && k.number == G(1));
	(void)end(0);
	all_gone();
}

static void
test_hang(void)
{
	struct pvr_user_job j, k;
	uint32_t h, first, second;
	fresh(true);
	fw.compute = core_grid;
	grids = 0;
	CHECK(open_client(1, true, false) == 0 && pvr_client_add(&c[0], 0, 0x4000, false, a_piece(0, 0x4000, 0x4000), &h) == 0);
	/* three pictures, the second hangs; a grid waits for the third */
	j = a_picture(64, 64); k = a_grid();
	CHECK(submit(0, &j) == 0);
	step();
	first = c[0].draw.fragment.id;
	CHECK(first == 102 && c[0].draw.geometry.id == 101);
	fw.hang_job = first << 16 | 2;
	CHECK(submit(0, &j) == 0 && submit(0, &j) == 0);
	k.vertices.job[0] = P(3);
	CHECK(submit(0, &k) == 0 && submit(1, &j) == 0 && pvr_client_free(&c[0], h) == 0);
	step(); step();
	CHECK(fw.hung && pvr_client_job(&c[1], P(1)) == PVR_USER_DONE);
	/* somebody else's number, then its own */
	CHECK(!pvr_client_kill(&c[1], false, first, first) && c[1].hangs == 0 && !pvr_client_kill(&c[0], false, 999, 999) && c[0].hangs == 0 && !c[0].draw.fragment.dead);
	CHECK(pvr_client_kill(&c[0], false, first, first) && c[0].hangs == 1);
	CHECK(pvr_client_job(&c[0], P(1)) == PVR_USER_DONE && pvr_client_job(&c[0], P(2)) == PVR_USER_FAILED && pvr_client_job(&c[0], P(3)) == PVR_USER_FAILED && c[0].line[0].failed == 2);
	flush(NULL);
	/* the picture is over, its memory is not free: the firmware still has it */
	CHECK(pvr_client_submit(&c[0], &share, &j) == PVR_CLIENT_LATER);
	fw.deaf = true;
	step(); step(); step();
	CHECK(piece[0].out);
	fw.deaf = false; fw.hang_job = 0;               /* and goes on with what is behind the reset */
	step(); step();
	CHECK(grids == 1 && pvr_client_job(&c[0], G(1)) != PVR_USER_FAILED);
	for (int i = 0; i < 20; i++) step();
	CHECK(!piece[0].out && c[0].draw.phase == PVR_DRAW_NONE && !pvr_client_busy(&c[0]) && c[0].line[0].gone == 3);
	/* on with the next number, and another context */
	CHECK(submit(0, &j) == 0 && j.number == P(4));
	second = c[0].draw.fragment.id;
	CHECK(second > first && second != c[1].draw.fragment.id && second != c[0].compute.queue.id);
	k = a_grid(); k.vertices.job[0] = P(4); k.vertices.job[1] = P(3);
	CHECK(submit(0, &k) == 0 && k.number == G(2));
	step(); step(); step();
	CHECK(pvr_client_job(&c[0], P(4)) == PVR_USER_DONE && pvr_client_job(&c[0], P(3)) == PVR_USER_FAILED && pvr_client_job(&c[0], G(2)) == PVR_USER_DONE);
	/* a grid hangs */
	fw.hang_job = c[0].compute.queue.id << 16 | 3;
	CHECK(submit(0, &k) == 0 && submit(0, &k) == 0);
	step();
	CHECK(pvr_client_kill(&c[0], false, c[0].compute.queue.id, 0) && c[0].hangs == 1);
	CHECK(pvr_client_job(&c[0], G(3)) == PVR_USER_FAILED && pvr_client_job(&c[0], G(4)) == PVR_USER_FAILED && c[0].line[1].failed == 2 && c[0].draw.phase == PVR_DRAW_OPEN && !c[0].draw.fragment.dead);
	fw.hang_job = 0;
	CHECK(submit(0, &k) == 0 && k.number == G(5));
	step(); step(); step();
	CHECK(pvr_client_job(&c[0], G(5)) == PVR_USER_DONE && pvr_client_job(&c[0], G(4)) == PVR_USER_FAILED && pvr_client_job(&c[0], G(2)) == PVR_USER_DONE);
	/* done, but its cache not written back when the reset came: not whole */
	fw.hold_write_back = true;
	CHECK(submit(0, &k) == 0 && k.number == G(6));
	step(); step();
	CHECK(pvr_client_kill(&c[0], true, 0, c[0].compute.queue.id) && c[0].hangs == 2 && pvr_client_job(&c[0], G(6)) == PVR_USER_FAILED);
	fw.hold_write_back = false;
	/* a restart: everybody's, and the new firmware is asked nothing about the old one's */
	CHECK(pvr_client_kill(&c[1], true, 0, c[0].compute.queue.id) && c[1].hangs == 0);
	pvr_forget_power_lost(&forget); flush(NULL);
	fw.n_contexts = 0; mem[(share.kccb_ctl + 4) / 4] = m(share.kccb_ctl);
	pvr_client_restarted(&c[0]); pvr_client_restarted(&c[1]);
	first = fw.n_cleaned;
	for (int i = 0; i < 5; i++) step();
	CHECK(fw.n_cleaned == first && c[0].draw.phase == PVR_DRAW_NONE && c[1].draw.phase == PVR_DRAW_NONE && c[0].compute.phase == PVR_COMPUTE_NONE);
	CHECK(submit(0, &j) == 0 && j.number == P(5) && submit(1, &j) == 0 && j.number == P(2));
	step(); step();
	CHECK(pvr_client_job(&c[0], P(5)) == PVR_USER_DONE && pvr_client_job(&c[1], P(2)) == PVR_USER_DONE);
	/* a firmware that never lets go */
	fw.stubborn = true;
	CHECK(pvr_client_kill(&c[0], false, c[0].draw.geometry.id, c[0].draw.geometry.id) && c[0].hangs == 3);
	for (int i = 0; i < 10; i++) step();
	CHECK(c[0].draw.phase > PVR_DRAW_OPEN && pvr_client_busy(&c[0]) && !c[0].stuck);
	fw.stubborn = false;
	/* the sixteenth hang is the last */
	while (c[0].hangs < 16) {
		CHECK(submit(0, &j) == 0);
		CHECK(pvr_client_kill(&c[0], false, c[0].draw.fragment.id, c[0].draw.fragment.id));
	}
	CHECK(submit(0, &j) == PVR_CLIENT_ENDED && submit(0, &k) == PVR_CLIENT_ENDED && submit(1, &j) == 0);
	CHECK(pvr_client_job(&c[0], P(5)) == PVR_USER_DONE && pvr_client_job(&c[0], P(2)) == PVR_USER_FAILED && pvr_client_job(&c[0], P(18)) == PVR_USER_FAILED);
	(void)end(0); (void)end(1);
	all_gone();
}

static void
test_end(void)
{
	struct pvr_user_job j = a_picture(500, 500), k = a_grid();
	uint32_t h;
	/* gone in the middle of its jobs: nothing of it is given back before they are */
	fresh(true);
	fw.compute = core_grid;
	CHECK(open_client(1, true, false) == 0);
	CHECK(pvr_client_add(&c[0], 0, 0x4000, false, a_piece(0, 0x4000, 0x4000), &h) == 0 && pvr_client_add(&c[0], 3, 0x4000, false, a_piece(1, 0x4000, 0x4000), &h) == 0);
	CHECK(submit(0, &j) == 0);
	fw.hang_job = c[0].draw.fragment.id << 16 | 1;
	k.vertices.job[0] = P(1);
	CHECK(submit(0, &k) == 0);
	step();
	pvr_client_end(&c[0]);
	CHECK(submit(0, &j) == PVR_CLIENT_ENDED && pvr_client_add(&c[0], 0, 0x4000, false, &piece[2], &h) == PVR_CLIENT_ENDED && h == 0);
	for (int i = 0; i < 30; i++) { step(); CHECK(!pvr_client_gone(&c[0])); }
	CHECK(piece[0].out && piece[1].out && pages_out != 0);
	fw.hang_job = 0;
	CHECK(end(0) > 0 && pieces_back == 2);
	(void)end(1);
	all_gone();
	/* ... in the middle of a mend, and of a restart */
	for (int restart = 0; restart < 2; restart++) {
		fresh(true);
		fw.compute = core_grid;
		CHECK(pvr_client_add(&c[0], 0, 0x4000, false, a_piece(0, 0x4000, 0x4000), &h) == 0);
		CHECK(submit(0, &j) == 0 && submit(0, &k) == 0);
		pvr_client_end(&c[0]);
		if (restart) step();
		(void)pvr_client_kill(&c[0], true, 0, 0);
		flush(NULL);
		if (restart) {
			pvr_forget_power_lost(&forget); flush(NULL);
			fw.n_contexts = 0; mem[(share.kccb_ctl + 4) / 4] = m(share.kccb_ctl);
			pvr_client_restarted(&c[0]);
		}
		(void)end(0);
		all_gone();
	}
	/* one that did nothing */
	fresh(true);
	CHECK(end(0) == 0);
	all_gone();
}

/* many jobs and hangs in any order: every job is over at the end, in order, and what the program is told is what ran */
static void
test_any(void)
{
	static bool did[2][2000];
	uint64_t over[2] = { 0, 0 };
	fresh(true);
	fw.compute = core_grid;
	memset(did, 0, sizeof(did));
	srand(shift);
	for (int round = 0; round < 1500; round++) {
		const int q = rand() % 3 == 0;
		struct pvr_user_job j = q ? a_grid() : a_picture(1 + (uint32_t)rand() % 300, 1 + (uint32_t)rand() % 300);
		if (c[0].line[1].sent != 0 && rand() % 2) j.vertices.job[rand() % 4] = G(1 + (uint64_t)rand() % c[0].line[1].sent);
		if (c[0].line[0].sent != 0 && rand() % 2) j.vertices.job[rand() % 4] = P(1 + (uint64_t)rand() % c[0].line[0].sent);
		if (c[0].line[1].sent != 0 && rand() % 2) j.pixels.job[rand() % 4] = G(1 + (uint64_t)rand() % c[0].line[1].sent);
		CHECK(submit(0, &j) == 0);
		CHECK(j.number == PVR_USER_JOB(q, c[0].line[q].sent));
		if (rand() % 40 == 0 && c[0].hangs < 14) {
			struct pvr_queue *u = rand() % 2 && c[0].compute.phase == PVR_COMPUTE_OPEN ? &c[0].compute.queue : &c[0].draw.fragment;
			if (c[0].draw.phase == PVR_DRAW_OPEN || u != &c[0].draw.fragment) { CHECK(pvr_client_kill(&c[0], false, u->id, u->id)); flush(NULL); }
		}
		if (rand() % 3 == 0) step();
		for (int i = 0; i < 2; i++) { CHECK(c[0].line[i].over >= over[i] && c[0].line[i].over <= c[0].line[i].sent && c[0].line[i].gone <= c[0].line[i].over); over[i] = c[0].line[i].over; }
	}
	for (int i = 0; i < 30; i++) step();
	CHECK(c[0].line[0].over == c[0].line[0].sent && c[0].line[1].over == c[0].line[1].sent && c[0].hangs > 8 && !pvr_client_busy(&c[0]));
	(void)end(0);
	all_gone();
}

static void
test_line(void)
{
	struct pvr_line l;
	memset(&l, 0, sizeof(l));
	for (uint32_t i = 0; i < 20; i++) {             /* four thousand million jobs, and once more than it remembers */
		CHECK(pvr_line_sent(&l, 0xffffffff) == (i + 1) * 0xffffffffull);
		pvr_line_done(&l, 0xfffffff0);
		CHECK(l.over == l.sent - 15 && l.gone == l.over);
		pvr_line_done(&l, 5);
		CHECK(l.over == l.sent - 15);
		pvr_line_fail(&l);
		CHECK(l.over == l.sent && l.gone == l.sent - 15 && l.failed == (i + 1) * 15);
		pvr_line_new(&l);
		CHECK(l.gone == l.sent && l.base == l.sent && l.failed == (i + 1) * 15);
		CHECK(pvr_line_failed(&l, l.sent) && pvr_line_failed(&l, l.sent - 14) && !pvr_line_failed(&l, l.sent - 15) && !pvr_line_failed(&l, l.sent + 1));
	}
	CHECK(pvr_line_failed(&l, 5 * 0xffffffffull) && !pvr_line_failed(&l, 4 * 0xffffffffull));
	CHECK(pvr_line_sent(&l, 1) == l.base + 1 && pvr_line_number(&l, l.sent) == 1);
	pvr_line_done(&l, 2);
	CHECK(l.over == l.sent - 1);
}

/* -- surfaces a job still draws -- */

static uint64_t shown_through;
static const void *shown_asked;
static bool shown_over(const void *who, uint64_t job) { shown_asked = who; return job <= shown_through; }

static void
test_shown(void)
{
	static struct pvr_shown s;
	static char many[PVR_SHOWN_MOST / PVR_SHOWN_EACH];
	const int a = 0, b = 0;

	CHECK(pvr_shown_drawn(&s, NULL, 0) && !pvr_shown_look(&s, &a, NULL));
	/* two jobs draw one surface, and another program draws it too */
	CHECK(pvr_shown_add(&s, &a, 1, 7) && pvr_shown_add(&s, &a, 2, 8) && pvr_shown_add(&s, &a, 3, 7) && pvr_shown_add(&s, &b, 1, 7));
	shown_through = 0;
	CHECK(!pvr_shown_look(&s, &a, shown_over) && s.n == 4 && shown_asked == &a);
	CHECK(!pvr_shown_drawn(&s, NULL, 7) && !pvr_shown_drawn(&s, NULL, 8) && pvr_shown_drawn(&s, NULL, 9));
	/* its own do not hold a program up */
	CHECK(!pvr_shown_drawn(&s, &a, 7) && pvr_shown_drawn(&s, &a, 8) && !pvr_shown_drawn(&s, &b, 8));
	CHECK(pvr_shown_others(&s, NULL) == 4 && pvr_shown_others(&s, &a) == 1 && pvr_shown_others(&s, &b) == 3);
	shown_through = 2;
	CHECK(pvr_shown_look(&s, &a, shown_over) && s.n == 2 && !pvr_shown_drawn(&s, NULL, 7) && pvr_shown_drawn(&s, NULL, 8));
	shown_through = 3;
	CHECK(pvr_shown_look(&s, &a, shown_over) && s.n == 1 && !pvr_shown_drawn(&s, NULL, 7));
	CHECK(pvr_shown_look(&s, &b, shown_over) && s.n == 0 && pvr_shown_drawn(&s, NULL, 7));
	/* full, and a program that ends takes only its own with it */
	/* one has his share and no more, whatever the others have; then there is no room for anybody */
	for (uint32_t i = 0; i < PVR_SHOWN_EACH; i++) CHECK(pvr_shown_add(&s, &a, i, i));
	CHECK(!pvr_shown_add(&s, &a, 99, 999) && pvr_shown_drawn(&s, NULL, 999) && pvr_shown_add(&s, &b, 99, 999) && !pvr_shown_drawn(&s, NULL, 999));
	CHECK(pvr_shown_look(&s, &b, NULL) && s.n == PVR_SHOWN_EACH);
	for (uint32_t i = PVR_SHOWN_EACH; i < PVR_SHOWN_MOST; i++) CHECK(pvr_shown_add(&s, &many[i / PVR_SHOWN_EACH], i, i));
	CHECK(!pvr_shown_add(&s, &b, 99, 999) && pvr_shown_drawn(&s, NULL, 999));
	CHECK(pvr_shown_look(&s, &many[1], NULL) && s.n == PVR_SHOWN_MOST - PVR_SHOWN_EACH);
	for (uint32_t i = 0; i < PVR_SHOWN_MOST; i++) CHECK(pvr_shown_drawn(&s, NULL, i) == (i / PVR_SHOWN_EACH == 1));
	CHECK(pvr_shown_add(&s, &b, 99, 999) && !pvr_shown_drawn(&s, NULL, 999));
}

int
main(void)
{
	mem = malloc(PVR71_RAW_SIZE);
	test_take();
	test_line();
	test_shown();
	for (shift = 12; shift <= 14; shift += 2) {
		test_memory();
		test_again_and_again();
		test_done_since();
		test_halves();
		test_given_up();
		test_over_not_gone();
		test_named_late();
		test_jobs();
		test_hang();
		test_end();
		test_any();
	}
	free(mem);
	printf("pvr_user_test: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
