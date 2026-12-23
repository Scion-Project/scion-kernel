/* SPDX-License-Identifier: MIT-0 */
/*
 * The page tables, heaps and address spaces of drivers/gpu/pvr/mmu on a computer: the GPU's reserved memory as an
 * array, the tables read by a walker written here from the format's description, the order of writes watched one by
 * one. tools/pvr-mmu-test.sh builds and runs it, and again against the headers with one mistake in each.
 */
#include "pvr_fw_model.h"
#include "hakios.pvr_vm.h"

static int checks, failed;
#define CHECK(x) do { checks++; if (!(x)) { failed++; if (failed < 20) printf("pvr_mmu_test: FAILED line %d: %s\n", __LINE__, #x); } } while (0)

#define PA 0xb9f00000ull
/* 16 KiB pages from the first heap's start to the shaders' end but for the fixed ones: as on the phone, in one range */
#define RANGE(first, last, size) ((uint64_t)(first) >> 21 | (uint64_t)(last) >> 21 << 19 | (uint64_t)(size) << 38)
static const uint64_t small[4], big[4] = { RANGE(0xb800000000, 0xbfffffffff, 1), RANGE(0xda00000000, 0xdaffffffff, 1), RANGE(0xe000000000, 0xe0ffffffff, 1), 0 };

/* the GPU's own way from an address to memory; ~0: a fault. *entry: the page's entry */
static uint64_t
gpu(uint64_t root, uint64_t va, unsigned shift, uint64_t *entry)
{
	uint32_t pc, page = 1u << shift;
	uint64_t pd, pt;
	pc = m((uint32_t)(root - PA) + (uint32_t)(va / 0x40000000ull) * 4);
	if (!(pc & 1)) return ~0ull;
	pd = m64((uint32_t)(((uint64_t)(pc & ~0xfu) << 8) - PA) + (uint32_t)(va % 0x40000000ull / 0x200000) * 8);
	if (!(pd & 1)) return ~0ull;
	pt = m64((uint32_t)((pd & ~31ull) - PA) + (uint32_t)(va % 0x200000 / page) * 8);
	if (!(pt & 1)) return ~0ull;
	*entry = pt;
	return (pt & 0xfffffff000ull) + va % page;
}

/* watching: at every write and barrier, no address may lead anywhere but to where it should or to a fault */
static uint64_t w_root, w_va, w_pa;
static unsigned w_shift, w_bad, w_seen;
static void
look(void)
{
	uint64_t e, got;
	if (w_root == 0) return;
	got = gpu(w_root, w_va, w_shift, &e);
	w_seen += got == w_pa;
	w_bad += got != ~0ull && (got != w_pa || e >> 58 != 0xf);
}
static unsigned since;                  /* entries that became valid with something before them not out yet */
static uint32_t last_wr, vm_root_end;   /* the catalogue, whose entries are 32 bits, comes first */
static void watch_wr(void *c, uint32_t off, uint32_t v)
{
	/* an entry that becomes valid needs everything before it out */
	if (w_root != 0 && (v & 1) && !(m(off) & 1) && fw.unflushed != 0 && ((off & 7) == 0 || off < vm_root_end)) since++;
	wr32(c, off, v); last_wr = off; look();
}
static void watch_flush(void *c) { flush(c); }
static const struct pvr_share_io io = { watch_wr, rd32, NULL };
static struct pvr_pool pool;
static struct pvr_forget forget;
static struct pvr_vm vm;
static struct pvr_share share;

static void
fresh(void)
{
	static const struct pvr_share_cfg cfg = { PA, 300000000u, 38400000u, 60000u, 3u, 3u, 0x13c000u };
	w_root = 0;
	memset(mem, 0xa5, PVR71_RAW_SIZE);
	memset(&fw, 0, sizeof(fw));
	fw.reserved_pa = PA;
	CHECK(pvr_share_build(&io, &cfg, &share) == PVR_SHARE_OK);
	CHECK(pvr_pool_init(&pool, &io, share.end) == 0);
	CHECK(pvr_forget_init(&forget, &pool) == 0);
	watch_flush(NULL);
}

