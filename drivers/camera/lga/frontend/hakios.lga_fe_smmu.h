/* SPDX-License-Identifier: MIT-0 */
/*
 * The SMMU in front of the memory writes of the Pixel 10's camera front end. It loses its state with the front end's
 * power, so it is off at every start, and what reaches memory then is one bit of it: with SMMU_GBPA.ABORT set nothing
 * does. lga_fe_smmu() only reads. lga_fe_smmu_pass() clears that bit, the one thing this driver ever writes there, and is
 * called only when the command line says so (lga_cam_smmu=1): physical addresses then reach memory as they are, and the
 * addresses the receiver is given are this driver's own (lga_fe_output_fits()).
 *
 * Plain C, tested as hakios.lga_fe.h says. Source: the Arm System MMU architecture, version 3 (IHI 0070), registers
 * SMMU_CR0, SMMU_CR0ACK and SMMU_GBPA; the place from the stock device tree. Not run on a phone.
 */
#ifndef _HAKIOS_LGA_FE_SMMU_H_
#define _HAKIOS_LGA_FE_SMMU_H_

#include "hakios.lga_fe.h"

#define LGA_SMMU_CR0            (LGA_FE_SMMU + 0x20u)   /* bit 0: it translates */
#define LGA_SMMU_CR0ACK         (LGA_FE_SMMU + 0x24u)
#define LGA_SMMU_GBPA           (LGA_FE_SMMU + 0x44u)
#define  LGA_SMMU_ABORT         (1u << 20)
#define  LGA_SMMU_UPDATE        (1u << 31)              /* a write is under way */

enum lga_fe_smmu { LGA_FE_SMMU_PASSES, LGA_FE_SMMU_REFUSES, LGA_FE_SMMU_TRANSLATES, LGA_FE_SMMU_SILENT };

static inline enum lga_fe_smmu
lga_fe_smmu(struct lga_fe *fe, uint32_t *gbpa)
{
	const uint32_t cr0 = fe->rd(fe->ctx, LGA_SMMU_CR0), ack = fe->rd(fe->ctx, LGA_SMMU_CR0ACK);
	*gbpa = fe->rd(fe->ctx, LGA_SMMU_GBPA);
	if (cr0 == ~0u && *gbpa == ~0u) {
		return LGA_FE_SMMU_SILENT;              /* no such register to be seen from here */
	}
	if (((cr0 | ack) & 1) != 0) {
		return LGA_FE_SMMU_TRANSLATES;
	}
	return (*gbpa & LGA_SMMU_ABORT) != 0 ? LGA_FE_SMMU_REFUSES : LGA_FE_SMMU_PASSES;
}

static inline const char *
lga_fe_smmu_pass(struct lga_fe *fe)
{
	uint32_t gbpa;
	if (lga_fe_smmu(fe, &gbpa) != LGA_FE_SMMU_REFUSES || !lga_fe_becomes(fe, LGA_SMMU_GBPA, LGA_SMMU_UPDATE, 0, 1)) {
		return "the cameras' SMMU is not in a state to be opened from";
	}
	fe->wr(fe->ctx, LGA_SMMU_GBPA, (gbpa & ~LGA_SMMU_ABORT) | LGA_SMMU_UPDATE);
	if (!lga_fe_becomes(fe, LGA_SMMU_GBPA, LGA_SMMU_UPDATE, 0, 1) || lga_fe_smmu(fe, &gbpa) != LGA_FE_SMMU_PASSES) {
		return "the cameras' SMMU did not open";
	}
	return NULL;
}

#endif /* _HAKIOS_LGA_FE_SMMU_H_ */
