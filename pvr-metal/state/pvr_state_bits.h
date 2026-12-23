/* SPDX-License-Identifier: MIT-0 */
/* Numbers put into the words of a state, across the end of a word too. */
#ifndef PVR_STATE_BITS_H
#define PVR_STATE_BITS_H

#include <stdint.h>

/* the words have to be 0 there before */
static inline void
pvr_state_put(uint32_t *word, unsigned bit, unsigned width, uint32_t value)
{
	uint64_t v = (value & ((1ull << width) - 1u)) << bit % 32u;

	word[bit / 32u] |= (uint32_t)v;
	if (bit % 32u + width > 32u) {
		word[bit / 32u + 1u] |= (uint32_t)(v >> 32);
	}
}

#endif /* PVR_STATE_BITS_H */