static void
test_pool(void)
{
	uint32_t a, b, c, n = 0, all;
	struct pvr_pool q;
	fresh();
	CHECK(pvr_pool_init(&q, &io, share.end + 4) != 0 && pvr_pool_init(&q, &io, 0x1ff000) != 0 && pvr_pool_init(&q, &io, PVR71_CONFIG_HEAP) != 0);
	a = pvr_pool_take(&pool, 1); b = pvr_pool_take(&pool, 3); c = pvr_pool_take(&pool, 1);
	CHECK(a >= share.end && b == a + 0x1000 && c == b + 0x3000 && pool.taken == 6 && pvr_pool_take(&pool, 0) == 0);
	mem[(b + 0x2ffc) / 4] = 7; mem[b / 4] = 7;
	CHECK(pvr_pool_give(&pool, b + 4, 3) != 0 && pvr_pool_give(&pool, b, 0) != 0 && pvr_pool_give(&pool, share.end - 0x1000, 1) != 0);
	CHECK(pvr_pool_give(&pool, PVR71_CONFIG_HEAP, 1) != 0 && pvr_pool_give(&pool, PVR71_CONFIG_HEAP - 0x1000, 2) != 0 && pool.taken == 6);
	CHECK(pvr_pool_give(&pool, b, 3) == 0 && pvr_pool_give(&pool, b, 3) != 0 && m(b) == 7);
	CHECK(pvr_pool_take(&pool, 4) == c + 0x1000);                   /* not in the hole of 3 */
	mem[(b + 0x1000) / 4] = 7;
	CHECK(pvr_pool_take(&pool, 2) == b && m(b) == 0 && m(b + 0x1000) == 0);
	CHECK(pvr_pool_give(&pool, b, 3) != 0);                         /* the third is free: nothing given */
	CHECK(pvr_pool_take(&pool, 1) == b + 0x2000 && m(b + 0x2ffc) == 0);
	while ((a = pvr_pool_take(&pool, 1)) != 0) { CHECK(a + 0x1000 <= PVR71_CONFIG_HEAP); n++; }
	all = (PVR71_CONFIG_HEAP - share.end) / 0x1000;
	CHECK(pool.taken == all && n == all - 10);
	CHECK(fw.wrong == 0);
}

static void
test_ranges(void)
{
	uint64_t r[4] = { 0 };
	CHECK(pvr_mmu_shift_at(small, 0xb800000000) == 12 && pvr_mmu_shift(small, PVR_HEAP_USC_BASE, PVR_HEAP_USC_SIZE) == 12);
	CHECK(pvr_mmu_shift(big, PVR_HEAP_GENERAL_BASE, PVR_HEAP_GENERAL_SIZE) == 14 && pvr_mmu_shift(big, PVR_HEAP_PDS_BASE, PVR_HEAP_PDS_SIZE) == 14);
	CHECK(pvr_mmu_shift(big, PVR_HEAP_USC_BASE, PVR_HEAP_USC_SIZE) == 14);
	CHECK(pvr_mmu_shift_at(big, 0xbfffffffff) == 14 && pvr_mmu_shift_at(big, 0xc000000000) == 12 && pvr_mmu_shift_at(big, 0xb7ffffffff) == 12);
	CHECK(pvr_mmu_shift(big, 0xb800000000, 0x800200000) == 0 && pvr_mmu_shift(big, 0xb7ffe00000, 0x400000) == 0);
	CHECK(pvr_mmu_shift(big, 0xb800000000, 0) == 0 && pvr_mmu_shift(big, 0xb800004000, 0x200000) == 0 && pvr_mmu_shift(big, 0xb800000000, 0x4000) == 0);
	for (unsigned size = 0; size < 8; size++) {
		static const uint32_t want[8] = { 12, 14, 16, 18, 20, 21, 0, 0 };
		r[2] = RANGE(0x40000000, 0x401fffff, size);
		CHECK(pvr_mmu_shift_at(r, 0x40000000) == want[size] && pvr_mmu_shift_at(r, 0x401fffff) == want[size] && pvr_mmu_shift_at(r, 0x40200000) == 12);
	}
	r[2] = RANGE(0x40000000, 0x7fffffff, 2); r[1] = RANGE(0x50000000, 0x501fffff, 1);       /* the first that matches wins */
	CHECK(pvr_mmu_shift_at(r, 0x50000000) == 14 && pvr_mmu_shift_at(r, 0x50200000) == 16);
	CHECK(pvr_mmu_shift(r, 0x40000000, 0x40000000) == 0 && pvr_mmu_shift(r, 0x50200000, 0x10000000) == 16);
	r[1] = RANGE(0x50000000, 0x501fffff, 2);
	CHECK(pvr_mmu_shift(r, 0x40000000, 0x40000000) == 16);
	r[1] = RANGE(0x40000000, 0x401fffff, 1);
	CHECK(pvr_mmu_shift(r, 0x40000000, 0x40000000) == 0);           /* changes where a range ended, not where one starts */
}

