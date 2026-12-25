/* SPDX-License-Identifier: MIT-0 */
/*
 * The programs and lists drivers/gpu/pvr/program makes for a PowerVR 71.x core, and the store job made of them
 * (drivers/gpu/pvr/job): words compared with known ones, what cannot be said refused, and the whole job run on
 * tools/pvr_core_model.h's core. Run by tools/pvr-program-test.sh.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pvr_core_model.h"
#include "hakios.pvr_launch.h"
#include "hakios.pvr_store_job.h"

#define RESERVED        0x90000000u
#define SHADERS         0x1100000u              /* offsets in the reserved range, 16 KiB each */
#define PROGRAMS        0x1104000u
#define LIST            0x1108000u
#define TARGET          0x110c000u
#define TABLES          0x1110000u
#define TARGET_VA       0x8000100000ull

static unsigned checks, failed;
#define CHECK(x) do { checks++; if (!(x)) { failed++; printf("pvr_program_test: FAILED line %d: %s\n", __LINE__, #x); } } while (0)
static const struct pvr_share_io io = { .wr32 = wr32, .rd32 = rd32 };

static void
test_usc(void)
{
	uint32_t w[4];
	pvr_usc_store(w, 0, 2, 4);
	CHECK(w[0] == 0x0404044e && w[1] == 0x180c021c && w[2] == 0x008003f0 && w[3] == 0x83000004);
	pvr_usc_store(w, 2, 4, 8);
	CHECK(w[0] == 0x0804044e && w[1] == 0x180c0a1c && w[2] == 0x010003f0 && w[3] == 0x83000004);
	pvr_usc_store(w, 4, 0, 64);
	CHECK(w[0] == 0x0004044e && w[1] == 0x180c121c && w[2] == 0x080003f0);
	CHECK(pvr_usc_end(0) == 0x8000031c && pvr_usc_end(PVR_USC_COUNTER_0) == 0x8000071c);
}

static void
test_pds(void)
{
	CHECK(PVR_PDS_UNLESS_SETUP(2) == 0xdcb40002 && PVR_PDS_STOP == 0xd2800000);
	CHECK(pvr_pds_out(PVR_PDS_FENCE, 0, 2, PVR_PDS_LAST) == 0xf4001003);
	CHECK(pvr_pds_out(PVR_PDS_SHADER, 0, 2, PVR_PDS_LAST) == 0xf4001002);
	CHECK(pvr_pds_out(PVR_PDS_SHADER, 4, 3, PVR_PDS_TASK) == 0xf8001812);
	/* the first two registers of four, then the other two: which, and which half of the 64 bits */
	CHECK(pvr_pds_inputs(0, 0) == 0x00000043 && pvr_pds_inputs(2, 0) == 0x0000040c);
	CHECK(pvr_pds_inputs(4, 1) == 0x80002043 && pvr_pds_inputs(6, 1) == 0x8000240c);
	CHECK(pvr_pds_shader(0x1000, 0) == 0x400 && pvr_pds_shader(0x1000, 3) == 0x400000400ull);
}

static bool
refused(struct pvr_dispatch d)
{
	uint32_t w[8];
	memset(w, 0x55, sizeof(w));
	return pvr_cdm_dispatch(w, &d) == 0 && w[0] == 0x55555555 && w[7] == 0x55555555;
}

/* workgroups that wait for all of themselves, and how many of them have room beside each other */
static void
test_cdm_meets(struct pvr_dispatch d)
{
	/* the first three on the core itself: more at once than this stop now and then (hakios.pvr_cdm.h) */
	static const struct { uint32_t local, temps, inputs; int own, meets; uint32_t units; } g[] = {
		{ 256, 91, 4, 1, 1, 26 }, { 256, 110, 4, 1, 1, 33 }, { 256, 240, 4, 1, 1, 65 }, { 256, 92, 4, 1, 1, 26 }, { 256, 93, 4, 1, 1, 33 },
		{ 384, 56, 4, 1, 1, 33 }, { 1024, 56, 4, 1, 1, 65 }, { 1024, 0, 0, 1, 1, 15 }, { 256, 91, 4, 0, 1, 26 }, { 128, 91, 4, 1, 1, 1 },
		{ 256, 91, 4, 1, 0, 1 }, { 256, 91, 4, 0, 0, 0 }, { 1024, 470, 4, 1, 1, 65 },
	};
	uint32_t w[8];

	for (unsigned i = 0; i < sizeof(g) / sizeof(g[0]); i++) {
		d.local[0] = g[i].local; d.temps = g[i].temps; d.inputs = g[i].inputs; d.own = g[i].own; d.meets = g[i].meets;
		CHECK(pvr_cdm_dispatch(w, &d) == 8 && w[6] == (0x1000 | g[i].units));
	}
}

