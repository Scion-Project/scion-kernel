/* SPDX-License-Identifier: MIT-0 */
/*
 * Pictures, the places for their triangles and the lists of free pages (drivers/gpu/pvr/render) on a computer, against
 * the models of the firmware and of the core's sorting unit in tools/pvr_fw_model.h and tools/pvr_draw_model.h.
 * tools/pvr-render-test.sh builds and runs it, and again against the headers with one mistake in each.
 */
#include "pvr_draw_model.h"
#include "hakios.pvr_draw.h"

static int checks, failed;
#define CHECK(x) do { checks++; if (!(x)) { failed++; if (failed < 20) printf("pvr_render_test: FAILED line %d: %s\n", __LINE__, #x); } } while (0)

#define PA 0xb9f00000ull
static const struct pvr_share_io io = { wr32, rd32, NULL };
static struct pvr_share share;
static struct pvr_pool pool;
static struct pvr_forget forget;
static struct pvr_vm vm;
static struct pvr_lists lists;
static struct pvr_draw d;
static bool guarded;
static uint32_t shift;

/* -- the kernel's memory: sixteens of KiB from all over, never two in a row -- */
#define GROUPS          8192u
#define GROUP_PA(g)     (0x880000000ull + ((uint64_t)((g) * 5 % GROUPS) << 15))
static bool group_used[GROUPS];
static uint32_t groups_out, groups_most = GROUPS, blocks_out;
struct block { uint32_t n, group[]; };

static bool
take(void *ctx, struct pvr_pages *p, uint32_t pages)
{
	const uint32_t n = (pages + 3) / 4;
	struct block *b;
	(void)ctx;
	CHECK(p->pages == 0 && pages != 0);
	if (n > groups_most - groups_out) return false;
	b = malloc(sizeof(*b) + n * 4);
	b->n = n;
	for (uint32_t i = 0, g = 0; i < n; g++) {
		if (!group_used[g]) { group_used[g] = true; b->group[i++] = g; }
	}
	groups_out += n;
	blocks_out++;
	*p = (struct pvr_pages){ b, pages };
	return true;
}

static uint64_t
address(void *ctx, const struct pvr_pages *p, uint32_t page)
{
	const struct block *b = p->owner;
	(void)ctx;
	CHECK(page < p->pages);
	return GROUP_PA(b->group[page / 4]) + page % 4 * 4096;
}

static void
give(void *ctx, struct pvr_pages *p)
{
	struct block *b = p->owner;
	(void)ctx;
	CHECK(p->pages != 0);
	for (uint32_t i = 0; i < b->n; i++) { CHECK(group_used[b->group[i]]); group_used[b->group[i]] = false; }
	groups_out -= b->n;
	blocks_out--;
	free(b);
	*p = (struct pvr_pages){ NULL, 0 };
}

static bool
is_page(uint64_t pa)
{
	const uint64_t at = pa - 0x880000000ull;

	return pa >= 0x880000000ull && at >> 15 < GROUPS && (at & 0x4000) == 0 && group_used[(at >> 15) * 3277 % GROUPS];   /* 5 * 3277 is 1 again */
}

static const struct pvr_pages_io pages = { take, address, give, NULL };

/* -- the kernel's side of it, as the driver does it -- */
static void
settle(void)
{
	if (!pvr_vm_settled(&vm)) {
		CHECK(pvr_forget_send(&forget, &share, flush) >= 0);
		fw_run(&share);
		CHECK(pvr_vm_settled(&vm));
	}
}

static uint32_t
listen(void)
{
	struct pvr_fwmsg g;
	uint32_t n = 0;
	while (pvr_fwmsg_take(&io, &share, &g, flush) == 1) {
		CHECK(pvr_lists_message(&lists, &io, &share, &g, flush) == PVR_LISTS_ANSWERED);
		n++;
	}
	return n;
}

/* the firmware as far as it gets, its questions answered */
static void
run(void)
{
	do {
		fw_run(&share);
	} while (listen() != 0);
	(void)pvr_draw_look(&d);
}

static void
fresh(void)
{
	static const struct pvr_share_cfg cfg = { PA, 300000000u, 38400000u, 60000u, 3u, 3u, 0x13c000u };
	uint64_t ranges[4] = { 0 };
	memset(mem, 0, PVR71_RAW_SIZE);
	memset(&fw, 0, sizeof(fw));
	memset(&lists, 0, sizeof(lists));
	fw.reserved_pa = PA;
	groups_most = GROUPS;
	CHECK(pvr_share_build(&io, &cfg, &share) == PVR_SHARE_OK && pvr_pool_init(&pool, &io, share.end) == 0 && pvr_forget_init(&forget, &pool) == 0);
	/* one page size everywhere */
	ranges[0] = (uint64_t)(shift == 14 ? 1 : 0) << 38 | 0x7ffffull << 19;
	CHECK(pvr_vm_init(&vm, &pool, &forget, PA, ranges, guarded, flush) == PVR_MMU_OK);
	draw_there(&share, is_page, shift);
}

static void
opened(void)
{
	fresh();
	CHECK(pvr_draw_open(&d, &vm, &pages, &lists, 40) == PVR_MMU_OK && d.phase == PVR_DRAW_OPEN && !pvr_vm_settled(&vm));
	settle();
}