static void
test_tables(unsigned shift)
{
	const uint64_t page = 1ull << shift;
	struct pvr_mmu t;
	uint64_t e = 0, root;
	uint32_t taken;
	fresh();
	CHECK(pvr_mmu_init(&t, &pool, PA + 8, false, watch_flush) == PVR_MMU_BAD && pvr_mmu_init(&t, &pool, (1ull << 40) - 0x1000, false, watch_flush) == PVR_MMU_BAD);
	CHECK(pvr_mmu_init(&t, &pool, PA, false, watch_flush) == PVR_MMU_OK && fw.unflushed == 0);
	root = PA + t.root;
	vm_root_end = t.root + 0x1000;
	CHECK(gpu(root, 0xb800000000, shift, &e) == ~0ull && pvr_mmu_walk(&t, 0xb800000000, shift) == 0);

	/* one page, watched: appears whole, goes at once */
	w_root = root; w_va = 0xb8001ff000 & ~(page - 1); w_pa = 0x9ff0000000ull; w_shift = shift; w_bad = w_seen = since = 0;
	CHECK(pvr_mmu_map(&t, w_va, w_pa, page, shift, 0) == PVR_MMU_OK && w_seen == 1 && w_bad == 0 && since == 0 && fw.unflushed == 0);
	CHECK(gpu(root, w_va + 5, shift, &e) == w_pa + 5 && (e & 2) == 0 && e >> 62 == 0);
	CHECK(pvr_mmu_walk(&t, w_va + 5, shift) == w_pa + 5);
	taken = pool.taken;
	/* a second in the same table: no new table */
	w_va += page; w_pa = 0x812340000ull; w_seen = 0;
	CHECK(pvr_mmu_map(&t, w_va, w_pa, page, shift, 1) == PVR_MMU_OK && w_bad == 0 && since == 0 && fw.unflushed == 0);
	CHECK(pool.taken == taken + ((w_va & 0x1fffff) == 0) && gpu(root, w_va, shift, &e) == w_pa && (e & 2) != 0);
	CHECK(pvr_mmu_map(&t, w_va, w_pa, page, shift, 0) == PVR_MMU_TAKEN && (gpu(root, w_va, shift, &e) == w_pa && (e & 2)));
	w_seen = 0;
	CHECK(pvr_mmu_unmap(&t, w_va, page, shift) == 1 && w_seen == 0 && w_bad == 0 && fw.unflushed == 0 && gpu(root, w_va, shift, &e) == ~0ull);
	CHECK(m(last_wr) == 0 && (last_wr & 7) == 4);
	CHECK(pvr_mmu_unmap(&t, w_va, page, shift) == 0);
	w_root = 0;
	CHECK(pvr_mmu_map(&t, 0xb8001f0000, 0x70000000, page, shift, 0) == PVR_MMU_OK && fw.unflushed == 0 && gpu(root, 0xb8001f0000, shift, &e) == 0x70000000);

	/* refused, nothing changed */
	taken = pool.taken;
	CHECK(pvr_mmu_map(&t, 0xb900000000 + page / 2, 0x90000000, page, shift, 0) == PVR_MMU_BAD);
	CHECK(pvr_mmu_map(&t, 0xb900000000, 0x90000000 + page / 2, page, shift, 0) == PVR_MMU_BAD);
	CHECK(pvr_mmu_map(&t, 0xb900000000, 0x90000000, page / 2, shift, 0) == PVR_MMU_BAD);
	CHECK(pvr_mmu_map(&t, 0xb900000000, 0x90000000, 0, shift, 0) == PVR_MMU_BAD);
	CHECK(pvr_mmu_map(&t, 0xb900000000, 0x90000000, page, 16, 0) == PVR_MMU_BAD);
	CHECK(pvr_mmu_map(&t, 0xb900000000, 0, page, shift, 0) == PVR_MMU_BAD);
	CHECK(pvr_mmu_map(&t, 1ull << 40, 0x90000000, page, shift, 0) == PVR_MMU_BAD);
	CHECK(pvr_mmu_map(&t, (1ull << 40) - page, 0x90000000, 2 * page, shift, 0) == PVR_MMU_BAD);
	CHECK(pvr_mmu_map(&t, 0xb900000000, (1ull << 40) - page, 2 * page, shift, 0) == PVR_MMU_BAD);
	CHECK(pool.taken == taken && gpu(root, (1ull << 40) - page, shift, &e) == ~0ull);

	/* over a directory's and a catalogue entry's end, and back */
	CHECK(pvr_mmu_map(&t, 0xb93ffe0000, 0x880000000ull, 0x240000, shift, 0) == PVR_MMU_OK);
	for (uint64_t off = 0; off < 0x240000; off += page) {
		CHECK(gpu(root, 0xb93ffe0000 + off + 1, shift, &e) == 0x880000001ull + off && pvr_mmu_walk(&t, 0xb93ffe0000 + off, shift) == 0x880000000ull + off);
	}
	CHECK(gpu(root, 0xb93ffe0000 - 1, shift, &e) == ~0ull && gpu(root, 0xb93ffe0000 + 0x240000, shift, &e) == ~0ull);
	/* something in the way at the end: all of it undone, the one there kept */
	CHECK(pvr_mmu_map(&t, 0xb93ffe0000 - 8 * page, 0x70000000, 9 * page, shift, 0) == PVR_MMU_TAKEN);
	CHECK(gpu(root, 0xb93ffe0000 - 8 * page, shift, &e) == ~0ull && gpu(root, 0xb93ffe0000 - page, shift, &e) == ~0ull && gpu(root, 0xb93ffe0000, shift, &e) == 0x880000000ull);
	CHECK(pvr_mmu_unmap(&t, 0xb93ffe0000 - 8 * page, 0x240000 + 8 * page, shift) == 0x240000 / page && gpu(root, 0xb940000000, shift, &e) == ~0ull);
	/* an entry nobody here wrote is not followed */
	e = m(t.root + 0xb94);
	mem[(t.root + 0xb94) / 4] = (uint32_t)((PA + PVR71_CONFIG_HEAP) >> 8) | 1;
	CHECK(pvr_mmu_map(&t, 0xb940000000, 0x70000000, page, shift, 0) == PVR_MMU_BROKEN);
	mem[(t.root + 0xb94) / 4] = 0x21;
	CHECK(pvr_mmu_walk(&t, 0xb940000000, shift) == 0 && pvr_mmu_map(&t, 0xb940000000, 0x70000000, page, shift, 0) == PVR_MMU_BROKEN);
	mem[(t.root + 0xb94) / 4] = (uint32_t)e;

	/* no page left for a table: nothing half done */
	{
		struct pvr_mmu other;
		uint32_t last = 0, p, had = t.tables;
		CHECK(pvr_mmu_init(&other, &pool, PA, false, watch_flush) == PVR_MMU_OK && had == 8);
		while ((p = pvr_pool_take(&pool, 1)) != 0) last = p;
		CHECK(pvr_mmu_map(&other, 0x1000000000, 0x70000000, page, shift, 0) == PVR_MMU_FULL && pvr_pool_left(&pool) == 0);
		CHECK(pvr_pool_give(&pool, last, 1) == 0);
		taken = pool.taken;
		CHECK(pvr_mmu_map(&other, 0x1000000000, 0x70000000, page, shift, 0) == PVR_MMU_FULL && pool.taken == taken && other.tables == 0);
		/* as many as are left for the others, and not one more: also when its directory is there */
		for (uint32_t i = 1; i < had; i++) CHECK(pvr_pool_give(&pool, last - i * 0x1000, 1) == 0);
		taken = pool.taken;
		CHECK(pvr_mmu_map(&t, 0xb800200000 + 0x20000000, 0x70000000, page, shift, 0) == PVR_MMU_FULL && pool.taken == taken);
		CHECK(pvr_mmu_map(&other, 0x1000000000, 0x70000000, page, shift, 0) == PVR_MMU_OK && pool.taken == taken + 2 && other.tables == 2);
		CHECK(pvr_pool_give(&pool, last - had * 0x1000, 1) == 0 && pvr_pool_give(&pool, last - (had + 1) * 0x1000, 1) == 0 && pvr_pool_give(&pool, last - (had + 2) * 0x1000, 1) == 0);
		CHECK(pvr_mmu_map(&t, 0xb800200000 + 0x20000000, 0x70000000, page, shift, 0) == PVR_MMU_OK && t.tables == had + 1);
		CHECK(pvr_mmu_map(&t, 0xb800200000 + 0x24000000, 0x70000000, page, shift, 0) == PVR_MMU_FULL);
		pvr_mmu_destroy(&other);
		CHECK(other.tables == 0);
	}
	taken = pool.taken;
	pvr_mmu_destroy(&t);
	CHECK(t.root == 0 && t.tables == 0 && taken - pool.taken == 10);
	taken = pool.taken;
	pvr_mmu_destroy(&t);
	CHECK(taken == pool.taken && fw.wrong == 0);
}

