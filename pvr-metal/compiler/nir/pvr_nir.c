/* SPDX-License-Identifier: MIT-0 */
#include "pvr_nir.h"
#include "pvr_back.h"
#include "pvr_nir_lower.h"
#include "pvr_nir_select.h"
#include "pvr_stage.h"

#include <stdlib.h>

/* arrays of constants, where the shader still looks at one: the rest of them became numbers on the way */
static void
pvr_nir_tables(const nir_shader *nir, struct pvr_program *program)
{
	for (unsigned i = 0; i < program->n_shared; i++) {
		if (program->shared[i].kind == PVR_SHARED_TABLES) {
			program->table_bytes = nir->constant_data_size;
			program->tables = malloc(program->table_bytes);
			memcpy(program->tables, nir->constant_data, program->table_bytes);
			return;
		}
	}
}

static void
pvr_nir_finish(struct pvr_nir *c, struct pvr_program *program)
{
	program->temps = c->ir.temps;
	program->shared_words = c->ir.shared_words;
	program->n_shared = c->ir.n_shared;
	program->shared = c->ir.shared;
	program->scratch_bytes = c->ir.scratch_bytes;
	c->ir.shared = NULL;
	pvr_nir_tables(c->nir, program);
	if (c->group.bank != PVR_BANK_NONE) {
		program->group_bytes = ALIGN_POT(PVR_GROUP_OWN + c->nir->info.shared_size, 16);
	}
}

/* `fragment`: NULL for any other shader */
static bool
pvr_nir_make_program(nir_shader *nir, const struct pvr_fragment_state *fragment, struct pvr_program *program)
{
	struct pvr_nir c = { .nir = nir, .program = program, .fragment = fragment };
	nir_function_impl *impl;

	program->wrong = pvr_nir_lower(nir);
	if (program->wrong != NULL) {
		return false;
	}
	impl = nir_shader_get_entrypoint(nir);
	pvr_ir_start(&c.ir);
	c.ir.scratch_bytes = ALIGN_POT(nir->scratch_size, 4);
	c.at = rzalloc_array(NULL, struct pvr_register *, impl->ssa_alloc);
	pvr_nir_flow(&c, impl);
	if (pvr_back(&c.ir, &program->words, &program->count)) {
		pvr_nir_finish(&c, program);
	}
	program->wrong = c.ir.wrong;
	ralloc_free(c.at);
	pvr_ir_end(&c.ir);
	return program->wrong == NULL;
}

static bool
pvr_nir_start(const nir_shader *nir, mesa_shader_stage stage, struct pvr_program *program)
{
	memset(program, 0, sizeof(*program));
	program->wrong = nir->info.stage == stage ? NULL : "a shader for something else";
	return program->wrong == NULL;
}

bool
pvr_nir_compile(nir_shader *nir, struct pvr_program *program)
{
	return pvr_nir_start(nir, MESA_SHADER_COMPUTE, program) && pvr_nir_make_program(nir, NULL, program);
}

bool
pvr_nir_compile_vertex(nir_shader *nir, const struct pvr_vertex_state *state, struct pvr_program *program)
{
	return pvr_nir_start(nir, MESA_SHADER_VERTEX, program) && pvr_vertex_lower(nir, state, &program->vertex, &program->wrong) &&
	    pvr_nir_make_program(nir, NULL, program);
}

bool
pvr_nir_compile_fragment(nir_shader *nir, const struct pvr_fragment_state *state, struct pvr_program *program)
{
	return pvr_nir_start(nir, MESA_SHADER_FRAGMENT, program) && pvr_fragment_lower(nir, state, &program->fragment, &program->wrong) &&
	    pvr_nir_make_program(nir, state, program);
}

void
pvr_program_end(struct pvr_program *program)
{
	free(program->words);
	free(program->shared);
	free(program->tables);
	memset(program, 0, sizeof(*program));
}
