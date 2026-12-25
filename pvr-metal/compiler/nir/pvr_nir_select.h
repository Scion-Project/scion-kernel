/* SPDX-License-Identifier: MIT-0 */
/* What the parts of the compiler from NIR (pvr_nir_*.c) share. Not for others. */
#ifndef PVR_NIR_SELECT_H
#define PVR_NIR_SELECT_H

#include "pvr_nir.h"

#include "nir.h"

struct pvr_nir {
	struct pvr_ir ir;
	const nir_shader *nir;
	struct pvr_register **at;       /* by a def's index: where each of its 32-bit words is */

	uint32_t loop_end;              /* where those go on that leave the loop around this, or PVR_IR_NOWHERE */
	uint32_t none;                  /* where the next instances come back: the way when nobody goes on here */
	unsigned depth;                 /* ifs around this, inside the loop around it */
	struct pvr_register group;      /* where the group's own memory starts, from PVR_SHARED_GROUP_MEMORY on. Bank 0: not asked for */
	struct pvr_program *program;

	/* a fragment: its targets, enum pvr_order done already, and what goes with whether it is there */
	const struct pvr_fragment_state *fragment;
	uint32_t ordered;
	struct pvr_register depth_given, samples_given;
};

/* a float operand, and what is done to it on the way */
struct pvr_nir_float {
	struct pvr_register reg;
	enum pvr_float_format format;
	bool abs, neg;
};

/* a place in memory */
struct pvr_nir_place {
	struct pvr_register address;    /* two registers */
	struct pvr_register offset;     /* or PVR_NOWHERE */
	bool if_there;                  /* the condition is set when there is none: nothing is done then */
};

/* -- defs (pvr_nir_defs.c) -- */

/* the 32-bit words of one component, and of a whole def */
unsigned pvr_nir_words(const nir_def *def);
unsigned pvr_nir_all_words(const nir_def *def);
/* new registers for a def, all in a row; or those of the NIR register it goes to anyway */
struct pvr_register pvr_nir_make(struct pvr_nir *c, nir_def *def);
/* a def that is something there already, word by word */
void pvr_nir_same(struct pvr_nir *c, nir_def *def, const struct pvr_register *words);
struct pvr_register pvr_nir_word(struct pvr_nir *c, const nir_def *def, unsigned word);
static inline struct pvr_register pvr_nir_src(struct pvr_nir *c, nir_src src) { return pvr_nir_word(c, src.ssa, 0); }
struct pvr_register pvr_nir_alu_src(struct pvr_nir *c, const nir_alu_instr *alu, unsigned n);
/* words `first` to `first + words` of a def in registers that follow each other */
struct pvr_register pvr_nir_row(struct pvr_nir *c, const nir_def *def, unsigned first, unsigned words);
/* whether its registers can hold something else further down */
bool pvr_nir_can_change(const nir_def *def);

void pvr_nir_move(struct pvr_nir *c, struct pvr_register to, struct pvr_register from);

/* -- arithmetic -- */

bool pvr_nir_alu(struct pvr_nir *c, nir_alu_instr *alu);
/* each: false when the operation is not one of its own */
bool pvr_nir_alu_float(struct pvr_nir *c, nir_alu_instr *alu);
struct pvr_nir_float pvr_nir_float_src(struct pvr_nir *c, const nir_alu_instr *alu, unsigned n);
/* a float instruction with what is done to its operands */
struct pvr_instruction pvr_nir_float_with(struct pvr_instruction in, struct pvr_nir_float s0, struct pvr_nir_float s1, struct pvr_nir_float s2);
bool pvr_nir_alu_integer(struct pvr_nir *c, nir_alu_instr *alu, struct pvr_register to);
bool pvr_nir_alu_bits(struct pvr_nir *c, nir_alu_instr *alu, struct pvr_register to);
bool pvr_nir_alu_convert(struct pvr_nir *c, nir_alu_instr *alu, struct pvr_register to);

/* halves on the way into an instruction and out of it, or NULL (pvr_nir_half.c) */
const nir_alu_instr *pvr_nir_from_half(const nir_def *def);
nir_alu_instr *pvr_nir_for_half(const nir_alu_instr *alu);

/* -- comparisons (pvr_nir_compare.c) -- */

/* makes the condition out of a 32-bit boolean where instructions go now. Whether the condition set means that it is true */
bool pvr_nir_condition(struct pvr_nir *c, const nir_def *is);
bool pvr_nir_alu_compare(struct pvr_nir *c, nir_alu_instr *alu, struct pvr_register to);

/* -- everything else -- */

/* a block ends here: what it was doing is through before the next one starts */
void pvr_nir_new_block(struct pvr_nir *c);
void pvr_nir_from_shared(struct pvr_nir *c, nir_def *def, enum pvr_shared_kind kind, uint32_t index);
bool pvr_nir_intrinsic(struct pvr_nir *c, nir_intrinsic_instr *in);
bool pvr_nir_memory(struct pvr_nir *c, nir_intrinsic_instr *in);
/* an atomic at an address, or address and offset: where NIR has the operand, and whether it is an exchange that compares */
bool pvr_nir_atomic(struct pvr_nir *c, nir_intrinsic_instr *in, struct pvr_nir_place at, unsigned data, bool swap);

/* -- textures (pvr_nir_texture.c) -- */

bool pvr_nir_texture(struct pvr_nir *c, nir_tex_instr *tex);
/* false: not one of an image */
bool pvr_nir_image(struct pvr_nir *c, nir_intrinsic_instr *in);
void pvr_nir_flow(struct pvr_nir *c, nir_function_impl *impl);

#endif /* PVR_NIR_SELECT_H */
