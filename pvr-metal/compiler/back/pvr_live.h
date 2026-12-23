/* SPDX-License-Identifier: MIT-0 */
/* Which words of which values are read later on, at the start and the end of every block. */
#ifndef PVR_LIVE_H
#define PVR_LIVE_H

#include "pvr_ir.h"

struct pvr_live {
	uint32_t *first;                /* each value's first word in a set */
	unsigned words;                 /* of all values */
	unsigned room;                  /* 32-bit parts of a set */
	uint32_t *in, *out;             /* a set a block */
};

bool pvr_live_find(struct pvr_ir *ir, struct pvr_live *live);
void pvr_live_end(struct pvr_live *live);

static inline uint32_t *pvr_live_in(const struct pvr_live *live, uint32_t block) { return live->in + block * live->room; }
static inline uint32_t *pvr_live_out(const struct pvr_live *live, uint32_t block) { return live->out + block * live->room; }

static inline uint32_t
pvr_live_word(const struct pvr_live *live, uint32_t index)
{
	return live->first[pvr_ir_value_of(index)] + pvr_ir_word_of(index);
}

static inline bool pvr_live_has(const uint32_t *set, uint32_t word) { return (set[word / 32] >> word % 32 & 1u) != 0; }
static inline void pvr_live_add(uint32_t *set, uint32_t word) { set[word / 32] |= 1u << word % 32; }
static inline void pvr_live_drop(uint32_t *set, uint32_t word) { set[word / 32] &= ~(1u << word % 32); }

/* from behind an instruction to in front of it */
void pvr_live_step(const struct pvr_live *live, uint32_t *set, const struct pvr_instruction *in);

#endif /* PVR_LIVE_H */
