/* SPDX-License-Identifier: MIT-0 */
/* The parts of the simulator among themselves (pvr_sim.h is what others use). */
#ifndef PVR_SIM_PARTS_H
#define PVR_SIM_PARTS_H

#include "pvr_sim.h"

#include <stddef.h>
#include <string.h>

/* the first thing that is wrong is the one that is told */
bool pvr_sim_stop(struct pvr_sim *sim, const char *why);
/* the same for what a shader and not the compiler has done: true if it may (->open) */
bool pvr_sim_open(struct pvr_sim *sim, const char *why);

/* pvr_sim_registers.c: the bank and the number are what the instruction's fields say. false: stopped */
bool pvr_sim_get(struct pvr_sim *sim, uint32_t bank, uint32_t index, uint32_t *out);
/* the same when only the bits of `needed` are looked at: of some constants no more is known */
bool pvr_sim_get_bits(struct pvr_sim *sim, uint32_t bank, uint32_t index, uint32_t needed, uint32_t *out);
bool pvr_sim_put(struct pvr_sim *sim, uint32_t bank, uint32_t index, uint32_t value, enum pvr_sim_unit unit);
/* what a register holds, to change half of it; 0 when there is nothing yet */
bool pvr_sim_old(struct pvr_sim *sim, uint32_t bank, uint32_t index, uint32_t *out);
bool pvr_sim_get_pair(struct pvr_sim *sim, uint32_t bank, uint32_t index, uint64_t *out);
bool pvr_sim_set_predicate(struct pvr_sim *sim, bool value, bool by_float);
bool pvr_sim_predicate(struct pvr_sim *sim, bool for_float, bool *out);
void pvr_sim_wait(struct pvr_sim *sim, uint32_t fine, uint32_t sync);

/* pvr_sim_task.c: what is done once for all instances of a task, `at` moved on. false: stopped, sims[0].wrong */
bool pvr_sim_flow(struct pvr_sim *sims, unsigned n, const uint32_t *f, unsigned length, bool *ended);
bool pvr_sim_mask(struct pvr_sim *sims, unsigned n, const uint32_t *f);
/* the locals an instruction of all of them wrote, `was` being what they were */
bool pvr_sim_together(struct pvr_sim *sims, unsigned n, const struct pvr_instruction *in,
    const struct pvr_sim_register was[PVR_SIM_LOCALS]);

/* one instruction of each kind */
bool pvr_sim_float(struct pvr_sim *sim, const struct pvr_instruction *in);
bool pvr_sim_integer(struct pvr_sim *sim, const struct pvr_instruction *in);
bool pvr_sim_bits(struct pvr_sim *sim, const struct pvr_instruction *in);
bool pvr_sim_convert(struct pvr_sim *sim, const struct pvr_instruction *in);
bool pvr_sim_math(struct pvr_sim *sim, const struct pvr_instruction *in);
bool pvr_sim_memory(struct pvr_sim *sim, const struct pvr_instruction *in);
bool pvr_sim_texture(struct pvr_sim *sim, const struct pvr_instruction *in);
bool pvr_sim_texel(struct pvr_sim *sim, const struct pvr_instruction *in);

/* pvr_sim_graphics.c. A coefficient, and two registers at once, are kinds of a conversion and of a choice */
bool pvr_sim_varying(struct pvr_sim *sim, const struct pvr_instruction *in);
bool pvr_sim_plane(struct pvr_sim *sim, const struct pvr_instruction *in);
bool pvr_sim_pair(struct pvr_sim *sim, const struct pvr_instruction *in);
bool pvr_sim_result(struct pvr_sim *sim, const struct pvr_instruction *in);
bool pvr_sim_color(struct pvr_sim *sim, const struct pvr_instruction *in);
bool pvr_sim_color_load(struct pvr_sim *sim, const struct pvr_instruction *in);
/* before an instruction that looks at the pixels around: `slope` of all */
bool pvr_sim_quads(struct pvr_sim *sims, unsigned n, const struct pvr_instruction *in);
/* at the end */
bool pvr_sim_all_given(struct pvr_sim *sim);

/* pvr_sim_pack.c: four registers made into a texel's words, as an image's pack word says, and how many */
bool pvr_sim_pack(struct pvr_sim *sim, uint32_t how, const uint32_t from[4], uint32_t to[4], uint32_t *words);

static inline float
pvr_sim_as_float(uint32_t bits)
{
	float f;

	memcpy(&f, &bits, sizeof(f));
	return f;
}

static inline uint32_t
pvr_sim_as_bits(float f)
{
	uint32_t bits;

	memcpy(&bits, &f, sizeof(bits));
	return bits;
}

/* pvr_sim_half.c */
float pvr_sim_from_half(uint16_t half);
uint16_t pvr_sim_to_half(float f);

#endif /* PVR_SIM_PARTS_H */