/* workgroups of many sizes, as the stock driver had them: size, memory of their own, whether they meet; words 0 and 6 */
static void
test_cdm_groups(struct pvr_dispatch d)
{
	static const struct { uint32_t local; int own, meets; uint32_t first, seventh; } g[] = {
		{ 1, 1, 0, 0x2085, 0x04001001 }, { 4, 0, 0, 0x2085, 0x40001000 }, { 4, 1, 0, 0x2085, 0x10001001 }, { 16, 1, 0, 0x2085, 0x40001001 },
		{ 32, 0, 0, 0x2085, 0x00001000 }, { 32, 1, 0, 0x2085, 0x80001001 }, { 48, 1, 0, 0x2085, 0xc0001001 }, { 64, 1, 0, 0x2085, 0x00001001 },
		{ 100, 1, 0, 0x2085, 0x00001001 }, { 128, 0, 0, 0x102085, 0x00001000 }, { 128, 1, 0, 0x102085, 0x00001001 },
		{ 129, 0, 0, 0x2085, 0x00001000 }, { 129, 1, 1, 0x102085, 0x00001003 }, { 256, 0, 0, 0x102085, 0x00001000 },
		{ 256, 1, 1, 0x102085, 0x00001003 }, { 1024, 1, 1, 0x102085, 0x0000100f },
	};
	uint32_t w[8];

	d.inputs = 4;
	for (unsigned i = 0; i < sizeof(g) / sizeof(g[0]); i++) {
		d.local[0] = g[i].local; d.own = g[i].own; d.meets = g[i].meets;
		CHECK(pvr_cdm_dispatch(w, &d) == 8 && w[0] == g[i].first && w[6] == g[i].seventh && w[7] == (g[i].local - 1) << 20);
	}
	d.local[0] = 4; d.own = 1; d.meets = 0; d.arguments = 0x8000380000; d.groups[0] = 0;
	memset(w, 0x55, sizeof(w));
	CHECK(pvr_cdm_dispatch(w, &d) == 7 && w[0] == 0x20002085 && w[1] == 0x1d780 && w[2] == 0x1d700 && w[3] == 0x80 && w[4] == 0x380000);
	CHECK(w[5] == 0x10001001 && w[6] == 0x00300000 && w[7] == 0x55555555);
	pvr_cdm_once(w, 0x1f000, 0x1d680, 9, 47, 0);
	CHECK(w[0] == 6 && w[1] == 0x1f002 && w[2] == 0x1d680 && w[3] == 0 && w[4] == 0 && w[5] == 0 && w[6] == 0x02000003 && w[7] == 0);
	pvr_cdm_once(w, 0x1ee80, 0x1ef00, 6, 8, PVR_CDM_AFTER_SHADERS);
	CHECK(w[0] == 4 && w[1] == 0x1ee8a && w[2] == 0x1ef00 && w[6] == 0x02000001);
	pvr_cdm_link(w, 0x8000382800);
	CHECK(w[0] == 0x40000080 && w[1] == 0x382800);
}

