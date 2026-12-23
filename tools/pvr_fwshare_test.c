/* SPDX-License-Identifier: MIT-0 */
/*
 * drivers/gpu/pvr/hakios.pvr_fwshare.h and hakios.pvr_kccb.h on a computer: the GPU's reserved memory as an array
 * that counts every access outside it or to its private part, and a small model of the firmware's side of the two
 * rings. tools/pvr-fwshare-test.sh builds and runs it, and again against the headers with one mistake in each.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hakios.pvr_kccb.h"

static int checks, failed;
#define CHECK(x) do { checks++; if (!(x)) { failed++; printf("pvr_fwshare_test: FAILED line %d: %s\n", __LINE__, #x); } } while (0)

static uint32_t *mem;                   /* the whole reserved range, in words */
static unsigned char *written;          /* which words were written */
static unsigned outside, private_touch, flushes, writes_since_flush;
static uint32_t ready_at_write;         /* how many words had been written when "OS ready" was */
static uint32_t total_writes;

static void
wr32(void *ctx, uint32_t off, uint32_t value)
{
	(void)ctx;
	if ((off & 3u) != 0 || off >= PVR71_RAW_SIZE) {
		outside++;
		return;
	}
	if (off < PVR71_MAIN_HEAP) {
		private_touch++;        /* the firmware's own 2 MiB: never this code's to write */
		return;
	}
	total_writes++;
	if (off == PVR71_CONFIG_HEAP + PVR71_CC_OS && value == PVR71_OS_READY) {
		ready_at_write = total_writes;
	}
	mem[off / 4] = value;
	written[off / 4] = 1;
	writes_since_flush++;
}

static uint32_t
rd32(void *ctx, uint32_t off)
{
	(void)ctx;
	if ((off & 3u) != 0 || off >= PVR71_RAW_SIZE) {
		outside++;
		return 0xffffffffu;
	}
	if (off < PVR71_MAIN_HEAP) {
		private_touch++;
		return 0xffffffffu;
	}
	return mem[off / 4];
}

static void
flush(void *ctx)
{
	(void)ctx;
	flushes++;
	writes_since_flush = 0;
}

static const struct pvr_share_io io = { wr32, rd32, NULL };
static const struct pvr_share_cfg frankel = { 0xb9f00000ULL, 300000000u, 38400000u, 60000u, 3u, 1u, 0x13c000u };

static void
fresh(void)
{
	for (uint32_t i = 0; i < PVR71_RAW_SIZE / 4; i++) {
		mem[i] = 0xa5a5a5a5u;   /* whatever was there before: nothing may be taken for zero */
	}
	memset(written, 0, PVR71_RAW_SIZE / 4);
	outside = private_touch = flushes = writes_since_flush = 0;
	ready_at_write = total_writes = 0;
}

static uint32_t m(uint32_t off) { return mem[off / 4]; }
static uint64_t m64(uint32_t off) { return (uint64_t)mem[off / 4 + 1] << 32 | mem[off / 4]; }

/* a block the start data points to: its firmware address is the uncached base plus where it is, it is in the main
 * heap on a 4 KiB boundary, and all `len` bytes of it are zero */
static int
block_ok(uint32_t pointer_at, uint32_t off, uint32_t len)
{
	if (m(pointer_at) != (PVR71_VA_UNCACHED | off) || (off & 0xfffu) != 0 || off < PVR71_MAIN_HEAP ||
	    off + len > PVR71_CONFIG_HEAP) {
		return 0;
	}
	for (uint32_t i = 0; i < len; i += 4) {
		if (m(off + i) != 0 || !written[(off + i) / 4]) {
			return 0;
		}
	}
	return 1;
}

/* the firmware's side: takes `n` commands off the kernel's ring, marking each executed if its return word was cleared */
static void
fw_take(const struct pvr_share *s, unsigned n, uint32_t rtn)
{
	while (n--) {
		uint32_t rd = m(s->kccb_ctl + PVR71_CCB_READ);

		if (rd == m(s->kccb_ctl + PVR71_CCB_WRITE)) {
			return;
		}
		mem[(s->kccb_rtn + rd * 4) / 4] |= rtn;
		mem[(s->kccb_ctl + PVR71_CCB_READ) / 4] = (rd + 1) & 1023u;
	}
}