/* the end, however long it takes; how many rounds */
static uint32_t
end(bool known)
{
	uint32_t n = 0;
	int got;
	pvr_draw_leave(&d, known);
	while ((got = pvr_draw_left(&d, &share)) == PVR_LET_GO_LATER && n < 100) {
		run();
		settle();
		n++;
	}
	CHECK(got == PVR_LET_GO_DONE && d.phase == PVR_DRAW_NONE && lists.first == NULL);
	CHECK(groups_out == 0 && blocks_out == 0);
	CHECK(fw.wrong == 0 && draw.wrong == 0);
	CHECK(pvr_vm_destroy(&vm) && pool.taken == 1);
	return n;
}

static struct pvr_pass
a_pass(uint32_t width, uint32_t height, uint32_t samples, bool spills)
{
	struct pvr_pass p;
	memset(&p, 0, sizeof(p));
	p.width = width; p.height = height; p.samples_log2 = (uint8_t)samples; p.pixel_words = 1;
	p.root = 0xeb00004000ull;
	p.end.images = 1; p.spill.images = spills ? 2 : 1;
	p.end.image[0][0] = 0x77; p.spill.image[0][0] = 0x77; p.spill.image[1][0] = 0x88;
	return p;
}

static int
send(uint32_t width, uint32_t height, uint32_t samples, bool spills, struct pvr_draw_waits sorts, struct pvr_draw_waits colours, uint32_t *number)
{
	struct pvr_pass p = a_pass(width, height, samples, spills);
	struct pvr_tiles *place = NULL;
	int why = pvr_draw_place(&d, &share, width, height, samples, &place);
	if (why != 0) return why;
	settle();
	why = pvr_draw_send(&d, &share, place, &p, sorts, colours, number);
	CHECK(why != 0 || fw.unflushed == 0);
	flush(NULL);                            /* what a job that was not sent left in a ring is nobody's */
	return why;
}
#define NO_WAITS (struct pvr_draw_waits){ NULL, 0 }

static uint32_t f(uint32_t off) { return m(off) - 0x40000000u; }