static void
test_heap(void)
{
	struct pvr_heap h;
	static struct pvr_range r[64];
	uint64_t bytes = 0;
	pvr_heap_init(&h, 0x10000000, 0x100000, 0x4000);
	CHECK(pvr_heap_take(&h, &r[0], 1, 0) == 0 && r[0].va == 0x10000000 && r[0].size == 0x4000);
	CHECK(pvr_heap_take(&h, &r[1], 0x4001, 0) == 0 && r[1].va == 0x10008000 && r[1].size == 0x8000);
	CHECK(pvr_heap_take(&h, &r[2], 0x4000, 0x10000) == 0 && r[2].va == 0x10020000);
	CHECK(pvr_heap_take(&h, &r[3], 0, 0) != 0 && pvr_heap_take(&h, &r[3], 0x4000, 0x6000) != 0 && pvr_heap_take(&h, &r[3], 0x100000, 0) != 0 && pvr_heap_take(&h, &r[3], ~0ull, 0) != 0);
	CHECK(pvr_heap_give(&h, &r[1]) == 0 && pvr_heap_give(&h, &r[1]) != 0 && r[1].size == 0);
	CHECK(pvr_heap_take(&h, &r[1], 0x4000, 0) == 0 && r[1].va == 0x10008000);               /* the lowest that holds it */
	CHECK(pvr_heap_take(&h, &r[3], 0xc0000, 0) == 0 && r[3].va == 0x10028000);
	CHECK(pvr_heap_take(&h, &r[4], 0x18000, 0) != 0);
	CHECK(pvr_heap_take(&h, &r[4], 0xc000, 0) == 0 && r[4].va == 0x10010000);               /* exactly up to the next */
	CHECK(pvr_heap_take(&h, &r[5], 0x10000, 0) == 0 && r[5].va == 0x100ec000 && pvr_heap_take(&h, &r[6], 0x4000, 0) != 0);  /* and to the end */
	for (int i = 0; i < 6; i++) CHECK(pvr_heap_give(&h, &r[i]) == 0);
	CHECK(h.first == NULL);
	/* many, in and out: never over each other, always a page between */
	srand(1);
	for (int n = 0; n < 4000; n++) {
		struct pvr_range *x = &r[rand() % 64], *a;
		if (x->size != 0) { bytes -= x->size; CHECK(pvr_heap_give(&h, x) == 0); continue; }
		if (pvr_heap_take(&h, x, 1 + (uint64_t)rand() % 0x10000, 0x1000ull << rand() % 5) == 0) bytes += x->size;
		for (a = h.first; a != NULL; a = a->next) {
			CHECK(a->va % 0x4000 == 0 && a->va >= 0x10000000 && a->va + a->size + 0x4000 <= 0x10100000);
			CHECK(a->next == NULL || a->next->va >= a->va + a->size + 0x4000);
		}
	}
	(void)bytes;
	/* a heap that does not begin at such a multiple itself */
	pvr_heap_init(&h, 0x10004000, 0x100000, 0x4000);
	memset(&r[0], 0, sizeof(r[0]));
	CHECK(pvr_heap_take(&h, &r[0], 0x4000, 0x10000) == 0 && r[0].va == 0x10010000);
}