int
main(void)
{
	struct pvr_share s, t;
	struct pvr_share_cfg c;
	const uint32_t os = PVR71_CONFIG_HEAP + PVR71_CONFIG_STEP, si = PVR71_CONFIG_HEAP + 2 * PVR71_CONFIG_STEP;
	static const uint32_t km[] = PVR71_ALIGN_KM;
	uint32_t align, rc, data[26], offs[16];
	int slot;

	mem = malloc(PVR71_RAW_SIZE);
	written = malloc(PVR71_RAW_SIZE / 4);
	if (!mem || !written) {
		return 2;
	}
	CHECK(sizeof(km) / sizeof(km[0]) == PVR71_ALIGN_KM_N);

	/* the layout */
	fresh();
	memset(&s, 0xff, sizeof(s));
	CHECK(pvr_share_build(&io, &frankel, &s) == PVR_SHARE_OK);
	CHECK(outside == 0 && private_touch == 0);
	CHECK(s.conn == 0x1fd0000u && s.osinit == 0x1fe0000u && s.sysinit == 0x1ff0000u);
	CHECK(m(os + PVR71_OI_HWRINFO) == 0x40200000u);        /* the first block: the uncached base plus the main heap's start */
	CHECK(block_ok(os + PVR71_OI_HWRINFO, s.hwrinfo, PVR71_SZ_HWRINFO));
	CHECK(block_ok(os + PVR71_OI_KCCB, s.kccb, 1024u * 0x70u));
	CHECK(block_ok(os + PVR71_OI_KCCB_RTN, s.kccb_rtn, 1024u * 4u));
	CHECK(block_ok(os + PVR71_OI_FWCCB, s.fwccb, 32u * 0x70u));
	CHECK(m(s.osdata) == 0x40000);           /* the one thing said there */
	mem[s.osdata / 4] = 0;
	CHECK(block_ok(os + PVR71_OI_OSDATA, s.osdata, PVR71_SZ_OSDATA));
	CHECK(block_ok(si + PVR71_SI_TRACEBUF, s.tracebuf, PVR71_SZ_TRACEBUF));
	CHECK(m(s.sysdata) == 0x20450);          /* and the one here */
	mem[s.sysdata / 4] = 0;
	CHECK(block_ok(si + PVR71_SI_SYSDATA, s.sysdata, PVR71_SZ_SYSDATA));
	CHECK(m(os + PVR71_OI_KCCB_CTL) == (PVR71_VA_UNCACHED | s.kccb_ctl) && m(os + PVR71_OI_FWCCB_CTL) == (PVR71_VA_UNCACHED | s.fwccb_ctl));
	CHECK(m(s.kccb_ctl + PVR71_CCB_WRITE) == 0 && m(s.kccb_ctl + PVR71_CCB_READ) == 0 && m(s.kccb_ctl + PVR71_CCB_MASK) == 1023u);
	CHECK(m(s.fwccb_ctl + PVR71_CCB_WRITE) == 0 && m(s.fwccb_ctl + PVR71_CCB_READ) == 0 && m(s.fwccb_ctl + PVR71_CCB_MASK) == 31u);
	CHECK(m(os + PVR71_OI_HWR_DUMP_LIMIT) == 1);
	/* the four small blocks are there and apart */
	CHECK(m(os + PVR71_OI_GPU_UTIL) != 0 && m(os + PVR71_OI_HWPERF_CFG) != 0 && m(os + PVR71_OI_HWPERF_DATA) != 0 && m(os + PVR71_OI_HWPERF_CTL) != 0);
	/* every block is its own: no two start in the same place, and each starts after the one before it ends */
	offs[0] = s.hwrinfo; offs[1] = s.kccb_ctl; offs[2] = s.kccb; offs[3] = s.kccb_rtn; offs[4] = s.fwccb_ctl; offs[5] = s.fwccb;
	offs[6] = s.osdata; offs[7] = m(os + PVR71_OI_GPU_UTIL) & ~PVR71_VA_UNCACHED; offs[8] = m(os + PVR71_OI_HWPERF_CFG) & ~PVR71_VA_UNCACHED;
	offs[9] = m(os + PVR71_OI_HWPERF_DATA) & ~PVR71_VA_UNCACHED; offs[10] = m(os + PVR71_OI_HWPERF_CTL) & ~PVR71_VA_UNCACHED;
	offs[11] = s.fault; offs[12] = s.tracebuf; offs[13] = s.sysdata; offs[14] = m(si + PVR71_SI_ALIGN_CHECKS) & ~PVR71_VA_UNCACHED;
	offs[15] = s.runtime_cfg;
	CHECK(offs[0] == PVR71_MAIN_HEAP);
	for (unsigned i = 1; i < 16; i++) {
		CHECK(offs[i] > offs[i - 1] && (offs[i] & 0xfffu) == 0);
	}
	CHECK(offs[3] - offs[2] == 1024u * 0x70u && offs[4] - offs[3] == 0x1000u && offs[8] - offs[7] == 0x3000u);
	CHECK(s.end > s.runtime_cfg && s.end <= PVR71_CONFIG_HEAP && s.end == s.runtime_cfg + 0x1000u);
	/* the system's data */
	CHECK(m64(si + PVR71_SI_FAULT_PA) == 0xb9f00000ULL + s.fault);
	CHECK(m(s.fault) == 0xdeadbeefu && m(s.fault + 0xffc) == 0xdeadbeefu && m(s.fault + 0x1000) != 0xdeadbeefu);
	CHECK(m64(si + PVR71_SI_PDS_BASE) == 0xda00000000ULL && m64(si + PVR71_SI_USC_BASE) == 0xe000000000ULL);
	CHECK(m64(si + PVR71_SI_FBCDC_BASE) == 0xec00000000ULL && m64(si + PVR71_SI_FBCDC_LARGE) == 0xec40000000ULL);
	CHECK(m64(si + PVR71_SI_TEXTURE_BASE) == 0xf000000000ULL && m64(si + PVR71_SI_PDS_INDIRECT) == 0xed00000000ULL);
	CHECK(m(si + PVR71_SI_CORE_HZ) == 300000000u && m(si + PVR71_SI_SOC_HZ) == 38400000u && m(si + PVR71_SI_APM_MS) == 60000u);
	CHECK(m(si + PVR71_SI_MARKER) == 1 && m(si + PVR71_SI_STARTED) == 0 && m(si + PVR71_SI_STARTED_TIME) == 0);
	CHECK(m64(si + 0x150) == 0xe1c013c000ULL && m64(si + 0x158) == 0);
	align = m(si + PVR71_SI_ALIGN_CHECKS) & ~PVR71_VA_UNCACHED;
	CHECK(m(align) == 28u && m(align + 4) == 0x3b8u && m(align + 4 + 27 * 4) == 0x8u && m(align + 4 + 28 * 4) == 0);
	for (unsigned i = 0; i < 28; i++) {
		CHECK(m(align + 4 + i * 4) == km[i]);
	}
	rc = s.runtime_cfg;
	CHECK(m(si + PVR71_SI_RUNTIME_CFG) == (PVR71_VA_UNCACHED | rc));
	CHECK(m(rc + PVR71_RC_APM_MS) == 60000u && m(rc + PVR71_RC_APM_PERSISTENT) == 1 && m(rc + PVR71_RC_CORE_HZ) == 300000000u);
	CHECK(m(rc + PVR71_RC_SOC_HZ) == 38400000u && m(rc + PVR71_RC_HCS_MS) == 0xffffffffu && m(rc + PVR71_RC_WDG_US) == 2000000u);
	CHECK(m(rc + 0x14) == 3u && m(rc + 0x18) == 1u);
	/* the connection: this OS ready, the firmware's word zero, and "ready" the very last word written */
	CHECK(m(s.conn + PVR71_CC_OS) == PVR71_OS_READY && m(s.conn + PVR71_CC_FW) == 0);
	CHECK(ready_at_write == total_writes && total_writes > 1000);
	/* the three fixed blocks hold nothing that was there before */
	for (uint32_t i = 0; i < PVR71_SZ_OSINIT; i += 4) {
		CHECK(m(os + i) != 0xa5a5a5a5u);
	}
	for (uint32_t i = 0; i < PVR71_SZ_SYSINIT; i += 4) {
		CHECK(m(si + i) != 0xa5a5a5a5u);
	}
	CHECK(m(s.conn + 8) == 0 && m(s.conn + 12) == 0);
	/* nothing past the blocks, nothing between the main heap's end and the fixed ones */
	CHECK(!written[s.end / 4] && !written[(PVR71_CONFIG_HEAP - 4) / 4] && !written[(si + PVR71_SZ_SYSINIT) / 4]);
	CHECK(!pvr_share_started(&io, &s) && !pvr_share_active(&io, &s));
	mem[(si + 0xc0) / 4] = 1;
	CHECK(pvr_share_started(&io, &s) && !pvr_share_active(&io, &s));
	mem[(s.conn + PVR71_CC_FW) / 4] = 1;
	CHECK(!pvr_share_active(&io, &s));
	mem[(s.conn + PVR71_CC_FW) / 4] = 2;
	CHECK(pvr_share_active(&io, &s));

	/* the same twice gives the same */
	fresh();
	CHECK(pvr_share_build(&io, &frankel, &t) == PVR_SHARE_OK && memcmp(&s, &t, sizeof(s)) == 0);

	/* no section told: the word stays zero */
	fresh();
	c = frankel; c.coremem_off = 0;
	CHECK(pvr_share_build(&io, &c, &t) == PVR_SHARE_OK && m64(si + 0x150) == 0);

	/* what is refused, with nothing marked ready */
	fresh(); c = frankel; c.core_hz = 0;
	CHECK(pvr_share_build(&io, &c, &t) == PVR_SHARE_BAD_CFG && total_writes == 0);
	fresh(); c = frankel; c.soc_hz = 0;
	CHECK(pvr_share_build(&io, &c, &t) == PVR_SHARE_BAD_CFG && total_writes == 0);
	fresh(); c = frankel; c.apm_ms = 0;
	CHECK(pvr_share_build(&io, &c, &t) == PVR_SHARE_BAD_CFG && total_writes == 0);
	fresh(); c = frankel; c.pow_units = 0;
	CHECK(pvr_share_build(&io, &c, &t) == PVR_SHARE_BAD_CFG && total_writes == 0);
	fresh(); c = frankel; c.coremem_off = PVR71_MAIN_HEAP;
	CHECK(pvr_share_build(&io, &c, &t) == PVR_SHARE_BAD_CFG && total_writes == 0);
	fresh(); c = frankel; c.coremem_off = 0x13c004u;
	CHECK(pvr_share_build(&io, &c, &t) == PVR_SHARE_BAD_CFG && total_writes == 0);
	fresh(); c = frankel; c.rac_units = 0;          /* a core without ray tracing is a core */
	CHECK(pvr_share_build(&io, &c, &t) == PVR_SHARE_OK);

	/* the heap's edge: a block that ends exactly at the fixed ones fits, one byte more does not, and sizes that wrap do not */
	{
		uint32_t next = PVR71_CONFIG_HEAP - 0x2000u;

		fresh();
		CHECK(pvr_share_alloc(&io, &next, 0x2000u) == PVR71_CONFIG_HEAP - 0x2000u && next == PVR71_CONFIG_HEAP);
		CHECK(pvr_share_alloc(&io, &next, 1u) == 0 && next == PVR71_CONFIG_HEAP);
		next = PVR71_CONFIG_HEAP - 0x1000u;
		CHECK(pvr_share_alloc(&io, &next, 0x1001u) == 0 && next == PVR71_CONFIG_HEAP - 0x1000u);
		CHECK(pvr_share_alloc(&io, &next, 0xfffff001u) == 0 && pvr_share_alloc(&io, &next, 0xffffffffu) == 0 && pvr_share_alloc(&io, &next, 0) == 0);
		next = PVR71_CONFIG_HEAP + 0x1000u;
		CHECK(pvr_share_alloc(&io, &next, 4u) == 0);
		CHECK(outside == 0 && private_touch == 0 && !written[PVR71_CONFIG_HEAP / 4]);
	}

	/* the ring */
	fresh();
	CHECK(pvr_share_build(&io, &frankel, &s) == PVR_SHARE_OK);
	flushes = 0;
	mem[s.kccb_rtn / 4] = 0x7u;                     /* an old answer in slot 0 */
	slot = pvr_kccb_post(&io, &s, PVR71_CMD_HEALTH, NULL, 0, 1, flush);
	CHECK(slot == 0 && flushes == 2 && writes_since_flush == 0);
	CHECK(m(s.kccb) == PVR71_CMD_HEALTH && m(s.kccb + 4) == 0 && m(s.kccb + 0x6c) == 0 && m(s.kccb_ctl + PVR71_CCB_WRITE) == 1);
	CHECK(m(s.kccb_rtn) == 0);                      /* cleared, because it is waited for */
	CHECK(!pvr_kccb_consumed(&io, &s, 0) && pvr_kccb_result(&io, &s, 0) == 0);
	fw_take(&s, 1, 0x1u);
	CHECK(pvr_kccb_consumed(&io, &s, 0) && pvr_kccb_result(&io, &s, 0) == 1);
	CHECK(pvr_fwccb_pending(&io, &s) == 0 && pvr_fwccb_first(&io, &s) == 0);

	/* a payload, not waited for: the return word is left alone */
	for (unsigned i = 0; i < 26; i++) {
		data[i] = 0x1000u + i;
	}
	mem[(s.kccb_rtn + 4) / 4] = 0x5u;
	slot = pvr_kccb_post(&io, &s, PVR71_CMD_STATEFLAGS, data, 26, 0, flush);
	CHECK(slot == 1 && m(s.kccb + 0x70) == PVR71_CMD_STATEFLAGS && m(s.kccb + 0x70 + 8) == 0x1000u && m(s.kccb + 0x70 + 0x6c) == 0x1019u);
	CHECK(m(s.kccb_rtn + 4) == 0x5u && m(s.kccb + 0xe0) == 0);
	CHECK(pvr_kccb_post(&io, &s, PVR71_CMD_STATEFLAGS, data, 27, 0, flush) == PVR_KCCB_BAD && m(s.kccb_ctl + PVR71_CCB_WRITE) == 2);
	/* a short payload leaves the rest of the command zero, whatever the slot held */
	mem[(s.kccb + 2 * 0x70 + 0x20) / 4] = 0x99u;
	slot = pvr_kccb_post(&io, &s, PVR71_CMD_STATEFLAGS, data, 2, 1, flush);
	CHECK(slot == 2 && m(s.kccb + 2 * 0x70 + 0x20) == 0 && m(s.kccb + 2 * 0x70 + 0xc) == 0x1001u && m(s.kccb + 2 * 0x70 + 0x10) == 0);
	/* consumed is not executed, and an answer with an error bit is not a success */
	fw_take(&s, 1, 0);
	CHECK(pvr_kccb_consumed(&io, &s, 1) && !pvr_kccb_consumed(&io, &s, 2));
	fw_take(&s, 1, 0x1u | PVR71_RTN_POLL_FAILURE);
	CHECK(pvr_kccb_consumed(&io, &s, 2) && pvr_kccb_result(&io, &s, 2) == -1);
	mem[(s.kccb_rtn + 8) / 4] = PVR71_RTN_BUSY;
	CHECK(pvr_kccb_result(&io, &s, 2) == -1);
	mem[(s.kccb_rtn + 8) / 4] = 0x8u;
	CHECK(pvr_kccb_result(&io, &s, 2) == -1 && pvr_kccb_result(&io, &s, 1024) == -1);

	/* full: 1023 commands fit, the 1024th does not, and one read makes room; the indexes wrap */
	fresh();
	CHECK(pvr_share_build(&io, &frankel, &s) == PVR_SHARE_OK);
	for (unsigned i = 0; i < 1023; i++) {
		CHECK(pvr_kccb_post(&io, &s, PVR71_CMD_HEALTH, NULL, 0, 0, flush) == (int)i);
	}
	CHECK(pvr_kccb_post(&io, &s, PVR71_CMD_HEALTH, NULL, 0, 0, flush) == PVR_KCCB_FULL && m(s.kccb_ctl + PVR71_CCB_WRITE) == 1023);
	CHECK(!pvr_kccb_consumed(&io, &s, 0) && !pvr_kccb_consumed(&io, &s, 1022) && pvr_kccb_consumed(&io, &s, 1023));
	fw_take(&s, 1, 0);
	CHECK(pvr_kccb_consumed(&io, &s, 0) && !pvr_kccb_consumed(&io, &s, 1));
	CHECK(pvr_kccb_post(&io, &s, PVR71_CMD_HEALTH, NULL, 0, 0, flush) == 1023 && m(s.kccb_ctl + PVR71_CCB_WRITE) == 0);
	CHECK(pvr_kccb_post(&io, &s, PVR71_CMD_HEALTH, NULL, 0, 0, flush) == PVR_KCCB_FULL);
	fw_take(&s, 2, 0);
	CHECK(pvr_kccb_post(&io, &s, PVR71_CMD_HEALTH, NULL, 0, 0, flush) == 0 && m(s.kccb_ctl + PVR71_CCB_WRITE) == 1);
	CHECK(pvr_kccb_consumed(&io, &s, 2) && !pvr_kccb_consumed(&io, &s, 3) && !pvr_kccb_consumed(&io, &s, 1023) && !pvr_kccb_consumed(&io, &s, 0));
	fw_take(&s, 2000, 0);
	CHECK(pvr_kccb_consumed(&io, &s, 0) && pvr_kccb_consumed(&io, &s, 1023) && pvr_kccb_consumed(&io, &s, 500));
	CHECK(!pvr_kccb_consumed(&io, &s, 1024));
	CHECK(outside == 0 && private_touch == 0);

	/* memory that is not a ring: nothing is written through its indexes */
	fresh();
	CHECK(pvr_share_build(&io, &frankel, &s) == PVR_SHARE_OK);
	total_writes = 0;
	mem[(s.kccb_ctl + PVR71_CCB_WRITE) / 4] = 1024u;
	CHECK(pvr_kccb_post(&io, &s, PVR71_CMD_HEALTH, NULL, 0, 1, flush) == PVR_KCCB_BAD && total_writes == 0 && !pvr_kccb_consumed(&io, &s, 0));
	mem[(s.kccb_ctl + PVR71_CCB_WRITE) / 4] = 0;
	mem[(s.kccb_ctl + PVR71_CCB_READ) / 4] = 0x80000000u;
	CHECK(pvr_kccb_post(&io, &s, PVR71_CMD_HEALTH, NULL, 0, 1, flush) == PVR_KCCB_BAD && total_writes == 0);
	mem[(s.kccb_ctl + PVR71_CCB_READ) / 4] = 0;
	mem[(s.kccb_ctl + PVR71_CCB_MASK) / 4] = 2047u;
	CHECK(pvr_kccb_post(&io, &s, PVR71_CMD_HEALTH, NULL, 0, 1, flush) == PVR_KCCB_BAD && total_writes == 0);

	/* the firmware's ring: what it left for the kernel */
	fresh();
	CHECK(pvr_share_build(&io, &frankel, &s) == PVR_SHARE_OK);
	CHECK(pvr_fwccb_pending(&io, &s) == 0);
	mem[(s.fwccb + 30 * 0x70) / 4] = 0x2abc006au;
	mem[(s.fwccb_ctl + PVR71_CCB_READ) / 4] = 30;
	mem[(s.fwccb_ctl + PVR71_CCB_WRITE) / 4] = 1;   /* 30, 31, 0 */
	CHECK(pvr_fwccb_pending(&io, &s) == 3 && pvr_fwccb_first(&io, &s) == 0x2abc006au);
	mem[(s.fwccb_ctl + PVR71_CCB_WRITE) / 4] = 32;
	CHECK(pvr_fwccb_pending(&io, &s) == -1 && pvr_fwccb_first(&io, &s) == 0);
	CHECK(outside == 0 && private_touch == 0);

	printf("pvr_fwshare_test: %d checks, %d failed\n", checks, failed);
	free(mem);
	free(written);
	return failed != 0;
}