static void
test_open(void)
{
	uint32_t g, p, t, n = 0;
	opened();
	g = d.geometry.context; p = d.fragment.context;
	CHECK(p == g + 0x1e0 && (g & 0xfff) == 0 && m(g + 0xe0) == 2 && m(p + 0xe0) == 3 && m(g + 0x6c) == 40 && m(p + 0x6c) == 41);
	CHECK(m(g + 0x48) == 5000 && m(p + 0x48) == 5000 && f(g + 0x68) == vm.memctx && f(p + 0x68) == vm.memctx);
	CHECK(m64(g + 0xf0) >> 32 == 0xeb && m64(g + 0xf8) >> 32 == 0xb8 && m64(p + 0xf0) == m64(g + 0xf8) + 0x2000);
	CHECK(m(m(p) - 0x40000000u + 12) == 0x7fff && m(m(g) - 0x40000000u + 12) == 0x1fff);
	CHECK(pvr_mmu_walk(&vm.mmu, m64(g + 0xf0), shift) != 0 && pvr_mmu_walk(&vm.mmu, m64(p + 0xf0) + 0x1fff, shift) != 0);
	/* the page of zeros is nobody's to write */
	{
		uint64_t e = 0;
		CHECK(draw_walk(g, d.piece[PVR_DRAW_ZEROS].range.va, false, &e) != 0 && (e >> 1 & 1) != 0);
		CHECK(draw_walk(g, m64(g + 0xf8), false, &e) != 0 && (e >> 1 & 1) == 0);
	}
	/* a place of 1080 x 2424: 34 x 76 tiles, counted as 128 x 128 */
	CHECK(send(1080, 2424, 0, true, NO_WAITS, NO_WAITS, &n) == 0 && n == 1);
	t = d.tiles[PVR_DRAW_TILES - 1].block;
	CHECK(m64(t + 0x98) - m64(d.geometry.ring.bytes + 0x40) == 0x40000);
	CHECK(m(t + 0x6c) == 0x1000 && m(t + 0x16c) == 0x1000 && m(t + 0x8c) == 1);
	CHECK(f(t + 0x58) == t + 0x200 && f(t + 0x5c) == g + 0x800 && m(t + 0x200 + 0x18) == 96 && m(t + 0x200 + 0x20) == 96 && m(t + 0x200 + 0x1c) == 0 && m(t + 0x200 + 0x34) == 0);
	CHECK(m(g + 0x800 + 0x18) == 16384 && m(g + 0x800 + 0x1c) == 256 && m(g + 0x800 + 0x34) == 64 && m(g + 0x800 + 0x20) == 448);
	/* the commands: each half's ring by hand */
	{
		const uint32_t a = d.geometry.ring.bytes, b = d.fragment.ring.bytes, word = 0x40000000u | (t + 0x300);
		const uint32_t head[] = { 0x2abc00d4, 16, 1, 1, word, 0, 0x40000000u | (d.geometry.ring.ctl + 0x900), 0xc0de0000, 0x2abc80c9, 176, 1, 1, 1, 0x40000000u | t };
		const uint32_t tail[] = { 0x2abc00d5, 16, 1, 1, 0x40000000u | pvr_queue_word(&d.geometry, 1), 1, word, 1 };
		const uint32_t open = 0x40000000u | (d.fragment.ring.ctl + 0x900);
		const uint32_t start[] = { 0x2abc00d4, 8, 1, 1, open, 0xc0de0000, 0x2abc00d7, 8, 1, 1, word, 1, 0x2abc80cc, 592, 1, 1, 1, 0x40000000u | t };
		const uint32_t stop[] = { 0x2abc00d5, 16, 1, 1, 0x40000000u | pvr_queue_word(&d.fragment, 1), 1, word, 2 };
		const uint32_t kick[] = { 0x2abc0071, 0, 0x40000000u | g, 48 + 176 + 32, 0x1fff, 1, 0x40000000u | (t + 0xc0), 0, 0,
			0x40000000u | p, 48 + 2 * 608 + 32, 0x7fff, 1, 0x40000000u | (t + 0xc0), 0, 0 };
		const uint32_t slot = (m(share.kccb_ctl) - 1) & 0x3ff;
		CHECK(memcmp(&mem[a / 4], head, sizeof(head)) == 0 && memcmp(&mem[(a + 48 + 176) / 4], tail, sizeof(tail)) == 0);
		CHECK(m(a + 48 + 0xa0) == word && m(a + 48 + 0xa4) == 0);
		CHECK(memcmp(&mem[b / 4], start, sizeof(start)) == 0 && memcmp(&mem[(b + 48 + 2 * 608) / 4], stop, sizeof(stop)) == 0);
		CHECK(m(b + 64 + 592) == 0x2abc80cb && m(b + 64 + 608) == 1 && m(b + 64 + 612) == (0x40000000u | t));
		CHECK(m(b + 64 + 0xf8) == 0x77 && m(b + 64 + 0xf8 + 24) == 0x88 && m(b + 64 + 608 + 0xf8) == 0x77 && m(b + 64 + 608 + 0xf8 + 24) == 0);
		CHECK(memcmp(&mem[(share.kccb + slot * 0x70) / 4], kick, sizeof(kick)) == 0);
	}
	run();
	CHECK(draw.sorted == 1 && draw.coloured == 1 && draw.spilled == 0 && pvr_queue_job(&d.fragment, 1) == PVR_JOB_DONE && m(t + 0x300) == 2 && m(t + 0xc0) == 2 && m(t + 0xc4) == 2);
	CHECK(end(true) > 0);
	/* asked in this order: one half, the other with its list, the large list, the contexts */
	CHECK(fw.n_cleaned == 5 && fw.cleaned[0][0] == 1 && fw.cleaned[0][1] == t && fw.cleaned[1][0] == 2 && fw.cleaned[1][1] == t + 0x100 &&
	    fw.cleaned[2][0] == 3 && fw.cleaned[2][1] == g + 0x800 && fw.cleaned[3][0] == 0 && fw.cleaned[3][1] == g && fw.cleaned[4][1] == p);
	/* never used: nobody has to be asked */
	opened();
	(void)end(true);
	CHECK(fw.n_cleaned == 0);
}

/* no memory at one place after the other: nothing stays behind, and with one more there is enough */
static void
test_no_room(void)
{
	struct pvr_tiles *place = NULL;
	uint32_t enough = 0, hole;
	int why;
	for (uint32_t most = 0; enough == 0; most += most == 2 ? 124 : 1) {
		fresh();
		groups_most = most;
		why = pvr_draw_open(&d, &vm, &pages, &lists, 1);
		CHECK(why == PVR_MMU_OK || (why == PVR_MMU_FULL && d.phase == PVR_DRAW_LEAVING));
		if (why == PVR_MMU_OK) enough = most;
		(void)end(true);
	}
	CHECK(enough == 131);                   /* 512 pages and three pieces */
	for (uint32_t most = enough; place == NULL; most++) {
		fresh();
		groups_most = most;
		CHECK(pvr_draw_open(&d, &vm, &pages, &lists, 1) == PVR_MMU_OK);
		settle();
		why = pvr_draw_place(&d, &share, 100, 100, 0, &place);
		CHECK(why == 0 || (why == PVR_DRAW_NO_ROOM && place == NULL));
		CHECK((place != NULL) == (most == enough + 24 + 1));    /* 96 pages, and less than 16 KiB for tiles */
		if (place == NULL) {                    /* what there was memory for is given back, the rest goes on */
			for (int i = 0; i < 4; i++) { (void)pvr_draw_tidy(&d, &share); settle(); }
			CHECK(pvr_draw_tidy(&d, &share) == PVR_LET_GO_DONE && groups_out == enough && d.tiles[PVR_DRAW_TILES - 1].phase == PVR_TILES_NONE);
		}
		(void)end(true);
	}
	/* the reserved range's pages */
	for (uint32_t left = 0, done = 0; !done; left++) {
		fresh();
		for (hole = pool.first; hole < pool.end; hole++) {      /* all of it taken */
			pool.taken += !pvr_pool_is_used(&pool, hole);
			pool.used[hole / 32] |= 1u << hole % 32;
		}
		for (uint32_t i = 0; i < left; i++) CHECK(pvr_pool_give(&pool, 0x1fcf000 - i * 0x1000, 1) == 0);
		hole = pool.taken;
		why = pvr_draw_open(&d, &vm, &pages, &lists, 1);
		done = why == PVR_MMU_OK;
		CHECK(why == PVR_MMU_OK || why == PVR_MMU_FULL);
		pvr_draw_leave(&d, true);
		pvr_vm_unmap(&vm, &d.piece[0], true);
		settle();
		CHECK(pvr_draw_left(&d, &share) == PVR_LET_GO_DONE && groups_out == 0);
		CHECK(pool.taken - hole <= 40 && fw.wrong == 0);         /* page tables stay */
	}
	/* ... and for a place, which may fail with some of it mapped: it is there again for the next one */
	for (uint32_t left = 0, done = 0; !done; left++) {
		static uint32_t at[8192];
		uint32_t n = 0;
		opened();
		while (n < 8192 && (at[n] = pvr_pool_take(&pool, 1)) != 0) n++;
		CHECK(n > 1000 && n < 8192);
		for (uint32_t i = 0; i < left; i++) CHECK(pvr_pool_give(&pool, at[--n], 1) == 0);
		place = NULL;
		why = pvr_draw_place(&d, &share, 3000, 3000, 0, &place);
		done = why == 0;
		CHECK(why == 0 || why == PVR_DRAW_NO_ROOM);
		for (int i = 0; i < 4; i++) { settle(); why = pvr_draw_tidy(&d, &share); }
		CHECK(why == PVR_LET_GO_DONE && d.tiles[PVR_DRAW_TILES - 1].phase == (done ? PVR_TILES_OPEN : PVR_TILES_NONE));
		while (n != 0) CHECK(pvr_pool_give(&pool, at[--n], 1) == 0);
		(void)end(true);
	}
}

