/*
 * An Imagination PowerVR core of the "Volcanic" register layout (the DXT in the Tensor G5) as far as knowing which
 * core it is and whether its clock runs: plain C with no kernel headers, so that tools/lga_gpu_test.c runs it against
 * a model on a computer (tools/lga-gpu-test.sh). It reads registers through the accessor it is given and writes
 * none. The core has to have power and a clock before any of this is called; that is the SoC's part
 * (drivers/soc/lga/gpu/hakios.lga_gpu_seq.h for the Pixel 10).
 *
 *   pvr_core_id()      the core's identity, read twice and the same both times
 *   pvr_bvnc()         that identity as the four numbers Imagination names a core by (branch.version.config.core)
 *   pvr_core_known()   the core this kernel knows, or NULL
 *   pvr_clock_ticks()  how far the core's own timer moved over a wait: 0 is a core with no clock
 *   pvr_survey[]       the status registers worth saying in a log when the core is first met
 *
 * A 64-bit register is two words and is read high word first, as the vendor's driver reads it.
 *
 * Sources: the registers' offsets and the identity's layout are facts from Imagination's kernel driver (dual MIT /
 * GPL-2.0, pvrsrvkm: rgx_cr_defs_km.h, rgx_bvnc_table_km.h); the choice of registers, the order and the timer check
 * are as the Pixel 10 Pro port ran them on a phone and got the answers written here (TheAndersMadsen's
 * ios-on-pixel-10, Scion-Project/scion-blazer research/ios26-gpu-r1/src/blazer_gpu.c, MIT, used with his
 * permission; NOTICE). Rewritten for Scion. Not yet run on a Pixel 10 by this code.
 */
#ifndef _HAKIOS_PVR_CORE_H_
#define _HAKIOS_PVR_CORE_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PVR_CR_CORE_ID          0x0020u         /* 64 bits: branch 63:48, version 47:32, config 31:16, core 15:0 */
#define PVR_CR_TIMER            0x0160u         /* 64 bits: the count in bits 47:0 */
#define PVR_TIMER_VALUE         0x0000ffffffffffffULL
#define PVR_TIMER_TRIES         3
#define PVR_SURVEY_BYTES        0x10000u        /* every register named here is under it */

struct pvr_io {
	uint32_t (*rd32)(void *ctx, uint32_t off);
	void (*wait_us)(void *ctx, uint32_t us);
	void *ctx;
};

struct pvr_bvnc {
	uint16_t branch, version, config, core;
};

struct pvr_core {
	struct pvr_bvnc bvnc;
	const char *name;
};

/* the cores this kernel knows */
static const struct pvr_core pvr_cores[] = {
	{ { 71, 2, 2448, 1212 }, "PowerVR DXT-48-1536 (Tensor G5)" },    /* identity 0x00470002099004bc, read on a Pixel 10 Pro */
};

struct pvr_reg {
	uint16_t off;
	bool wide;                              /* 64 bits */
	const char *name;
};

/* what the vendor's driver says of a core in its own debug dump: clocks, events, the MMU's and the cache's faults */
static const struct pvr_reg pvr_survey[] = {
	{ 0x0020, true, "CORE_ID" },
	{ 0x0000, true, "CLK_CTRL0" },
	{ 0x0008, true, "CLK_STATUS0" },
	{ 0x0080, true, "CLK_CTRL1" },
	{ 0x0088, true, "CLK_STATUS1" },
	{ 0x0090, false, "CLK_CTRL2" },
	{ 0x0130, false, "EVENT_STATUS" },
	{ 0xe130, true, "MMU_FAULT_STATUS_PM" },
	{ 0xe150, true, "MMU_FAULT_STATUS1" },
	{ 0xe158, true, "MMU_FAULT_STATUS2" },
	{ 0xe160, true, "MMU_FAULT_STATUS_META" },
	{ 0xe170, true, "MMU_STATUS" },
	{ 0xe210, true, "SLC_STATUS1" },
	{ 0xe218, true, "SLC_STATUS2" },
	{ 0xe238, true, "SLC_STATUS3" },
	{ 0xe260, true, "SLC_STATUS_DEBUG" },
	{ 0xe230, false, "SLC_IDLE" },
	{ 0xe240, false, "SLC_FAULT_STOP_STATUS" },
};
#define PVR_SURVEY_REGS (sizeof(pvr_survey) / sizeof(pvr_survey[0]))

static inline uint64_t
pvr_rd64(const struct pvr_io *io, uint32_t off)
{
	uint64_t high = io->rd32(io->ctx, off + 4);
	return high << 32 | io->rd32(io->ctx, off);
}

static inline struct pvr_bvnc
pvr_bvnc(uint64_t id)
{
	return (struct pvr_bvnc){ (uint16_t)(id >> 48), (uint16_t)(id >> 32), (uint16_t)(id >> 16), (uint16_t)id };
}

static inline const struct pvr_core *
pvr_core_known(uint64_t id)
{
	struct pvr_bvnc b = pvr_bvnc(id);
	for (size_t i = 0; i < sizeof(pvr_cores) / sizeof(pvr_cores[0]); i++) {
		const struct pvr_bvnc *k = &pvr_cores[i].bvnc;
		if (k->branch == b.branch && k->version == b.version && k->config == b.config && k->core == b.core) {
			return &pvr_cores[i];
		}
	}
	return NULL;
}

/* NULL with the identity in *id; else why not. All zeros or all ones is a bus with nothing on it, not a core. */
static inline const char *
pvr_core_id(const struct pvr_io *io, uint64_t *id)
{
	uint64_t first = pvr_rd64(io, PVR_CR_CORE_ID), second = pvr_rd64(io, PVR_CR_CORE_ID);
	if (first != second) {
		return "the GPU core's identity did not read the same twice";
	}
	if (first == 0 || first == ~0ULL) {
		return "nothing answers where the GPU core is";
	}
	*id = first;
	return NULL;
}

/* the timer's count: the low word is only taken between two equal reads of the high word */
static inline const char *
pvr_timer(const struct pvr_io *io, uint64_t *count)
{
	for (unsigned n = 0; n < PVR_TIMER_TRIES; n++) {
		uint32_t high = io->rd32(io->ctx, PVR_CR_TIMER + 4), low = io->rd32(io->ctx, PVR_CR_TIMER);
		if (io->rd32(io->ctx, PVR_CR_TIMER + 4) == high) {
			*count = ((uint64_t)high << 32 | low) & PVR_TIMER_VALUE;
			return NULL;
		}
	}
	return "the GPU core's timer would not hold still to be read";
}

/* NULL with how far the timer moved over gap_us in *ticks (0: the core has no clock); else why it could not be read */
static inline const char *
pvr_clock_ticks(const struct pvr_io *io, uint32_t gap_us, uint64_t *ticks)
{
	uint64_t t0 = 0, t1 = 0;
	const char *why = pvr_timer(io, &t0);
	if (why != NULL) {
		return why;
	}
	io->wait_us(io->ctx, gap_us);
	why = pvr_timer(io, &t1);
	if (why != NULL) {
		return why;
	}
	*ticks = (t1 - t0) & PVR_TIMER_VALUE;
	return NULL;
}

#endif /* _HAKIOS_PVR_CORE_H_ */
