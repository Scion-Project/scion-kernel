/* SPDX-License-Identifier: MIT-0 */
/*
 * The memory a PowerVR core's firmware and the kernel share, laid out before the firmware is started: the connection
 * word, this OS's and the system's start data at their fixed places, and every block they point to (the two command
 * rings and the return words, the firmware's own data, the fault page, the run-time configuration, the alignment
 * list) given out from the bottom of the main heap, 4 KiB apart. Plain C with no kernel headers: the memory is reached
 * through two functions the caller gives, by offset from the start of the GPU's reserved range
 * (tools/pvr_fwshare_test.c runs it on a computer, tools/pvr-fwshare-test.sh).
 *
 * The order is the stock driver's; what is left zero against it is left zero on purpose (trace, signature buffers,
 * register configuration, the operating-point table): each is a later step. Nothing here starts anything: the last
 * word written is "this OS is ready", which the firmware reads once it runs.
 *
 * Source: the Pixel 10 Pro port's gta_shared_init (Anders Madsen, blazer_gpu_tipc.c, MIT; see NOTICE), whose layout
 * that phone's firmware started from and answered a health check with. Not yet run by this kernel on a phone.
 */
#ifndef _HAKIOS_PVR_FWSHARE_H_
#define _HAKIOS_PVR_FWSHARE_H_

#include <stdint.h>
#include "hakios.pvr_fwif_71.h"

struct pvr_share_io {
	void (*wr32)(void *ctx, uint32_t off, uint32_t value);   /* off: from the start of the reserved range */
	uint32_t (*rd32)(void *ctx, uint32_t off);
	void *ctx;
};

/* the board's part: what differs between two phones with this core */
struct pvr_share_cfg {
	uint64_t reserved_pa;           /* where the reserved range is in the SoC's memory */
	uint32_t core_hz, soc_hz;       /* the GPU's clock, and the timer's */
	uint32_t apm_ms;                /* how long idle before the firmware asks to be powered off */
	uint32_t pow_units, rac_units;  /* masks of the shader-processing and ray-tracing units there are */
	uint32_t coremem_off;           /* the firmware's "core memory" data section in the range, or 0: not told */
};

/* where the blocks went (offsets from the start of the range), for whoever talks to the firmware next */
struct pvr_share {
	uint32_t conn, osinit, sysinit;
	uint32_t kccb_ctl, kccb, kccb_rtn, fwccb_ctl, fwccb;
	uint32_t osdata, sysdata, hwrinfo, tracebuf, fault, runtime_cfg;
	uint32_t end;                   /* the first offset not given out */
};

enum {
	PVR_SHARE_OK = 0,
	PVR_SHARE_BAD_CFG = -1,         /* a clock of 0, no power unit, a section outside the private part */
	PVR_SHARE_FULL = -2,            /* the blocks do not fit under the fixed ones: nothing was marked ready */
};

static inline void
pvr_share_zero(const struct pvr_share_io *io, uint32_t off, uint32_t len)
{
	for (uint32_t i = 0; i < len; i += 4) {
		io->wr32(io->ctx, off + i, 0);
	}
}

static inline void
pvr_share_w64(const struct pvr_share_io *io, uint32_t off, uint64_t value)
{
	io->wr32(io->ctx, off, (uint32_t)value);
	io->wr32(io->ctx, off + 4, (uint32_t)(value >> 32));
}

/* a zeroed block from the main heap, or 0: it would reach the fixed blocks */
static inline uint32_t
pvr_share_alloc(const struct pvr_share_io *io, uint32_t *next, uint32_t len)
{
	uint32_t off = *next;
	uint32_t whole = (len + 0xfffu) & ~0xfffu;

	if (whole == 0 || off > PVR71_CONFIG_HEAP || whole > PVR71_CONFIG_HEAP - off) {
		return 0;
	}
	*next = off + whole;
	pvr_share_zero(io, off, (len + 3u) & ~3u);
	return off;
}

/* ... and its firmware address written at `at` */
static inline uint32_t
pvr_share_block(const struct pvr_share_io *io, uint32_t *next, uint32_t at, uint32_t len)
{
	uint32_t off = pvr_share_alloc(io, next, len);

	if (off != 0) {
		io->wr32(io->ctx, at, PVR71_VA_UNCACHED | off);
	}
	return off;
}