static void
test_pictures(void)
{
	uint32_t n = 0, last = 0, later = 0, c1 = 0, seen[2] = { 0, 0 };
	static struct pvr_queue c;
	opened();
	CHECK(pvr_queue_open(&c, &pool, vm.memctx, PVR71_ENGINE_COMPUTE, 9, "c", flush) == 0);
	srand(3);
	for (uint32_t i = 0; i < 1200; ) {
		const uint32_t w = 1 + (uint32_t)rand() % (rand() % 3 ? 600 : 3000), h = 1 + (uint32_t)rand() % (rand() % 3 ? 600 : 3000);
		struct pvr_wait wait[2] = { { &d.fragment, last }, { &c, c1 } };
		const uint32_t waits = last != 0 && rand() % 3 == 0 ? 1 + (c1 != 0) : 0;
		int why;
		draw.want = (uint32_t)rand() % 60;
		if (rand() % 10 == 0) CHECK(pvr_queue_send(&c, &share, PVR71_JOB_NOTHING, NULL, 0, wait, last != 0, &c1, flush) == 0 || (pvr_queue_look(&c), c1 = 0, true));
		why = send(w, h, (uint32_t)rand() % 16 ? 0 : (uint32_t)rand() % 4, rand() % 2, (struct pvr_draw_waits){ wait, rand() % 2 ? waits : 0 }, (struct pvr_draw_waits){ wait, waits }, &n);
		CHECK(why == 0 || why == PVR_DRAW_LATER);
		if (why == 0) {
			CHECK(n == last + 1 && d.geometry.sent == d.fragment.sent);
			last = n;
			i++;
		} else {
			later++;
		}
		if (why != 0 || rand() % 5 == 0) {
			run();
			(void)pvr_queue_look(&c);
			(void)pvr_draw_tidy(&d, &share);
			settle();
			CHECK(pvr_queue_job(&d.fragment, last) == PVR_JOB_DONE && draw.n_taken == 0);
		}
	}
	run();
	(void)pvr_queue_look(&c);
	CHECK(draw.sorted == 1200 && draw.coloured == 1200 && draw.spilled == 0 && later > 10);
	/* both halves of each in order, the first before the second; and the second picture's first before the first's second */
	for (uint32_t i = draw.n_orders - 2400; i < draw.n_orders; i++) {
		const uint32_t what = (draw.orders[i % 4096] >> 28) - 1, job = draw.orders[i % 4096] & 0xfffffff;
		CHECK(what < 2 && (seen[what] == 0 || job == seen[what] + 1));
		seen[what] = job;
		CHECK(seen[0] == 0 || seen[1] <= seen[0]);
	}
	CHECK(pvr_queue_close(&c, &pool));
	fw.n_contexts = 2; fw.context[0] = d.geometry.context; fw.context[1] = d.fragment.context;
	fw.end[0] = d.geometry.ring.written; fw.end[1] = d.fragment.ring.written; fw.target[0] = fw.target[1] = 0;
	(void)end(true);
}