/* the programs that start a workgroup's instances, set it up, and fill shared registers */
static void
test_group_programs(void)
{
	const struct pvr_group_start own = { .shader = 0x4124a0 << 2, .temps = 4, .ids = true, .meets = true, .own = true, .setup = 0x4124db << 2, .setup_temps = 4 };
	const struct pvr_group_start plain = { .shader = 0x4124a0 << 2, .ids = true, .setup = 0x4124a8 << 2 };
	const struct pvr_group_start none = { .shader = 0x4124a0 << 2, .setup = 0x4124a5 << 2 };
	static const uint32_t kept[14] = { 0x80000347, 0, 0x4124db, 4, 0x80000043, 0, 0x404124a0, 4,
		0xdcb40003, 0xf0000301, 0xf400080a, 0xf0002301, 0xf800281a, 0xd2800000 };
	static const uint32_t bare[13] = { 0, 0, 0x4124a8, 0, 0x80000043, 0, 0x4124a0, 0,
		0xdcb40002, 0xf400080a, 0xf0002301, 0xf800281a, 0xd2800000 };
	static const uint32_t once[10] = { 0x20700, 0x80, 0x90000008, 0, 0x40eaa0, 0, 0, 0, 0xf0001000, 0xf4001812 };
	const struct pvr_load load = { 0x8000020700, 0, 8 };
	uint32_t w[PVR_GROUP_PIECE_WORDS];
	struct pvr_piece p = pvr_group_piece(w, &own);

	CHECK(p.words == 14 && p.data_words == 8 && pvr_piece_code(&p) == 8 && memcmp(w, kept, sizeof(kept)) == 0 && pvr_group_inputs(&own) == 4);
	p = pvr_group_piece(w, &plain);
	CHECK(p.words == 13 && memcmp(w, bare, sizeof(bare)) == 0 && pvr_group_inputs(&plain) == 2);
	p = pvr_group_piece(w, &none);
	CHECK(p.words == 12 && w[4] == 0 && w[8] == 0xdcb40002 && w[10] == 0xf800281a && pvr_group_inputs(&none) == 0);
	p = pvr_shared_shader_piece(w, &load, 0x40eaa0 << 2, 0);
	CHECK(p.words == 10 && p.data_words == 6 && memcmp(w, once, sizeof(once)) == 0);
}

static void
test_cdm(void)
{
	struct pvr_dispatch d = { .data = 0x1d780, .code = 0x1d700, .data_words = 8, .inputs = 0, .groups = { 1, 1, 1 }, .local = { 1, 1, 1 } }, b;
	uint32_t w[8];
	CHECK(pvr_cdm_dispatch(w, &d) == PVR_CDM_WORDS);
	CHECK(w[0] == 0x85 && w[1] == 0x1d780 && w[2] == 0x1d700 && w[3] == 0 && w[4] == 0 && w[5] == 0 && w[6] == 0x10001000 && w[7] == 0);
	b = d;
	b.data_words = 9; b.inputs = 5;
	b.groups[0] = 7; b.groups[1] = 1; b.groups[2] = 0x10000;
	b.local[0] = 4; b.local[1] = 2; b.local[2] = 1;
	CHECK(pvr_cdm_dispatch(w, &b) == PVR_CDM_WORDS);
	CHECK(w[0] == 0x3087 && w[3] == 6 && w[4] == 0 && w[5] == 0xffff && w[6] == 0x80001000 && w[7] == 0x00300400);
	b.local[0] = 8; b.local[1] = 4; b.local[2] = 4;
	CHECK(pvr_cdm_dispatch(w, &b) == PVR_CDM_WORDS && w[0] == 0x103087 && w[6] == 0x1000 && w[7] == 0x00700c03);  /* 128 and more are said as 0 */
	b.local[0] = 24; b.local[1] = 1; b.local[2] = 1;
	CHECK(pvr_cdm_dispatch(w, &b) == PVR_CDM_WORDS && w[6] == 0x1000 && w[7] == 0x01700000);
	b.local[0] = 32; b.local[1] = 32; b.local[2] = 2;
	CHECK(refused(b));
	b.local[0] = 2; b.local[1] = 0x80000000u; b.local[2] = 1;
	CHECK(refused(b));
	b = d; b.data = 8; CHECK(refused(b));
	b = d; b.code = 4; CHECK(refused(b));
	b = d; b.data_words = 0; CHECK(refused(b));
	b = d; b.data_words = 193; CHECK(refused(b));
	b = d; b.inputs = 255; CHECK(refused(b));
	b = d; b.groups[1] = 0; CHECK(refused(b));
	b = d; b.local[2] = 0; CHECK(refused(b));
	b = d; b.arguments = 0x8000380002; CHECK(refused(b));
	b = d; b.arguments = 1ull << 48; CHECK(refused(b));
	test_cdm_groups(d);
	test_cdm_meets(d);
	pvr_cdm_fence(w, 0x19a80, 0x19b00, 0);
	CHECK(w[0] == 0xc8000002 && w[1] == 0x19a84 && w[2] == 0x19b00 && w[3] == 0 && w[4] == 0 && w[5] == 0 && w[6] == 0x10000000 && w[7] == 0);
	pvr_cdm_fence(w, 0x19a80, 0x19b00, 1);
	CHECK(w[0] == 0xd8000002 && w[1] == 0x19a86 && w[2] == 0x19b00 && w[6] == 0x10000000);
}

