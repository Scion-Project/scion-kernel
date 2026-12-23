/* SPDX-License-Identifier: MIT-0 */
/*
 * Commands to a PowerVR core's firmware: the kernel's ring (the "KCCB"), its return words, and the firmware's ring
 * back (the "FWCCB"). Plain C with no kernel headers, over the same two functions as hakios.pvr_fwshare.h
 * (tools/pvr_fwshare_test.c runs it against a model of the firmware's side).
 *
 * The kernel writes, the firmware reads; one slot is always left empty, so a full ring is told from an empty one.
 * Three different things are called an answer, and they are kept apart here:
 *   consumed   the firmware's read index has passed the command: it took it
 *   executed   the command's return word has its "executed" bit: it ran it (only for a command posted to be waited for)
 *   neither says that any work the command started on the GPU is done.
 * A return word with any other bit beside "executed" is an error, not a success with a note.
 *
 * The caller holds one lock around post, orders its writes (pvr_kccb_post writes the command, then the index: a
 * barrier belongs after each, which is the caller's `flush`), and rings the firmware afterwards (PVR_MTS_KERNEL
 * into the core's PVR_MTS_SCHEDULE): a ring without a command is harmless, a command without a ring waits for the next.
 *
 * Source: the stock driver's rules as the Pixel 10 Pro port wrote them down and ran them (Anders Madsen,
 * blazer_gpu_tipc.c and FIRMWARE.md, MIT; see NOTICE). Not yet run by this kernel on a phone.
 */
#ifndef _HAKIOS_PVR_KCCB_H_
#define _HAKIOS_PVR_KCCB_H_

#include <stdint.h>
#include "hakios.pvr_fwshare.h"

/* the register that rings the firmware, and what is written for "a command from the kernel" */
#define PVR_MTS_SCHEDULE        0xb00u
#define PVR_MTS_KERNEL          0u
#define PVR_KCCB_DATA_MAX       (PVR71_SZ_KCCB_CMD - PVR71_CMD_DATA)   /* a command's payload, in bytes */

enum {
	PVR_KCCB_FULL = -1,             /* no free slot: the firmware has not read on */
	PVR_KCCB_BAD = -2,              /* a payload too long or not in words, or indexes that are not this ring's */
};

/* the two indexes, checked: -1 if either is outside the ring (memory that is not, or no longer, a ring) */
static inline int
pvr_ccb_indexes(const struct pvr_share_io *io, uint32_t ctl, uint32_t log2, uint32_t *wr, uint32_t *rd)
{
	const uint32_t mask = (1u << log2) - 1;

	*wr = io->rd32(io->ctx, ctl + PVR71_CCB_WRITE);
	*rd = io->rd32(io->ctx, ctl + PVR71_CCB_READ);
	return (*wr > mask || *rd > mask || io->rd32(io->ctx, ctl + PVR71_CCB_MASK) != mask) ? -1 : 0;
}

/*
 * One command into the ring. `data`/`words`: its payload in 32-bit words (may be none). `wait`: its return word is
 * cleared first, so that pvr_kccb_result() can tell this command's answer from an older one's.
 * Returns the slot (0..1023), or a negative.
 */
static inline int
pvr_kccb_post(const struct pvr_share_io *io, const struct pvr_share *s, uint32_t type, const uint32_t *data, uint32_t words,
    int wait, void (*flush)(void *ctx))
{
	const uint32_t mask = (1u << PVR71_KCCB_LOG2) - 1;
	uint32_t wr, rd, cmd;

	if (words * 4u > PVR_KCCB_DATA_MAX || pvr_ccb_indexes(io, s->kccb_ctl, PVR71_KCCB_LOG2, &wr, &rd) != 0) {
		return PVR_KCCB_BAD;
	}
	if (((wr + 1) & mask) == rd) {
		return PVR_KCCB_FULL;
	}
	cmd = s->kccb + wr * PVR71_SZ_KCCB_CMD;
	if (wait) {
		io->wr32(io->ctx, s->kccb_rtn + wr * 4u, 0);
	}
	pvr_share_zero(io, cmd, PVR71_SZ_KCCB_CMD);
	for (uint32_t i = 0; i < words; i++) {
		io->wr32(io->ctx, cmd + PVR71_CMD_DATA + i * 4u, data[i]);
	}
	io->wr32(io->ctx, cmd + PVR71_CMD_TYPE, type);
	flush(io->ctx);                                 /* the whole command, before the index that shows it */
	io->wr32(io->ctx, s->kccb_ctl + PVR71_CCB_WRITE, (wr + 1) & mask);
	flush(io->ctx);
	return (int)wr;
}

/* has the firmware taken the command in `slot`: its read index is no longer on it or before it */
static inline int
pvr_kccb_consumed(const struct pvr_share_io *io, const struct pvr_share *s, uint32_t slot)
{
	const uint32_t mask = (1u << PVR71_KCCB_LOG2) - 1;
	uint32_t wr, rd;

	if (slot > mask || pvr_ccb_indexes(io, s->kccb_ctl, PVR71_KCCB_LOG2, &wr, &rd) != 0) {
		return 0;
	}
	/* unread commands are rd..wr-1 (around the ring): consumed is "slot is not among them" */
	return ((slot - rd) & mask) >= ((wr - rd) & mask);
}

/* a waited command's return word as it is; 0: not yet */
static inline uint32_t
pvr_kccb_word(const struct pvr_share_io *io, const struct pvr_share *s, uint32_t slot)
{
	return io->rd32(io->ctx, s->kccb_rtn + slot * 4u);
}

/* its answer: 0 not yet, 1 executed and nothing else, -1 executed with an error bit or an unknown one */
static inline int
pvr_kccb_result(const struct pvr_share_io *io, const struct pvr_share *s, uint32_t slot)
{
	uint32_t rtn;

	if (slot >= (1u << PVR71_KCCB_LOG2)) {
		return -1;
	}
	rtn = pvr_kccb_word(io, s, slot);
	if (rtn == 0) {
		return 0;
	}
	return rtn == PVR71_RTN_EXECUTED ? 1 : -1;
}

/* how many messages the firmware has for the kernel that nobody read (-1: not a ring). At a clean start: none */
static inline int
pvr_fwccb_pending(const struct pvr_share_io *io, const struct pvr_share *s)
{
	uint32_t wr, rd;

	if (pvr_ccb_indexes(io, s->fwccb_ctl, PVR71_FWCCB_LOG2, &wr, &rd) != 0) {
		return -1;
	}
	return (int)((wr - rd) & ((1u << PVR71_FWCCB_LOG2) - 1));
}

/* the type of the oldest of them, for the log (0: none) */
static inline uint32_t
pvr_fwccb_first(const struct pvr_share_io *io, const struct pvr_share *s)
{
	uint32_t wr, rd;

	if (pvr_ccb_indexes(io, s->fwccb_ctl, PVR71_FWCCB_LOG2, &wr, &rd) != 0 || wr == rd) {
		return 0;
	}
	return io->rd32(io->ctx, s->fwccb + rd * PVR71_SZ_FWCCB_CMD + PVR71_CMD_TYPE);
}

#endif /* _HAKIOS_PVR_KCCB_H_ */