/* which place a picture gets */
static void
test_places(void)
{
	struct pvr_tiles *t[8], *u;
	struct pvr_pass p = a_pass(100, 100, 0, false);
	uint32_t n = 0;
	opened();
	/* an idle one again and again, from the last one on; a larger picture gets a larger one */
	CHECK(pvr_draw_place(&d, &share, 100, 100, 0, &t[0]) == 0 && t[0]->side == 4 && pvr_draw_place(&d, &share, 128, 128, 0, &u) == 0 && u == t[0]);
	CHECK(pvr_draw_place(&d, &share, 129, 1, 0, &t[1]) == 0 && t[1] != t[0] && t[1]->side == 8);
	CHECK(pvr_draw_place(&d, &share, 1, 1, 0, &u) == 0 && u == t[0]);
	CHECK(pvr_draw_place(&d, &share, 1, 1, 2, &t[2]) == 0 && t[2] != t[0] && t[2] != t[1] && t[2]->samples_log2 == 2 && t[2]->side == 4);
	settle();
	/* a place too small for a picture is refused */
	p.width = 200;
	CHECK(pvr_draw_send(&d, &share, t[0], &p, NO_WAITS, NO_WAITS, &n) == PVR_DRAW_BAD);
	p.width = 0;
	CHECK(pvr_draw_send(&d, &share, t[0], &p, NO_WAITS, NO_WAITS, &n) == PVR_DRAW_BAD);
	p.width = 100; p.samples_log2 = 1;
	CHECK(pvr_draw_send(&d, &share, t[0], &p, NO_WAITS, NO_WAITS, &n) == PVR_DRAW_BAD && d.fragment.sent == 0 && t[0]->used == 0);
	p.samples_log2 = 0;
	/* all in use: the one that got its last picture first */
	for (uint32_t i = 0; i < 6; i++) CHECK(pvr_draw_place(&d, &share, 100, 100, 0, &t[i]) == 0 && (settle(), true) && pvr_draw_send(&d, &share, t[i], &p, NO_WAITS, NO_WAITS, &n) == 0 && n == i + 1);
	CHECK(pvr_draw_place(&d, &share, 100, 100, 0, &u) == 0 && u == t[0] && pvr_draw_send(&d, &share, u, &p, NO_WAITS, NO_WAITS, &n) == 0);
	CHECK(pvr_draw_place(&d, &share, 100, 100, 0, &u) == 0 && u == t[1]);
	CHECK(u->next == 1 && u->times[0] == 1 && u->times[1] == 0 && t[0]->next == 0 && t[0]->times[1] == 1);
	/* all in use and all too small: later, nothing given up; and once they rest one makes room */
	CHECK(send(3000, 3000, 0, false, NO_WAITS, NO_WAITS, &n) == PVR_DRAW_LATER && pvr_draw_tidy(&d, &share) == PVR_LET_GO_DONE);
	run();
	CHECK(send(3000, 3000, 0, false, NO_WAITS, NO_WAITS, &n) == PVR_DRAW_LATER && pvr_draw_tidy(&d, &share) == PVR_LET_GO_LATER);
	for (int i = 0; i < 10 && pvr_draw_tidy(&d, &share) == PVR_LET_GO_LATER; i++) { run(); settle(); }
	CHECK(pvr_draw_tidy(&d, &share) == PVR_LET_GO_DONE && fw.n_cleaned == 2 && send(3000, 3000, 0, false, NO_WAITS, NO_WAITS, &n) == 0 && n == 8);
	(void)end(true);
	/* of two that rest the smaller, wherever it is. The halves have regions of their own, before the ends they share */
	opened();
	CHECK(send(200, 200, 0, false, NO_WAITS, NO_WAITS, &n) == 0 && pvr_draw_place(&d, &share, 100, 100, 0, &t[0]) == 0 && t[0]->side == 4);
	run();
	CHECK(pvr_draw_place(&d, &share, 1, 1, 0, &u) == 0 && u == t[0] && pvr_draw_place(&d, &share, 200, 1, 0, &t[1]) == 0 && t[1]->side == 8 && t[1]->used == 1);
	for (int i = 0; i < 2; i++) {
		const struct pvr_tiles_turn one = pvr_tiles_turn(t[i]);
		struct pvr_tiles_turn two;
		pvr_tiles_taken(t[i], t[i]->used);
		two = pvr_tiles_turn(t[i]);
		CHECK(one.regions + two.regions == 2 * t[i]->memory_at.range.va + 0x1000 && one.regions != two.regions);
		CHECK(m64(one.target + 0x98) == t[i]->memory_at.range.va + 0x2000 && m64(two.target + 0x98) == m64(one.target + 0x98));
	}
	(void)end(true);
	/* the largest there is, and its memory behind its addresses */
	opened();
	CHECK(pvr_draw_place(&d, &share, 8192, 8192, 3, &u) == 0 && u->memory.pages * 4096ull == u->memory_at.range.size);
	for (uint32_t i = 0; i < u->memory.pages; i += 3) CHECK(draw_walk(d.geometry.context, u->memory_at.range.va + i * 4096ull, false, NULL) == address(NULL, &u->memory, i));
	CHECK(send(8192, 8192, 3, false, NO_WAITS, NO_WAITS, &n) == 0);
	run();
	CHECK(draw.coloured == 1);
	(void)end(true);
}