static void
test_body(void)
{
	const struct pvr_compute_job good = { .list = 0x8000380000, .stack = 0x8000056000, .state = 0x8000023000, .borders = 0x8000363000, .yuv = 0x8000000080 };
	struct pvr_compute_job b;
	uint32_t w[PVR71_CJ_WORDS + 1];
	memset(w, 0x55, sizeof(w));
	CHECK(pvr_compute_body(w, &good) == 0 && w[PVR71_CJ_WORDS] == 0x55555555);
	CHECK(w[2] == 0x000d8c00 && w[3] == 0x20 && w[4] == 0x20 && w[5] == 0x20 && w[6] == 0x380000 && w[7] == 0x80 && w[8] == 0x56000 && w[9] == 0x80);
	CHECK(w[0] == 0 && w[1] == 0 && w[10] == 0x1402083 && w[11] == 0 && w[12] == 0x23000 && w[13] == 0x80 && w[20] == 1 && w[21] == 0 && w[16] == 0);
	CHECK(w[18] == 0 && w[19] == 0);
	b = good; b.flags = PVR71_CJ_ATOMICS | PVR71_CJ_GROUP_WAITS; CHECK(pvr_compute_body(w, &b) == 0 && w[16] == 0x22);
	/* as the stock driver had it for these */
	b = good; b.scratch = 0x250; CHECK(pvr_compute_body(w, &b) == 0 && w[18] == 27 && w[19] == 0x250);
	b.scratch = 0x4b0; CHECK(pvr_compute_body(w, &b) == 0 && w[18] == 13 && w[19] == 0x4b0);
	b.scratch = 0x2ee0; CHECK(pvr_compute_body(w, &b) == 0 && w[18] == 1 && w[19] == 0x2ee0);
	b.scratch = 0x4b8; CHECK(pvr_compute_body(w, &b) == -1);
	b.scratch = 16; CHECK(pvr_compute_body(w, &b) == -1);
	b.scratch = PVR71_SCRATCH_MOST + 16; CHECK(pvr_compute_body(w, &b) == -1);
	CHECK(pvr_scratch(0) == 0 && pvr_scratch(4) == 592 && pvr_scratch(593) == 608 && pvr_scratch(1200) == 1200);
	CHECK(pvr_scratch(PVR71_SCRATCH_MOST) == PVR71_SCRATCH_MOST && pvr_scratch(PVR71_SCRATCH_MOST + 1) == 0);
	b = good; b.list = 0; CHECK(pvr_compute_body(w, &b) == -1);
	b = good; b.list += 16; CHECK(pvr_compute_body(w, &b) == -1);
	b = good; b.stack = 0; CHECK(pvr_compute_body(w, &b) == -1);
	b = good; b.stack += 0x80; CHECK(pvr_compute_body(w, &b) == -1);
	b = good; b.state = 0; CHECK(pvr_compute_body(w, &b) == -1);
	b = good; b.state += 0x40; CHECK(pvr_compute_body(w, &b) == -1);
	b = good; b.borders = 0; CHECK(pvr_compute_body(w, &b) == -1);
	b = good; b.borders += 0x20; CHECK(pvr_compute_body(w, &b) == -1);
	b = good; b.yuv = 0; CHECK(pvr_compute_body(w, &b) == -1);
	b = good; b.yuv += 0x20; CHECK(pvr_compute_body(w, &b) == -1);
}

/* page tables by hand, one 16 KiB page, so that the headers' own are not needed here */
static void
map(uint64_t va, uint32_t off)
{
	static uint32_t next;
	uint32_t *pc = &mem[(TABLES + (uint32_t)(va >> 30 & 1023) * 4) / 4];
	uint32_t pd, pt;
	if (va == 0) { next = TABLES + 0x1000; return; }
	if (!(*pc & 1)) { *pc = (uint32_t)((RESERVED + next) >> 8) | 1; next += 0x1000; }
	pd = (uint32_t)(((uint64_t)(*pc & ~15u) << 8) - RESERVED) + (uint32_t)(va >> 21 & 511) * 8;
	if (!(mem[pd / 4] & 1)) { const uint64_t e = (RESERVED + next) | 1; mem[pd / 4] = (uint32_t)e; mem[pd / 4 + 1] = (uint32_t)(e >> 32); next += 0x1000; }
	pt = (uint32_t)(((uint64_t)mem[pd / 4 + 1] << 32 | (mem[pd / 4] & ~31u)) - RESERVED) + (uint32_t)((va & 0x1fffff) >> 14) * 8;
	{ const uint64_t e = (RESERVED + off) | 1; mem[pt / 4] = (uint32_t)e; mem[pt / 4 + 1] = (uint32_t)(e >> 32); }
}

