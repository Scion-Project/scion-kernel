/* SPDX-License-Identifier: MIT-0 */
/*
 * The smallest job that makes a PowerVR 71.x core's shader processor do something a program can see: one instance of
 * a two-instruction shader that stores 4 or 8 bytes at an address. Everything a compute job needs is laid out here
 * from the pieces in drivers/gpu/pvr/program: the shaders, the PDS programs, the list, and the memory the hardware
 * wants beside them. Plain C with no kernel headers (tools/pvr_program_test.c).
 *
 *   shaders' heap   +0      a shader that only ends, for the task that would set a workgroup up
 *                   +0x40   the store
 *   PDS heap        +0      data and code of the program before the store: the address and the value into its inputs
 *                   +0x100  data and code of the fence's
 *   general heap    +0      the list: a dispatch of one instance, a fence, the last fence
 *                   +0x400  room for an interrupted job; +0x800 for a stack; +0x1000 two tables of zeros
 *
 * The three pieces are written through the reserved range before the job is sent, and are the job's until it is done.
 */
#ifndef _HAKIOS_PVR_STORE_JOB_H_
#define _HAKIOS_PVR_STORE_JOB_H_

#include <stdint.h>
#include "hakios.pvr_cdm.h"
#include "hakios.pvr_fwif_71_compute.h"
#include "hakios.pvr_fwshare.h"
#include "hakios.pvr_heap.h"
#include "hakios.pvr_pds.h"
#include "hakios.pvr_usc.h"

#define PVR_STORE_USC_STORE     0x40u
#define PVR_STORE_PDS_CODE      0x80u
#define PVR_STORE_PDS_FENCE     0x100u          /* its data; its code PVR_STORE_PDS_CODE behind it */
#define PVR_STORE_USC_BYTES     0x80u
#define PVR_STORE_PDS_BYTES     0x200u
#define PVR_STORE_STATE         0x400u
#define PVR_STORE_STACK         0x800u
#define PVR_STORE_BORDERS       0x1000u
#define PVR_STORE_YUV           0x1400u
#define PVR_STORE_LIST_BYTES    0x2000u         /* of the general heap, with everything beside the list */

/* a piece of memory both sides see: at `off` in the reserved range, at `va` for the GPU */
struct pvr_store_seen {
	uint32_t off;
	uint64_t va;
};

static inline void
pvr_store_write(const struct pvr_share_io *io, uint32_t off, const uint32_t *words, uint32_t n)
{
	for (uint32_t i = 0; i < n; i++) {
		io->wr32(io->ctx, off + i * 4, words[i]);
	}
}

/* the program before the store: the constants, then what it does with them */
static inline void
pvr_store_pds(uint32_t data[12], uint32_t code[6], uint32_t usc, uint64_t target, uint64_t value)
{
	const uint64_t nothing = pvr_pds_shader(usc, 0), store = pvr_pds_shader(usc + PVR_STORE_USC_STORE, 0);
	const uint32_t words[12] = {
		[0] = (uint32_t)nothing, [1] = (uint32_t)(nothing >> 32),
		[2] = pvr_pds_inputs(0, 0), [3] = pvr_pds_inputs(2, 1),
		[4] = (uint32_t)target, [5] = (uint32_t)(target >> 32),
		[6] = (uint32_t)value, [7] = (uint32_t)(value >> 32),
		[8] = (uint32_t)store, [9] = (uint32_t)(store >> 32),
		[10] = 0,       /* nothing special about a shader that is started */
	};

	for (uint32_t i = 0; i < 12; i++) {
		data[i] = words[i];
	}
	code[0] = PVR_PDS_UNLESS_SETUP(2);
	code[1] = pvr_pds_out(PVR_PDS_SHADER, 0, 10, PVR_PDS_LAST);
	code[2] = pvr_pds_out(PVR_PDS_INPUTS, 4, 2, 0);
	code[3] = pvr_pds_out(PVR_PDS_INPUTS, 6, 3, 0);
	code[4] = pvr_pds_out(PVR_PDS_SHADER, 8, 10, PVR_PDS_TASK);
	code[5] = PVR_PDS_STOP;
}