/* rings and the kernel's own full: nothing is half sent */
static void
test_full(void)
{
	struct pvr_tiles *place = NULL;
	struct pvr_pass p = a_pass(100, 100, 0, true);
	struct pvr_wait wait = { NULL, 1 };
	static struct pvr_queue c;
	uint32_t n = 0, x, sent = 0;
	int why;
	opened();
	CHECK(pvr_queue_open(&c, &pool, vm.memctx, PVR71_ENGINE_COMPUTE, 9, "c", flush) == 0);
	while ((why = send(100, 100, 0, true, NO_WAITS, NO_WAITS, &n)) == 0) sent++;
	CHECK(why == PVR_DRAW_LATER && sent - draw.coloured == 24 && d.fragment.sent == sent && d.geometry.sent == sent);       /* 32 KiB of 1296 and the end left out */
	run();
	x = m(share.kccb_ctl + 4);
	CHECK(pvr_draw_place(&d, &share, 100, 100, 0, &place) == 0);
	mem[share.kccb_ctl / 4] = (x - 1) & 0x3ff;
	CHECK(pvr_draw_send(&d, &share, place, &p, NO_WAITS, NO_WAITS, &n) == PVR_DRAW_LATER && d.fragment.sent == sent && d.geometry.sent == sent);
	mem[share.kccb_ctl / 4] = x;
	/* the second half can not be: the first is not either */
	x = d.geometry.ring.written;
	wait.queue = &c;                        /* a job that was never sent */
	CHECK(pvr_draw_send(&d, &share, place, &p, NO_WAITS, (struct pvr_draw_waits){ &wait, 1 }, &n) == PVR_DRAW_BAD && d.geometry.ring.written == x && d.geometry.sent == sent);
	CHECK(pvr_draw_send(&d, &share, place, &p, (struct pvr_draw_waits){ &wait, 1 }, NO_WAITS, &n) == PVR_DRAW_BAD);
	CHECK(pvr_draw_send(&d, &share, place, &p, NO_WAITS, NO_WAITS, &n) == 0 && n == sent + 1);
	run();
	CHECK(draw.coloured == sent + 1 && pvr_queue_close(&c, &pool));
	(void)end(true);
}

static void
test_grow(void)
{
	uint32_t n = 0, had;
	opened();
	/* some more than there are at first, then a great many */
	draw.want = 500;
	CHECK(send(1000, 1000, 0, true, NO_WAITS, NO_WAITS, &n) == 0);
	run();
	CHECK(draw.grown == 1 && draw.answers == 1 && draw.coloured == 1 && draw.spilled == 0 && d.everyone.given == 768 && d.everyone.ready == 96);
	draw.want = 9000;
	CHECK(send(1000, 1000, 0, true, NO_WAITS, NO_WAITS, &n) == 0);
	run();
	CHECK(draw.grown > 30 && draw.coloured == 2 && draw.spilled == 0 && d.everyone.given >= 9001 && d.everyone.ready == 256);
	/* more than there ever will be: some of it coloured, then the rest */
	draw.want = 40000;
	CHECK(send(1000, 1000, 0, true, NO_WAITS, NO_WAITS, &n) == 0);
	run();
	CHECK(draw.coloured == 3 && draw.spilled == 2 && d.everyone.given == 16384 && d.everyone.ready == 0);
	had = groups_out;
	CHECK(send(1000, 1000, 0, false, NO_WAITS, NO_WAITS, &n) == 0);
	run();
	CHECK(draw.coloured == 4 && draw.spilled == 2 && groups_out == had);
	(void)end(true);
	/* no memory for more */
	opened();
	groups_most = groups_out + 40;
	draw.want = 2000;
	CHECK(send(100, 100, 0, true, NO_WAITS, NO_WAITS, &n) == 0);
	run();
	CHECK(draw.coloured == 1 && draw.spilled >= 2 && d.everyone.given == 512 && d.everyone.ready == 0);
	groups_most = GROUPS;
	CHECK(send(100, 100, 0, true, NO_WAITS, NO_WAITS, &n) == 0);
	run();
	CHECK(draw.coloured == 2 && d.everyone.given > 2000);
	(void)end(true);
}

