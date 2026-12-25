/* SPDX-License-Identifier: MIT-0 */
#include "pvr_key.h"

#include "mesa/air_translate.h"

static void
pvr_key_begin(struct mesa_blake3 *b, const struct pvr_source *source)
{
	const uint32_t version[] = { PVR_CACHE_VERSION, sizeof(struct pvr_program), sizeof(struct pvr_shared), sizeof(struct pvr_facts),
		(uint32_t)pvr_source_stage(source) };

	_mesa_blake3_init(b);
	_mesa_blake3_update(b, "pvr-metal air", 14);
	_mesa_blake3_update(b, version, sizeof(version));
	if (source->function == NULL) {
		pvr_builtin_hash(b, &source->builtin);
		return;
	}
	mm_air_hash(b, source->function);
	mm_air_hash_linked(b, source->linked, source->n_linked);
}

void
pvr_key_kernel(blake3_hash key, const struct mm_air_function *function)
{
	struct mesa_blake3 b;

	pvr_key_begin(&b, &(struct pvr_source){ .function = function });
	_mesa_blake3_final(&b, key);
}

/* value by value: a structure has holes, and what is in those is nobody's */
void
pvr_key_fragment(blake3_hash key, const struct pvr_source *source, const struct mm_air_function *vertex, const struct pvr_fragment_state *state)
{
	struct mesa_blake3 b;

	pvr_key_begin(&b, source);
	if (vertex != NULL) {
		mm_air_hash_outputs(&b, vertex);
	}
	_mesa_blake3_update(&b, &state->samples_log2, sizeof(state->samples_log2));
	for (unsigned i = 0; i < PVR_TARGETS_MOST; i++) {
		const nir_lower_blend_rt *t = &state->target[i].blend;
		const uint32_t target[] = { t->format, state->target[i].at, t->colormask, t->rgb.func, t->rgb.src_factor, t->rgb.dst_factor,
			t->alpha.func, t->alpha.src_factor, t->alpha.dst_factor };

		_mesa_blake3_update(&b, target, sizeof(target));
	}
	_mesa_blake3_final(&b, key);
}

void
pvr_key_vertex(blake3_hash key, const struct pvr_source *source, const struct pvr_vertex_state *state)
{
	struct mesa_blake3 b;

	pvr_key_begin(&b, source);
	for (unsigned i = 0; i < PVR_ATTRIBUTES_MOST; i++) {
		const struct pvr_attribute *a = &state->attribute[i];
		const uint32_t attribute[] = { a->format, a->buffer, a->offset, a->stride, a->step, a->rate };

		_mesa_blake3_update(&b, attribute, sizeof(attribute));
	}
	for (unsigned i = 0; state->fragment != NULL && i < state->fragment->n_inputs; i++) {
		const struct pvr_input *in = &state->fragment->input[i];
		const uint32_t input[] = { in->kind, in->slot, in->parts };

		_mesa_blake3_update(&b, input, sizeof(input));
	}
	_mesa_blake3_final(&b, key);
}