/*
 * `bytes` (4 or 8) of `value` at `target` in the job's address space. usc, pds, list: memory of the sizes above, each
 * in its heap. The job's payload in `body`. 0, or -1 with nothing written: a piece in the wrong place
 */
static inline int
pvr_store_job(const struct pvr_share_io *io, const struct pvr_store_seen *usc, const struct pvr_store_seen *pds, const struct pvr_store_seen *list,
    uint64_t target, uint64_t value, uint32_t bytes, uint32_t body[PVR71_CJ_WORDS])
{
	const uint32_t code_at = (uint32_t)(usc->va - PVR_HEAP_USC_BASE), pds_at = (uint32_t)(pds->va - PVR_HEAP_PDS_BASE);
	const struct pvr_dispatch one = { .data = pds_at, .code = pds_at + PVR_STORE_PDS_CODE, .data_words = 12, .inputs = 4,
		.groups = { 1, 1, 1 }, .local = { 1, 1, 1 } };
	const struct pvr_compute_job job = { .list = list->va, .stack = list->va + PVR_STORE_STACK, .state = list->va + PVR_STORE_STATE,
		.borders = list->va + PVR_STORE_BORDERS, .yuv = list->va + PVR_STORE_YUV };
	const uint32_t fence_data[4] = { 1 }, end = pvr_usc_end(0);
	const uint32_t fence_code[4] = { PVR_PDS_UNLESS_SETUP(2), PVR_PDS_STOP, pvr_pds_out(PVR_PDS_FENCE, 0, 2, PVR_PDS_LAST), PVR_PDS_STOP };
	uint32_t data[12], code[6], store[PVR_USC_STORE_WORDS + 1], blocks[3][PVR_CDM_WORDS];

	if (usc->va < PVR_HEAP_USC_BASE || usc->va - PVR_HEAP_USC_BASE > PVR_HEAP_USC_SIZE - PVR_STORE_USC_BYTES || (usc->va & 15) != 0 ||
	    pds->va < PVR_HEAP_PDS_BASE || pds->va - PVR_HEAP_PDS_BASE > PVR_HEAP_PDS_SIZE - PVR_STORE_PDS_BYTES ||
	    (bytes != 4 && bytes != 8) || (target & (bytes - 1)) != 0 ||
	    pvr_compute_body(body, &job) != 0 || pvr_cdm_dispatch(blocks[0], &one) != PVR_CDM_WORDS) {
		return -1;
	}
	pvr_usc_store(store, 0, 2, bytes);
	store[PVR_USC_STORE_WORDS] = pvr_usc_end(PVR_USC_COUNTER_0);
	pvr_store_write(io, usc->off, &end, 1);
	pvr_store_write(io, usc->off + PVR_STORE_USC_STORE, store, PVR_USC_STORE_WORDS + 1);

	pvr_store_pds(data, code, code_at, target, value);
	pvr_store_write(io, pds->off, data, 12);
	pvr_store_write(io, pds->off + PVR_STORE_PDS_CODE, code, 6);
	pvr_store_write(io, pds->off + PVR_STORE_PDS_FENCE, fence_data, 4);
	pvr_store_write(io, pds->off + PVR_STORE_PDS_FENCE + PVR_STORE_PDS_CODE, fence_code, 4);

	pvr_cdm_fence(blocks[1], pds_at + PVR_STORE_PDS_FENCE, pds_at + PVR_STORE_PDS_FENCE + PVR_STORE_PDS_CODE, 0);
	pvr_cdm_fence(blocks[2], pds_at + PVR_STORE_PDS_FENCE, pds_at + PVR_STORE_PDS_FENCE + PVR_STORE_PDS_CODE, 1);
	for (uint32_t i = 0; i < 3; i++) {
		pvr_store_write(io, list->off + i * PVR_CDM_WORDS * 4, blocks[i], PVR_CDM_WORDS);
	}
	return 0;
}

#endif /* _HAKIOS_PVR_STORE_JOB_H_ */