static void
test_messages(void)
{
	uint32_t say[28] = { 0x2abc0068, 0, 3, 1 }, n = 0, t, slot;
	struct pvr_freelist *own;
	struct pvr_fwmsg g;
	opened();
	draw.want = 700;
	CHECK(send(1000, 1000, 0, true, NO_WAITS, NO_WAITS, &n) == 0);
	run();
	draw.want = 30;
	CHECK(send(1000, 1000, 0, true, NO_WAITS, NO_WAITS, &n) == 0);
	run();
	own = d.tiles[PVR_DRAW_TILES - 1].own.id != 0 ? &d.tiles[PVR_DRAW_TILES - 1].own : NULL;
	CHECK(own != NULL && own->id != d.everyone.id);
	t = d.tiles[PVR_DRAW_TILES - 1].block;
	/* the entries gone, as after a reset in the middle of it */
	for (uint32_t i = 0; i < 96; i++) mem[(own->table + 0x100) / 4 + i] = 0;
	for (uint32_t i = 0; i < 16384; i++) mem[(d.everyone.table + 0x100) / 4 + i] = 0;
	mem[(d.everyone.table + 8) / 4] = 5; mem[(d.everyone.block + 0x20) / 4] = 7; mem[(d.everyone.block + 0x30) / 4] = 1; mem[(d.everyone.block + 0x3c) / 4] = 1;
	mem[(t + 0x6c) / 4] = 0xc; mem[(t + 0x16c) / 4] = 0;
	say[4] = (uint32_t)own->id; say[6] = 12345; say[7] = 6; say[8] = (uint32_t)d.everyone.id;
	CHECK(fw_say(&share, say, 28));
	slot = m(share.kccb_ctl);
	CHECK(listen() == 1);
	{
		const uint32_t want[] = { 0x2abc006d, 0, 3, 0, (uint32_t)own->id, 0, 12345, 0x80000006, (uint32_t)d.everyone.id, 0, 0, 0 };
		CHECK(memcmp(&mem[(share.kccb + slot * 0x70) / 4], want, sizeof(want)) == 0);
	}
	CHECK(m(t + 0x6c) == 0x808 && m(t + 0x16c) == 0x800);
	draw_check_list(d.geometry.context, d.everyone.block, true);
	draw_check_list(d.geometry.context, own->block, true);
	CHECK(m(d.everyone.block + 0x30) == 0 && m(d.everyone.block + 0x3c) == 0 && m(d.everyone.block + 0x20) + m(d.everyone.block + 0x34) == d.everyone.given);
	mem[(t + 0x6c) / 4] = mem[(t + 0x16c) / 4] = 0;
	CHECK(send(1000, 1000, 0, true, NO_WAITS, NO_WAITS, &n) == 0);
	run();
	CHECK(draw.coloured == 3 && draw.wrong == 0);
	/* what has no answer */
	memset(&g, 0, sizeof(g));
	g.word[0] = 0x2abc0068; g.word[2] = 13;
	CHECK(pvr_lists_message(&lists, &io, &share, &g, flush) == PVR_LISTS_LOST);
	g.word[0] = 0x2abc0067; g.word[2] = 999;
	CHECK(pvr_lists_message(&lists, &io, &share, &g, flush) == PVR_LISTS_LOST);
	g.word[2] = (uint32_t)own->id; g.word[3] = 1;
	CHECK(pvr_lists_message(&lists, &io, &share, &g, flush) == PVR_LISTS_LOST);
	g.word[0] = 0x2abc0069;
	CHECK(pvr_lists_message(&lists, &io, &share, &g, flush) == PVR_LISTS_NOT_MINE);
	(void)end(true);
}

/* done, "not yet", and an answer that is neither */
static void
test_let_go(void)
{
	static const struct { uint32_t answer; int is; } said[] = { { 1, PVR_LET_GO_DONE }, { 3, PVR_LET_GO_LATER }, { 5, PVR_LET_GO_NEVER }, { 2, PVR_LET_GO_NEVER }, { 0, PVR_LET_GO_LATER } };
	fresh();
	for (uint32_t i = 0; i < 5; i++) {
		struct pvr_let_go g = { 0, false };
		CHECK(pvr_let_go(&g, &io, &share, 0, 0x100000, flush) == PVR_LET_GO_LATER && g.asked);
		mem[(share.kccb_rtn + g.slot * 4) / 4] = said[i].answer;
		CHECK(pvr_let_go(&g, &io, &share, 0, 0x100000, flush) == said[i].is && g.asked == (said[i].is == PVR_LET_GO_LATER));
	}
}