static inline int
pvr_share_build(const struct pvr_share_io *io, const struct pvr_share_cfg *cfg, struct pvr_share *s)
{
	static const uint32_t km[PVR71_ALIGN_KM_N] = PVR71_ALIGN_KM;
	uint32_t next = PVR71_MAIN_HEAP, align;
	const uint32_t os = PVR71_CONFIG_HEAP + PVR71_CONFIG_STEP, si = PVR71_CONFIG_HEAP + 2 * PVR71_CONFIG_STEP;

	if (cfg->core_hz == 0 || cfg->soc_hz == 0 || cfg->apm_ms == 0 || cfg->pow_units == 0 ||
	    cfg->coremem_off >= PVR71_MAIN_HEAP || (cfg->coremem_off & 0xfffu) != 0) {
		return PVR_SHARE_BAD_CFG;
	}
	s->conn = PVR71_CONFIG_HEAP;
	s->osinit = os;
	s->sysinit = si;
	pvr_share_zero(io, s->conn, PVR71_SZ_CONNECTION);
	pvr_share_zero(io, os, PVR71_SZ_OSINIT);
	pvr_share_zero(io, si, PVR71_SZ_SYSINIT);

	/* this OS's blocks, in the stock driver's order */
	s->hwrinfo = pvr_share_block(io, &next, os + PVR71_OI_HWRINFO, PVR71_SZ_HWRINFO);
	s->kccb_ctl = pvr_share_block(io, &next, os + PVR71_OI_KCCB_CTL, PVR71_SZ_CCB_CTL);
	s->kccb = pvr_share_block(io, &next, os + PVR71_OI_KCCB, (1u << PVR71_KCCB_LOG2) * PVR71_SZ_KCCB_CMD);
	s->kccb_rtn = pvr_share_block(io, &next, os + PVR71_OI_KCCB_RTN, (1u << PVR71_KCCB_LOG2) * 4u);
	s->fwccb_ctl = pvr_share_block(io, &next, os + PVR71_OI_FWCCB_CTL, PVR71_SZ_CCB_CTL);
	s->fwccb = pvr_share_block(io, &next, os + PVR71_OI_FWCCB, (1u << PVR71_FWCCB_LOG2) * PVR71_SZ_FWCCB_CMD);
	s->osdata = pvr_share_block(io, &next, os + PVR71_OI_OSDATA, PVR71_SZ_OSDATA);
	if (!s->hwrinfo || !s->kccb_ctl || !s->kccb || !s->kccb_rtn || !s->fwccb_ctl || !s->fwccb || !s->osdata ||
	    !pvr_share_block(io, &next, os + PVR71_OI_GPU_UTIL, PVR71_SZ_GPU_UTIL) ||
	    !pvr_share_block(io, &next, os + PVR71_OI_HWPERF_CFG, PVR71_SZ_HWPERF_CFG) ||
	    !pvr_share_block(io, &next, os + PVR71_OI_HWPERF_DATA, PVR71_SZ_HWPERF_DATA) ||
	    !pvr_share_block(io, &next, os + PVR71_OI_HWPERF_CTL, PVR71_SZ_HWPERF_CTL)) {
		return PVR_SHARE_FULL;
	}
	io->wr32(io->ctx, s->kccb_ctl + PVR71_CCB_MASK, (1u << PVR71_KCCB_LOG2) - 1);
	io->wr32(io->ctx, s->fwccb_ctl + PVR71_CCB_MASK, (1u << PVR71_FWCCB_LOG2) - 1);
	io->wr32(io->ctx, os + PVR71_OI_HWR_DUMP_LIMIT, 1);
	io->wr32(io->ctx, s->osdata + PVR71_OD_CONFIG, PVR71_OD_TWO_CATALOGUES);        /* hakios.pvr_vm.h has them */

	/* the system's */
	s->fault = pvr_share_alloc(io, &next, PVR71_SZ_FAULT_PAGE);
	if (!s->fault) {
		return PVR_SHARE_FULL;
	}
	for (uint32_t i = 0; i < PVR71_SZ_FAULT_PAGE; i += 4) {
		io->wr32(io->ctx, s->fault + i, 0xdeadbeefu);   /* what a faulting read sees: plainly not data */
	}
	pvr_share_w64(io, si + PVR71_SI_FAULT_PA, cfg->reserved_pa + s->fault);
	pvr_share_w64(io, si + PVR71_SI_PDS_BASE, PVR71_PDS_BASE);
	pvr_share_w64(io, si + PVR71_SI_USC_BASE, PVR71_USC_BASE);
	pvr_share_w64(io, si + PVR71_SI_FBCDC_BASE, PVR71_FBCDC_BASE);
	pvr_share_w64(io, si + PVR71_SI_FBCDC_LARGE, PVR71_FBCDC_LARGE_BASE);
	pvr_share_w64(io, si + PVR71_SI_TEXTURE_BASE, PVR71_TEXTURE_BASE);
	pvr_share_w64(io, si + PVR71_SI_PDS_INDIRECT, PVR71_PDS_INDIRECT_BASE);
	s->tracebuf = pvr_share_block(io, &next, si + PVR71_SI_TRACEBUF, PVR71_SZ_TRACEBUF);
	s->sysdata = pvr_share_block(io, &next, si + PVR71_SI_SYSDATA, PVR71_SZ_SYSDATA);
	align = pvr_share_block(io, &next, si + PVR71_SI_ALIGN_CHECKS, (PVR71_ALIGN_KM_N + 1u + PVR71_ALIGN_UM_MAX + 1u) * 4u);
	s->runtime_cfg = pvr_share_block(io, &next, si + PVR71_SI_RUNTIME_CFG, PVR71_SZ_RUNTIME_CFG);
	if (!s->tracebuf || !s->sysdata || !align || !s->runtime_cfg) {
		return PVR_SHARE_FULL;
	}
	io->wr32(io->ctx, s->sysdata + PVR71_SD_CONFIG, PVR71_SD_SETTINGS);
	io->wr32(io->ctx, align, PVR71_ALIGN_KM_N);
	for (uint32_t i = 0; i < PVR71_ALIGN_KM_N; i++) {
		io->wr32(io->ctx, align + 4 + i * 4, km[i]);
	}
	io->wr32(io->ctx, s->runtime_cfg + PVR71_RC_APM_MS, cfg->apm_ms);
	io->wr32(io->ctx, s->runtime_cfg + PVR71_RC_APM_PERSISTENT, 1);
	io->wr32(io->ctx, s->runtime_cfg + PVR71_RC_CORE_HZ, cfg->core_hz);
	io->wr32(io->ctx, s->runtime_cfg + PVR71_RC_SOC_HZ, cfg->soc_hz);
	io->wr32(io->ctx, s->runtime_cfg + PVR71_RC_HCS_MS, PVR71_HCS_MS);
	io->wr32(io->ctx, s->runtime_cfg + PVR71_RC_WDG_US, PVR71_WDG_US);
	io->wr32(io->ctx, s->runtime_cfg + PVR71_RC_POW_UNITS, cfg->pow_units);
	io->wr32(io->ctx, s->runtime_cfg + PVR71_RC_RAC_UNITS, cfg->rac_units);
	io->wr32(io->ctx, si + PVR71_SI_CORE_HZ, cfg->core_hz);
	io->wr32(io->ctx, si + PVR71_SI_SOC_HZ, cfg->soc_hz);
	io->wr32(io->ctx, si + PVR71_SI_APM_MS, cfg->apm_ms);
	io->wr32(io->ctx, si + PVR71_SI_MARKER, 1);
	if (cfg->coremem_off != 0) {
		/* as the GPU addresses it: without it the firmware's first copy reads address 0 and faults */
		pvr_share_w64(io, si + PVR71_SI_COREMEM_DATA, PVR71_RAW_HEAP_VA + cfg->coremem_off);
	}
	s->end = next;
	/* last: everything above is in place when the firmware reads this */
	io->wr32(io->ctx, s->conn + PVR71_CC_OS, PVR71_OS_READY);
	return PVR_SHARE_OK;
}

/* does the firmware say it runs, and has it taken this OS: the two things to wait for after it was started */
static inline int
pvr_share_started(const struct pvr_share_io *io, const struct pvr_share *s)
{
	return io->rd32(io->ctx, s->sysinit + PVR71_SI_STARTED) != 0;
}

static inline int
pvr_share_active(const struct pvr_share_io *io, const struct pvr_share *s)
{
	return io->rd32(io->ctx, s->conn + PVR71_CC_FW) == PVR71_FW_ACTIVE;
}

#endif /* _HAKIOS_PVR_FWSHARE_H_ */