static void
test_vm(const uint64_t *ranges, unsigned shift)
{
	static const uint64_t mixed[4] = { RANGE(0xb800000000, 0xbbffffffff, 1), 0, 0, 0 }, huge[4] = { RANGE(0xb800000000, 0xbfffffffff, 2), 0, 0, 0 };
	struct pvr_buffer b, c, d;
	uint64_t e = 0, root;
	uint32_t before;
	int slot;
	memset(&b, 0, sizeof(b)); memset(&c, 0, sizeof(c)); memset(&d, 0, sizeof(d));
	fresh();
	CHECK(pvr_vm_init(&vm, &pool, &forget, PA, mixed, false, watch_flush) == PVR_MMU_BAD && pvr_vm_init(&vm, &pool, &forget, PA, huge, false, watch_flush) == PVR_MMU_BAD);
	before = pool.taken;
	CHECK(pvr_vm_init(&vm, &pool, &forget, PA, ranges, false, watch_flush) == PVR_MMU_OK && fw.unflushed == 0);
	root = m64(vm.memctx);
	CHECK(root == PA + vm.mmu.root && m(vm.memctx + 8) == 0xffffffffu && vm.shift[PVR_HEAP_USC] == shift && pvr_vm_settled(&vm));
	CHECK(pvr_vm_reserve(&vm, &b, PVR_HEAP_GENERAL, 0x9000, 0) == PVR_MMU_OK && b.range.va == 0xb800000000 && b.range.size == 0xc000);
	CHECK(pvr_vm_reserve(&vm, &b, PVR_HEAP_GENERAL, 0x9000, 0) == PVR_MMU_BAD && pvr_vm_reserve(&vm, &c, PVR_HEAPS, 0x9000, 0) == PVR_MMU_BAD);
	CHECK(pvr_vm_reserve(&vm, &c, PVR_HEAP_USC, 0x4000, 0) == PVR_MMU_OK && c.range.va == 0xe000000000);
	CHECK(pvr_vm_reserve(&vm, &d, PVR_HEAP_PDS, 0x200000000ull, 0) == PVR_MMU_FULL && d.state == PVR_BUFFER_NONE);
	CHECK(pvr_vm_back(&vm, &d, 0, 0x70000000, 0x4000, 0) == PVR_MMU_BAD && pvr_vm_settled(&vm));
	CHECK(pvr_vm_back(&vm, &b, 0, 0x70000000, 0x4000, 0) == PVR_MMU_OK && pvr_vm_back(&vm, &b, 0x4000, 0x81230000, 0x8000, 0) == PVR_MMU_OK);
	CHECK(pvr_vm_back(&vm, &b, 0xc000, 0x70000000, 0x4000, 0) == PVR_MMU_BAD && pvr_vm_back(&vm, &b, 0x8000, 0x70000000, 0x8000, 0) == PVR_MMU_BAD);
	CHECK(pvr_vm_back(&vm, &c, 0, 0x90000000, 0x4000, 1) == PVR_MMU_OK && gpu(root, c.range.va, shift, &e) == 0x90000000 && (e & 2));
	CHECK(gpu(root, b.range.va + 0xbfff, shift, &e) == 0x81237fff && !(e & 2) && gpu(root, b.range.va + 0xc000, shift, &e) == ~0ull);

	/* the rule: not before the firmware wrote the number */
	CHECK(!pvr_vm_settled(&vm) && !pvr_vm_release(&vm, &b));
	slot = pvr_forget_send(&forget, &share, watch_flush);
	CHECK(slot == 0 && forget.sent == 1 && !pvr_vm_settled(&vm));
	fw_run(&share);
	CHECK(fw.forgets == 1 && pvr_vm_settled(&vm) && !pvr_vm_release(&vm, &b));
	/* a "forget" already on its way does not cover what is unmapped after it */
	CHECK(pvr_forget_send(&forget, &share, watch_flush) == 1);
	pvr_vm_unmap(&vm, &b, true);
	CHECK(gpu(root, b.range.va, shift, &e) == ~0ull && gpu(root, b.range.va + 0x8000, shift, &e) == ~0ull);
	fw_run(&share);
	CHECK(pvr_forget_done(&forget, 2) == 1 && !pvr_vm_release(&vm, &b) && !pvr_vm_settled(&vm) && vm.heap[0].first == &b.range);
	CHECK(pvr_vm_back(&vm, &b, 0, 0x70000000, 0x4000, 0) == PVR_MMU_BAD);
	e = b.gone_after;
	pvr_vm_unmap(&vm, &b, true);                                          /* twice: nothing more */
	CHECK(b.gone_after == e);
	/* the cache emptied first, and once */
	CHECK(forget.drop && fw.drops == 0 && pvr_forget_send(&forget, &share, watch_flush) == 3 && !forget.drop && !pvr_vm_release(&vm, &b));
	fw_run(&share);
	CHECK(fw.drops == 1 && fw.types[2] == 0x2abc0068 && fw.types[3] == 0x2abc0066 && !pvr_forget_wanted(&forget, vm.holds_after));
	CHECK(pvr_vm_settled(&vm) && pvr_vm_release(&vm, &b) && b.state == PVR_BUFFER_NONE && vm.heap[0].first == NULL && !pvr_vm_release(&vm, &b));
	/* a number that was never sent is not an answer */
	mem[forget.word / 4] = forget.sent + 1;
	CHECK(pvr_forget_done(&forget, 1) == -1 && !pvr_vm_settled(&vm));
	mem[forget.word / 4] = forget.sent;
	/* a full ring: not counted as sent */
	mem[(share.kccb_ctl) / 4] = 3;
	CHECK(pvr_forget_send(&forget, &share, watch_flush) < 0 && forget.sent == 3);
	forget.drop = true;
	CHECK(pvr_forget_send(&forget, &share, watch_flush) < 0 && forget.sent == 3 && forget.drop);
	mem[(share.kccb_ctl) / 4] = 2;                                  /* room for one of the two: both again, later */
	CHECK(pvr_forget_send(&forget, &share, watch_flush) < 0 && forget.sent == 3 && forget.drop);
	mem[(share.kccb_ctl) / 4] = 4;
	forget.drop = false;
	/* the core without power: what was unmapped is forgotten without a command, and its cache is empty */
	pvr_vm_unmap(&vm, &c, true);
	CHECK(!pvr_vm_release(&vm, &c) && !pvr_vm_destroy(&vm));
	pvr_forget_power_lost(&forget);
	CHECK(pvr_vm_release(&vm, &c) && !forget.drop);
	/* jobs left that may still use it: the page tables now, the cache when they are over */
	CHECK(!pvr_vm_drop(&vm, &c) && pvr_vm_reserve(&vm, &c, PVR_HEAP_USC, 0x4000, 0) == PVR_MMU_OK && !pvr_vm_drop(&vm, &c));
	forget.drop = true;
	pvr_vm_unmap(&vm, &c, false);
	CHECK(forget.drop);                                             /* somebody else's */
	forget.drop = false;
	CHECK(pvr_forget_wanted(&forget, vm.holds_after) && !pvr_vm_drop(&vm, &c) && pvr_forget_send(&forget, &share, watch_flush) == 4 && !pvr_vm_drop(&vm, &c));
	fw_run(&share);
	CHECK(fw.drops == 1 && !pvr_forget_wanted(&forget, vm.holds_after) && pvr_vm_drop(&vm, &c));
	CHECK(pvr_vm_settled(&vm) && !pvr_vm_release(&vm, &c) && pvr_forget_wanted(&forget, vm.holds_after));   /* work goes on meanwhile */
	CHECK(pvr_forget_send(&forget, &share, watch_flush) == 6 && !pvr_vm_release(&vm, &c));
	fw_run(&share);
	CHECK(fw.drops == 2 && pvr_vm_release(&vm, &c));
	/* numbers that go round */
	forget.sent = 0xfffffffeu; mem[forget.word / 4] = 0xfffffffeu;
	vm.holds_after = 0xfffffffeu;
	CHECK(pvr_vm_reserve(&vm, &b, PVR_HEAP_GENERAL, 0x4000, 0) == PVR_MMU_OK && pvr_vm_back(&vm, &b, 0, 0x70000000, 0x4000, 0) == PVR_MMU_OK);
	for (int i = 0; i < 3; i++) {
		pvr_vm_unmap(&vm, &b, true);
		CHECK(!pvr_vm_release(&vm, &b) && !pvr_vm_destroy(&vm) && pvr_forget_send(&forget, &share, watch_flush) == 8 + 2 * i);
		fw_run(&share);
		CHECK(pvr_vm_release(&vm, &b) && pvr_vm_reserve(&vm, &b, PVR_HEAP_GENERAL, 0x4000, 0) == PVR_MMU_OK);
	}
	pvr_vm_unmap(&vm, &b, true);
	CHECK(pvr_forget_send(&forget, &share, watch_flush) == 14);
	fw_run(&share);
	CHECK(pvr_vm_release(&vm, &b) && pvr_vm_settled(&vm));
	vm.holds_after++;
	CHECK(!pvr_vm_destroy(&vm));
	vm.holds_after--;
	CHECK(pvr_vm_destroy(&vm) && pool.taken == before && fw.wrong == 0);
	/* no page for the block: the tables are not left behind */
	while (pvr_pool_take(&pool, 1) != 0) { }
	CHECK(pvr_vm_init(&vm, &pool, &forget, PA, ranges, false, watch_flush) == PVR_MMU_FULL);
	CHECK(pvr_pool_give(&pool, share.end + 0x3000, 1) == 0);
	before = pool.taken;
	CHECK(pvr_vm_init(&vm, &pool, &forget, PA, ranges, false, watch_flush) == PVR_MMU_FULL && pool.taken == before);
}