static void
test_end(void)
{
	uint32_t n = 0, t;
	struct pvr_tiles *u;
	struct pvr_pass p = a_pass(100, 100, 0, true);
	/* with a picture on its way: nothing is given back before it is done */
	opened();
	fw.hang_job = 41 << 16 | 1;
	CHECK(send(100, 100, 0, true, NO_WAITS, NO_WAITS, &n) == 0);
	run();
	CHECK(fw.hung);
	pvr_draw_leave(&d, true);
	CHECK(pvr_draw_place(&d, &share, 100, 100, 0, &u) == PVR_DRAW_DEAD && pvr_draw_send(&d, &share, &d.tiles[5], &p, NO_WAITS, NO_WAITS, &n) == PVR_DRAW_DEAD);
	t = groups_out;
	for (int i = 0; i < 20; i++) { CHECK(pvr_draw_left(&d, &share) == PVR_LET_GO_LATER); run(); settle(); }
	CHECK(groups_out == t && fw.n_cleaned == 0);
	fw.hang_job = 0;
	(void)end(true);
	/* killed, and the firmware goes on with what is behind it */
	opened();
	fw.hang_job = 40 << 16 | 2;
	for (int i = 0; i < 4; i++) CHECK(send(100, 100, 0, true, NO_WAITS, NO_WAITS, &n) == 0);
	run();
	CHECK(pvr_draw_kill(&d) == 3 && pvr_queue_job(&d.fragment, 1) == PVR_JOB_DONE && pvr_queue_job(&d.fragment, 2) == PVR_JOB_FAILED);
	CHECK(pvr_draw_place(&d, &share, 100, 100, 0, &u) == PVR_DRAW_DEAD && pvr_draw_send(&d, &share, &d.tiles[5], &p, NO_WAITS, NO_WAITS, &n) == PVR_DRAW_DEAD);
	fw.hang_job = 0;
	(void)end(true);
	/* a firmware that was started again in the middle of it knows nothing: nobody is asked */
	opened();
	CHECK(send(100, 100, 0, true, NO_WAITS, NO_WAITS, &n) == 0);
	run();
	fw.stubborn = true;
	pvr_draw_leave(&d, true);
	for (int i = 0; i < 5; i++) { CHECK(pvr_draw_left(&d, &share) == PVR_LET_GO_LATER); run(); }
	pvr_forget_power_lost(&forget); flush(NULL);
	fw.n_contexts = 0;
	t = fw.n_types;
	(void)end(false);
	for (; t < fw.n_types; t++) CHECK(fw.types[t] != 0x2abc0069);
	/* ... or before it began */
	opened();
	CHECK(send(100, 100, 0, true, NO_WAITS, NO_WAITS, &n) == 0);
	fw.n_contexts = 0;
	mem[share.kccb_ctl / 4] = m(share.kccb_ctl + 4);
	CHECK(pvr_draw_kill(&d) == 1);
	(void)end(false);
	CHECK(fw.n_cleaned == 0);
	/* an answer that is an error */
	opened();
	CHECK(send(100, 100, 0, true, NO_WAITS, NO_WAITS, &n) == 0);
	run();
	pvr_draw_leave(&d, true);
	CHECK(pvr_draw_left(&d, &share) == PVR_LET_GO_LATER);
	{
		struct pvr_let_go go = { 0, false };
		CHECK(pvr_let_go(&go, &io, &share, 1, d.tiles[5].block, flush) == PVR_LET_GO_LATER && go.asked);
		n = go.slot;
		mem[(share.kccb_rtn + n * 4) / 4] = 3;  /* busy: asked again */
		CHECK(pvr_let_go(&go, &io, &share, 1, d.tiles[5].block, flush) == PVR_LET_GO_LATER && go.asked && go.slot != n);
		mem[(share.kccb_rtn + go.slot * 4) / 4] = 4;
		CHECK(pvr_let_go(&go, &io, &share, 1, d.tiles[5].block, flush) == PVR_LET_GO_NEVER);
	}
	(void)end(true);
}

static void
test_sizes(void)
{
	static const struct { struct pvr_freelist_size s; bool ok; } size[] = {
		{ { 96, 96, 0, 0 }, true }, { { 16384, 512, 256, 13 }, true }, { { 96, 0, 0, 0 }, false }, { { 96, 128, 0, 0 }, false },
		{ { 100, 96, 0, 0 }, false }, { { 128, 90, 0, 0 }, false }, { { 1024, 512, 100, 0 }, false }, { { 512, 256, 32, 51 }, false },
		{ { 16384, 512, 128, 13 }, false }, { { 2097152, 32, 1048576, 13 }, false },
	};
	struct pvr_freelist l;
	uint32_t block;
	for (unsigned i = 0; i < sizeof(size) / sizeof(size[0]); i++) CHECK(pvr_freelist_size_valid(&size[i].s) == size[i].ok);
	CHECK(pvr_tiles_side(1, 1) == 4 && pvr_tiles_side(128, 129) == 8 && pvr_tiles_side(8192, 1) == 256 && pvr_tiles_side(1080, 2424) == 128);
	CHECK(pvr_tiles_regions(128, 0) == 0x20000 && pvr_tiles_ends(128, 0) == 0x40000 && pvr_tiles_ends(256, 3) == 0x800000 && pvr_tiles_regions(4, 0) == 0x1000 && pvr_tiles_regions(128, 2) == 0x80000);
	fresh();
	block = pvr_pool_take(&pool, 1);
	CHECK(pvr_freelist_open(&l, &vm, &pages, block, &size[0].s, 0) == PVR_MMU_BAD && pvr_freelist_open(&l, &vm, &pages, block, &size[0].s, 1ull << 63) == PVR_MMU_BAD);
	CHECK(pvr_freelist_open(&l, &vm, &pages, block, &size[2].s, 1) == PVR_MMU_BAD && groups_out == 0);
	pvr_freelist_leave(&l);
	CHECK(pvr_freelist_left(&l));
	CHECK(pvr_tiles_open(&d.tiles[0], &vm, &pages, &lists, block, 5, 0) == PVR_MMU_BAD && pvr_tiles_open(&d.tiles[0], &vm, &pages, &lists, block, 512, 0) == PVR_MMU_BAD && pvr_tiles_open(&d.tiles[0], &vm, &pages, &lists, block, 4, 4) == PVR_MMU_BAD);
	pvr_tiles_leave(&d.tiles[0], true);
	CHECK(pvr_tiles_left(&d.tiles[0], &share) == PVR_LET_GO_DONE && pvr_tiles_left(&d.tiles[0], &share) == PVR_LET_GO_DONE && lists.first == NULL);
}

int
main(void)
{
	mem = malloc(PVR71_RAW_SIZE);
	for (int i = 0; i < 4; i++) {
		guarded = i & 1;
		shift = i & 2 ? 12 : 14;
		test_open();
		test_no_room();
		test_places();
		test_full();
		test_grow();
		test_messages();
		test_let_go();
	test_end();
		test_sizes();
		test_pictures();
	}
	free(mem);
	printf("pvr_render_test: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