#define CX      0x1130000u
#define MC      0x1131000u
#define BODY    0x1132000u

static struct pvr_store_seen usc = { SHADERS, PVR_HEAP_USC_BASE + 0x8000 }, pds = { PROGRAMS, PVR_HEAP_PDS_BASE + 0x4000 }, list = { LIST, 0x8000200000ull };

static int
run(uint64_t target, uint64_t value, uint32_t bytes)
{
	uint32_t body[PVR71_CJ_WORDS];
	int r;
	memset(&fw, 0, sizeof(fw));
	fw.reserved_pa = RESERVED;
	core_there();
	memset(&mem[SHADERS / 4], 0, CX + 0x10000 - SHADERS);
	map(0, 0);
	map(usc.va, SHADERS); map(pds.va, PROGRAMS); map(list.va, LIST); map(TARGET_VA, TARGET);
	r = pvr_store_job(&io, &usc, &pds, &list, target, value, bytes, body);
	if (r != 0) return r;
	mem[(CX + 0x10) / 4] = PVR71_VA_UNCACHED | (CX + 0x800);
	mem[(CX + 0x68) / 4] = PVR71_VA_UNCACHED | MC;
	mem[MC / 4] = (uint32_t)(RESERVED + TABLES);
	mem[MC / 4 + 1] = 0;
	memcpy(&mem[BODY / 4], body, sizeof(body));
	CHECK(core_compute(CX, BODY, sizeof(body)) && core.wrong == 0 && fw.wrong == 0);
	CHECK(core.dispatches == 1 && core.setups == 1 && core.stores == 1 && core.fences == 2);
	core_write_back();
	return 0;
}

static void
test_job(void)
{
	const uint32_t at = (TARGET + 0x238) / 4;
	CHECK(run(TARGET_VA + 0x238, 0x1122334455667788ull, 8) == 0);
	CHECK(mem[at] == 0x55667788 && mem[at + 1] == 0x11223344 && mem[at - 1] == 0 && mem[at + 2] == 0);
	CHECK(run(TARGET_VA + 0x238, 0x1122334455667788ull, 4) == 0 && mem[at] == 0x55667788 && mem[at + 1] == 0);
	CHECK(run(TARGET_VA + 0x23c, 0x99, 4) == 0 && mem[at] == 0 && mem[at + 1] == 0x99);
	CHECK(run(TARGET_VA + 0x23c, 0x99, 8) == -1 && mem[LIST / 4] == 0 && mem[SHADERS / 4] == 0 && mem[PROGRAMS / 4] == 0);
	CHECK(run(TARGET_VA + 0x23a, 0x99, 4) == -1 && run(TARGET_VA, 0x99, 16) == -1 && run(TARGET_VA, 0x99, 0) == -1);
	/* a piece outside its heap, or at its very end */
	{
		const struct pvr_store_seen u = usc, p = pds, l = list;
		usc.va = PVR_HEAP_USC_BASE - 0x4000; CHECK(run(TARGET_VA, 1, 4) == -1);
		usc.va = PVR_HEAP_USC_BASE + PVR_HEAP_USC_SIZE - 0x40; CHECK(run(TARGET_VA, 1, 4) == -1);
		usc = u; usc.va += 8; CHECK(run(TARGET_VA, 1, 4) == -1);
		usc = u;
		pds.va = PVR_HEAP_PDS_BASE - 0x4000; CHECK(run(TARGET_VA, 1, 4) == -1);
		pds.va = PVR_HEAP_PDS_BASE + PVR_HEAP_PDS_SIZE - 0x100; CHECK(run(TARGET_VA, 1, 4) == -1);
		pds = p; pds.va += 8; CHECK(run(TARGET_VA, 1, 4) == -1);
		pds = p;
		list.va += 32; CHECK(run(TARGET_VA, 1, 4) == -1);
		list = l;
	}
}

int
main(void)
{
	mem = calloc(1, PVR71_RAW_SIZE);
	test_usc();
	test_pds();
	test_cdm();
	test_group_programs();
	test_body();
	test_job();
	free(mem);
	printf("pvr_program_test: %u checks, %u failed\n", checks, failed);
	return failed != 0;
}
