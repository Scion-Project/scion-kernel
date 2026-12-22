/* SPDX-License-Identifier: MIT-0 */
#include "pvr_nir.h"
#include "pvr_back.h"
#include "pvr_nir_lower.h"
#include "pvr_nir_select.h"

#include <stdlib.h>

static void
pvr_nir_finish(struct pvr_nir *c, struct pvr_program *program)
{
	program->temps = c->ir.temps;
	program->shared_words = c->ir.shared_words;
	program->n_shared = c->ir.n_shared;
	program->shared = c->ir.shared;
	c->ir.shared = NULL;
	if (c->group.bank != PVR_BANK_NONE) {
		program->group_bytes = ALIGN_POT(PVR_GROUP_OWN + c->nir->info.shared_size, 16);
	}
}

bool
pvr_nir_compile(nir_shader *nir, struct pvr_program *program)
{
	struct pvr_nir c = { .nir = nir, .program = program };
	nir_function_impl *impl;

	memset(program, 0, sizeof(*program));
	if (nir->info.stage != MESA_SHADER_COMPUTE) {
		program->wrong = "only compute shaders so far";
		return false;
	}
	pvr_nir_lower(nir);
	impl = nir_shader_get_entrypoint(nir);
	pvr_ir_start(&c.ir);
	c.at = rzalloc_array(NULL, struct pvr_register *, impl->ssa_alloc);
	pvr_nir_flow(&c, impl);
	if (c.ir.shared_words > PVR_SHAREDS_MOST) {
		pvr_ir_stop(&c.ir, "more shared registers than there are");
	}
	if (pvr_back(&c.ir, &program->words, &program->count)) {
		pvr_nir_finish(&c, program);
	}
	program->wrong = c.ir.wrong;
	ralloc_free(c.at);
	pvr_ir_end(&c.ir);
	return program->wrong == NULL;
}

void
pvr_program_end(struct pvr_program *program)
{
	free(program->words);
	free(program->shared);
	memset(program, 0, sizeof(*program));
}
