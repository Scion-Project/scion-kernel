/* SPDX-License-Identifier: MIT-0 */
#include "pvr_tiny.h"

#include "isa/pvr_make.h"
#include "pvr_program.h"

/* a shader while it is made */
struct pvr_tiny {
	uint32_t *words;
	uint32_t n;
};

static uint32_t
pvr_tiny_put(struct pvr_tiny *s, struct pvr_instruction in)
{
	const uint32_t at = s->n;

	s->n += pvr_isa_encode(&in, &s->words[at]);
	return at;
}

static struct pvr_instruction
pvr_tiny_timed(struct pvr_instruction in, enum pvr_issue issue, uint32_t wait_sync)
{
	in.field[PVR_ISSUE] = issue;
	in.field[PVR_WAIT_SYNC] = wait_sync;
	return in;
}

static void
pvr_tiny_end(struct pvr_tiny *s, uint32_t wait_sync)
{
	pvr_tiny_put(s, pvr_tiny_timed(pvr_make_flow(PVR_FLOW_END), PVR_ISSUE_NONE, wait_sync));
}

uint32_t
pvr_tiny_nothing(uint32_t w[PVR_TINY_WORDS])
{
	struct pvr_tiny s = { .words = w };

	pvr_tiny_end(&s, 0);
	return s.n;
}

uint32_t
pvr_tiny_group(uint32_t w[PVR_TINY_WORDS], uint32_t memory, uint32_t bytes)
{
	const struct pvr_register number = pvr_register(PVR_BANK_LOCAL, 0), offset = pvr_register(PVR_BANK_TEMP, 3);
	struct pvr_tiny s = { .words = w };
	struct pvr_instruction in;

	/* 128 groups a cluster at most: byte 2 of the constant 1 is 128 */
	in = pvr_make_integer(PVR_INTEGER_MAD, PVR_TYPE_U32, number, pvr_register(PVR_BANK_CONSTANT, 1),
	    pvr_register(PVR_BANK_SPECIAL, PVR_SPECIAL_GROUP), pvr_register(PVR_BANK_SPECIAL, PVR_SPECIAL_CLUSTER));
	in.field[PVR_S0_TYPE] = PVR_TYPE_U8;
	in.field[PVR_S0_PART] = 2;
	pvr_tiny_put(&s, pvr_tiny_timed(in, PVR_ISSUE_SYNC0, 0));
	in = pvr_make_integer(PVR_INTEGER_MUL, PVR_TYPE_U32, offset, pvr_register(PVR_BANK_SHARED, bytes), PVR_ZERO, number);
	pvr_tiny_put(&s, pvr_tiny_timed(in, PVR_ISSUE_SYNC1, 1));
	in = pvr_make_store(3, pvr_register(PVR_BANK_INPUT, 0), pvr_register(PVR_BANK_SHARED, memory), offset);
	pvr_tiny_put(&s, pvr_tiny_timed(in, PVR_ISSUE_SYNC0, 2));
	pvr_tiny_end(&s, 1);
	return s.n;
}

/* -- caches -- */

/* the first says which of the two ways the flush goes; two addresses it names come behind the fourth */
const uint32_t pvr_tiny_flush_shared[PVR_TINY_FLUSH_SHAREDS] = { [0] = 1, [7] = 0x8000 };

#define PVR_TINY_WRITE_BACK    2u      /* PVR_OP of PVR_MEMORY, only here */
#define PVR_TINY_SETTLE        8u      /* ... what is stored near that address is there before it is through */

static struct pvr_instruction
pvr_tiny_settle(uint32_t address, enum pvr_issue issue, uint32_t wait_fine)
{
	struct pvr_instruction in = pvr_make_load(1, PVR_NOWHERE, pvr_register(PVR_BANK_SHARED, address), PVR_NOWHERE);

	in.field[PVR_OP] = PVR_TINY_SETTLE;
	in.field[PVR_ROWS] = 1;
	in.field[PVR_BYTES] = 1;
	in.field[PVR_STRIDE_BANK] = PVR_BANK_NONE;
	in.field[PVR_STRIDE] = 0;
	in.field[PVR_X30] = 1;
	in.field[PVR_COHERENT] = 1;
	in.field[PVR_ISSUE] = issue;
	in.field[PVR_WAIT_FINE] = wait_fine;
	return in;
}

static void
pvr_tiny_flush_way(struct pvr_tiny *s, bool far)
{
	struct pvr_instruction in = pvr_make_fence();

	in.field[PVR_OP] = PVR_TINY_WRITE_BACK;
	in.field[PVR_COHERENT] = far;
	in.field[PVR_X30] = far;
	in.field[PVR_ISSUE] = PVR_ISSUE_FINE0;
	in.field[PVR_WAIT_FINE] = 1;
	pvr_tiny_put(s, in);
	pvr_tiny_put(s, pvr_tiny_settle(4, PVR_ISSUE_FINE1, 2));
	pvr_tiny_put(s, pvr_tiny_settle(6, PVR_ISSUE_FINE2, 4));
}

/* an asking branch is two words long, the other one: whoever comes to it goes */
static void
pvr_tiny_branch_to(uint32_t w[PVR_TINY_WORDS], uint32_t from, uint32_t to, enum pvr_when_branch when, uint32_t wait_sync)
{
	const struct pvr_instruction in = pvr_tiny_timed(pvr_make_branch(when, (int32_t)(to - from)), PVR_ISSUE_NONE, wait_sync);

	pvr_isa_encode(&in, &w[from]);
}

uint32_t
pvr_tiny_flush(uint32_t w[PVR_TINY_WORDS])
{
	struct pvr_tiny s = { .words = w };
	struct pvr_instruction in;
	uint32_t ask, over;

	/* the stock driver's flush asks the same: the first shared register, or what the core has at 3, whose meaning is not known */
	in = pvr_make_logic(PVR_LOGIC_A | PVR_LOGIC_B, PVR_NOWHERE, pvr_register(PVR_BANK_SHARED, 0), pvr_register(PVR_BANK_SPECIAL, 3), PVR_ZERO);
	in.field[PVR_PRED] = 1;
	in.field[PVR_X30] = 1;
	in.field[PVR_X31] = 1;
	pvr_tiny_put(&s, pvr_tiny_timed(in, PVR_ISSUE_SYNC0, 0));
	ask = pvr_tiny_put(&s, pvr_make_branch(PVR_BRANCH_IF_CLEAR, 1));
	pvr_tiny_flush_way(&s, true);
	over = pvr_tiny_put(&s, pvr_make_branch(PVR_BRANCH_ALWAYS, 1));
	pvr_tiny_branch_to(w, ask, s.n, PVR_BRANCH_IF_CLEAR, 1);
	pvr_tiny_flush_way(&s, false);
	pvr_tiny_branch_to(w, over, s.n, PVR_BRANCH_ALWAYS, 0);
	pvr_tiny_end(&s, 0);
	return s.n;
}