/* the sorting unit's lists: found through the second catalogue and by nobody else, what it keeps of a picture in both */
static void
test_guarded(void)
{
	static const uint64_t none[4] = { 0 }, odd[4] = { RANGE(0xeb00000000, 0xebffffffff, 2), 0, 0, 0 };
	struct pvr_buffer pages, keeps, other;
	uint64_t e = 0, f = 0, first, second;
	uint32_t before;

	for (uint32_t two = 0; two < 2; two++) {
		memset(&pages, 0, sizeof(pages)); memset(&keeps, 0, sizeof(keeps)); memset(&other, 0, sizeof(other));
		fresh();
		before = pool.taken;
		CHECK(pvr_vm_init(&vm, &pool, &forget, PA, none, two, watch_flush) == PVR_MMU_OK && fw.unflushed == 0);
		first = m64(vm.memctx); second = m64(vm.memctx + 0x38);
		CHECK(two ? second != 0 && second != first && (second & 0xfff) == 0 : second == 0);
		CHECK(pvr_vm_reserve(&vm, &keeps, PVR_HEAP_KEEPS, 0x4000, 0) == 0 && keeps.range.va == 0xfa00000000ull);
		CHECK(pvr_vm_reserve(&vm, &pages, PVR_HEAP_PAGES, 0x4000, 0) == 0 && pages.range.va == 0xfa40000000ull);
		CHECK(pvr_vm_reserve(&vm, &other, PVR_HEAP_STATES, 0x4000, 0) == 0 && other.range.va == 0xf000000000ull);
		CHECK(pvr_vm_back(&vm, &pages, 0, 0x71000000, 0x4000, 0) == 0 && pvr_vm_back(&vm, &keeps, 0, 0x72000000, 0x4000, 0) == 0);
		CHECK(pvr_vm_back(&vm, &other, 0, 0x73000000, 0x4000, 0) == 0 && fw.unflushed == 0);
		CHECK(gpu(first, 0xfa40000123ull, 12, &e) == (two ? ~0ull : 0x71000123ull));
		CHECK(!two || (gpu(second, 0xfa40000123ull, 12, &e) == 0x71000123ull && gpu(second, 0xfa00000123ull, 12, &f) == 0x72000123ull && (f >> 58) == 0x1f));
		CHECK((e >> 58) == 0x1f && gpu(first, 0xfa00000123ull, 12, &f) == 0x72000123ull && (f >> 58) == 0x1f && (f & 2) == 0);
		CHECK(gpu(first, 0xf000000000ull, 12, &f) == 0x73000000ull && (f >> 58) == 0xf && (!two || gpu(second, 0xf000000000ull, 12, &f) == ~0ull));
		CHECK(pvr_mmu_walk(&vm.mmu, 0xfa40002004ull, 12) == 0x71002004ull);
		pvr_vm_unmap(&vm, &pages, true); pvr_vm_unmap(&vm, &keeps, true); pvr_vm_unmap(&vm, &other, true);
		CHECK(pvr_forget_send(&forget, &share, watch_flush) >= 0);
		fw_run(&share);
		CHECK(pvr_vm_release(&vm, &pages) && pvr_vm_release(&vm, &keeps) && pvr_vm_release(&vm, &other));
		CHECK(pvr_vm_destroy(&vm) && pool.taken == before);
	}
	/* a heap of a size there are no tables for is not there, and nothing else is the worse for it */
	CHECK(pvr_vm_init(&vm, &pool, &forget, PA, odd, true, watch_flush) == PVR_MMU_OK);
	CHECK(pvr_vm_reserve(&vm, &other, PVR_HEAP_LISTS, 0x4000, 0) == PVR_MMU_BAD && pvr_vm_reserve(&vm, &other, PVR_HEAP_RECORDS, 0x4000, 0) == 0);
	/* no page for the second catalogue */
	while (pvr_pool_take(&pool, 1) != 0) { }
	CHECK(pvr_pool_give(&pool, share.end + 0x3000, 1) == 0);
	before = pool.taken;
	CHECK(pvr_vm_init(&vm, &pool, &forget, PA, none, true, watch_flush) == PVR_MMU_FULL && pool.taken == before);
	fresh();
	/* a start at a multiple in memory, not in the range */
	CHECK((before = pvr_pool_take_at(&pool, 5, 4, PA + 0x2000)) != 0 && (PA + 0x2000 + before) % 0x4000 == 0);
	CHECK(pvr_pool_take_at(&pool, 1, 4, PA + 0x2000) > before + 0x4000);
}

int
main(void)
{
	mem = malloc(PVR71_RAW_SIZE);
	test_pool();
	test_ranges();
	test_tables(12);
	test_tables(14);
	test_heap();
	test_vm(small, 12);
	test_vm(big, 14);
	test_guarded();
	free(mem);
	printf("pvr_mmu_test: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
