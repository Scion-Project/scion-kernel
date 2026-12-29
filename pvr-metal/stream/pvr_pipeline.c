/* SPDX-License-Identifier: MIT-0 */
#include "pvr_pipeline.h"

#include "hakios.pvr_scratch.h"

#include <string.h>

#define PVR_SHADER_ALIGN        64u
#define PVR_TABLES_ALIGN        16u

/* -- a shader -- */

enum pvr_result
pvr_shader_place(struct pvr_shader *shader, const struct pvr_program *program, struct pvr_rooms *rooms, struct pvr_say *say)
{
	const uint32_t loads = (program->shared_words + PVR_LOAD_REGISTERS - 1) / PVR_LOAD_REGISTERS;
	struct pvr_need need = { 0 };
	uint32_t code[PVR_SHARED_CODE_WORDS];
	enum pvr_result result;
	uint64_t gpu;

	if (program->words == NULL || program->count == 0) {
		return pvr_no(say, program->wrong != NULL ? program->wrong : "there is no shader");
	}
	if (program->shared_words > PVR_SHAREDS_MOST) {
		return pvr_no(say, "more shared registers than there are");
	}
	if (program->scratch_bytes > PVR71_SCRATCH_MOST) {
		return pvr_no(say, "more scratch than an instance can have");
	}
	pvr_need(&need, PVR_ROOM_SHADERS, program->count * 4, PVR_SHADER_ALIGN);
	pvr_need(&need, PVR_ROOM_GENERAL, program->table_bytes, PVR_TABLES_ALIGN);
	pvr_need(&need, PVR_ROOM_PROGRAMS, loads * 4, PVR_PDS_ALIGN);
	if ((result = pvr_rooms_have(rooms, &need, say)) != PVR_OK) {
		return result;
	}
	*shader = (struct pvr_shader){ .program = program, .shared_loads = loads, .scratch = pvr_scratch(program->scratch_bytes) };
	gpu = pvr_room_put(rooms, PVR_ROOM_SHADERS, program->words, program->count, PVR_SHADER_ALIGN);
	shader->code = pvr_room_offset(PVR_ROOM_SHADERS, gpu);
	if (program->table_bytes != 0) {
		memcpy(pvr_room_take(rooms, PVR_ROOM_GENERAL, program->table_bytes, PVR_TABLES_ALIGN, &shader->tables), program->tables,
		    program->table_bytes);
	}
	if (loads != 0) {
		gpu = pvr_room_put(rooms, PVR_ROOM_PROGRAMS, code, pvr_shared_code(code, loads), PVR_PDS_ALIGN);
		shader->shared_code = pvr_room_offset(PVR_ROOM_PROGRAMS, gpu);
	}
	return PVR_OK;
}

void
pvr_shared_need(struct pvr_need *need, const struct pvr_shader *shader)
{
	if (shader->shared_loads != 0) {
		pvr_need(need, PVR_ROOM_GENERAL, shader->program->shared_words * 4, 16);
		pvr_need(need, PVR_ROOM_PROGRAMS, pvr_shared_data_words(shader->shared_loads) * 4, PVR_PDS_ALIGN);
	}
}

uint32_t
pvr_shared_split(struct pvr_load *load, uint64_t gpu, uint32_t first, uint32_t end)
{
	uint32_t n = 0;

	for (; first < end; first += PVR_LOAD_REGISTERS) {
		load[n++] = (struct pvr_load){ gpu + first * 4, first, end - first < PVR_LOAD_REGISTERS ? end - first : PVR_LOAD_REGISTERS };
	}
	return n;
}

uint32_t
pvr_shared_put(struct pvr_rooms *rooms, const struct pvr_shader *shader, const uint32_t *word)
{
	const uint32_t n = shader->program->shared_words;
	struct pvr_load load[PVR_LOADS_MOST];
	uint32_t data[PVR_SHARED_DATA_WORDS];

	pvr_shared_split(load, pvr_room_put(rooms, PVR_ROOM_GENERAL, word, n, 16), 0, n);
	return pvr_room_offset(PVR_ROOM_PROGRAMS,
	    pvr_room_put(rooms, PVR_ROOM_PROGRAMS, data, pvr_shared_data(data, load, shader->shared_loads), PVR_PDS_ALIGN));
}

/* -- a pipeline -- */

/* One step makes up to four words, and does not ask whose they are: words of the same kind that lie behind the last step's, in the
 * vertex and among the coefficients, are part of it. A shader with sixty floats of their own needs this, for a step for each would
 * be more than a fragment's record can say. */
static unsigned
pvr_pipeline_step(struct pvr_iterate *step, unsigned n, const struct pvr_iterate *next)
{
	struct pvr_iterate *last = n != 0 ? &step[n - 1] : NULL;
	const bool varies = next->what == PVR_COEFFICIENT_SMOOTH || next->what == PVR_COEFFICIENT_LINEAR || next->what == PVR_COEFFICIENT_FLAT;

	if (last != NULL && varies && last->what == next->what && last->from + last->count == next->from && last->to + last->count == next->to &&
	    last->count + next->count <= 4) {
		last->count += next->count;
		return n;
	}
	if (n < PVR_ITERATES_MOST) {
		step[n] = *next;
	}
	return n + 1;
}

/* how a fragment's coefficients are made: the vertex shader was compiled to give them in this order */
static enum pvr_result
pvr_pipeline_iterates(struct pvr_iterate step[PVR_ITERATES_MOST], unsigned *steps, const struct pvr_program *vertex,
    const struct pvr_program *fragment, struct pvr_say *say)
{
	static const enum pvr_coefficient what[] = {
		[PVR_INPUT_OVER_W] = PVR_COEFFICIENT_OVER_W, [PVR_INPUT_SMOOTH] = PVR_COEFFICIENT_SMOOTH,
		[PVR_INPUT_LINEAR] = PVR_COEFFICIENT_LINEAR, [PVR_INPUT_FLAT] = PVR_COEFFICIENT_FLAT,
		[PVR_INPUT_POINT] = PVR_COEFFICIENT_POINT, [PVR_INPUT_PRIMITIVE] = PVR_COEFFICIENT_PRIMITIVE,
		[PVR_INPUT_DEPTH] = PVR_COEFFICIENT_DEPTH,
	};

	for (unsigned i = 0; i < fragment->fragment.n_inputs; i++) {
		const struct pvr_input *in = &fragment->fragment.input[i];
		const struct pvr_output *out = NULL;
		struct pvr_iterate next = { .what = what[in->kind], .count = in->parts, .to = in->at };

		if (in->kind != PVR_INPUT_SMOOTH && in->kind != PVR_INPUT_LINEAR && in->kind != PVR_INPUT_FLAT) {
			*steps = pvr_pipeline_step(step, *steps, &next);
			continue;
		}
		for (unsigned k = 0; k < vertex->vertex.n_outputs; k++) {
			if (vertex->vertex.output[k].slot == in->slot) {
				out = &vertex->vertex.output[k];
			}
		}
		if (out == NULL || out->parts < in->parts || out->at < PVR_POSITION_WORDS) {
			return pvr_no(say, "the vertex shader was not made for this fragment shader");
		}
		next.from = out->at - PVR_POSITION_WORDS;
		*steps = pvr_pipeline_step(step, *steps, &next);
	}
	return *steps <= PVR_ITERATES_MOST ? PVR_OK : pvr_no(say, "a fragment shader with more inputs than its record can say");
}

static enum pvr_result
pvr_pipeline_look(const struct pvr_pipeline_state *state, struct pvr_say *say)
{
	const struct pvr_vertex_program *v = &state->vertex->program->vertex;

	if (v->gives_viewport || v->gives_layer) {
		return pvr_no(say, "a vertex shader that says which viewport or layer");
	}
	if (v->words < PVR_VDM_OUTPUTS_FEWEST || v->words > PVR_VDM_OUTPUTS_MOST) {
		return pvr_no(say, "a vertex shader that gives more than the core can take");
	}
	if (state->samples_log2 > 3) {
		return pvr_no(say, "more than eight samples");
	}
	return PVR_OK;
}

/* data and code, one behind the other; where the data is */
static uint32_t
pvr_piece_put(struct pvr_rooms *rooms, const uint32_t *w, const struct pvr_piece *piece)
{
	return pvr_room_offset(PVR_ROOM_PROGRAMS, pvr_room_put(rooms, PVR_ROOM_PROGRAMS, w, piece->words, PVR_PDS_ALIGN));
}

enum pvr_result
pvr_pipeline_make(struct pvr_pipeline *pipeline, const struct pvr_pipeline_state *state, struct pvr_rooms *rooms, struct pvr_say *say)
{
	const struct pvr_program *vertex = state->vertex->program, *fragment = state->fragment->program;
	const bool many = state->samples_log2 != 0;
	uint32_t w[PVR_ITERATES_WORDS], record[PVR_RECORD_WORDS];
	struct pvr_iterate step[PVR_ITERATES_MOST];
	struct pvr_record r = { 0 };
	struct pvr_need need = { 0 };
	struct pvr_piece piece;
	enum pvr_result result;
	unsigned steps = 0;
	uint64_t gpu;

	if ((result = pvr_pipeline_look(state, say)) != PVR_OK ||
	    (result = pvr_pipeline_iterates(step, &steps, vertex, fragment, say)) != PVR_OK) {
		return result;
	}
	pvr_need(&need, PVR_ROOM_PROGRAMS, PVR_VERTEX_PIECE_WORDS * 4, PVR_PDS_ALIGN);
	pvr_need(&need, PVR_ROOM_PROGRAMS, PVR_FRAGMENT_PIECE_WORDS * 4, PVR_PDS_ALIGN);
	pvr_need(&need, PVR_ROOM_PROGRAMS, sizeof(w), PVR_PDS_ALIGN);
	pvr_need(&need, PVR_ROOM_RECORDS, sizeof(record), PVR_RECORD_BYTES);
	if ((result = pvr_rooms_have(rooms, &need, say)) != PVR_OK) {
		return result;
	}
	*pipeline = (struct pvr_pipeline){ .vertex = state->vertex, .fragment = state->fragment, .samples_log2 = state->samples_log2,
		.nothing = state->nothing };

	piece = pvr_vertex_piece(w, state->vertex->code, vertex->temps, vertex->vertex.bases);
	pipeline->vertex_data = pvr_piece_put(rooms, w, &piece);
	pipeline->vertex_data_words = piece.data_words;
	pipeline->vertex_code = pipeline->vertex_data + pvr_piece_code(&piece) * 4;

	/* what a sample has already is its own: a shader that reads it runs for each */
	piece = pvr_fragment_piece(w, state->fragment->code, fragment->temps, many && (fragment->fragment.reads_pixel || fragment->fragment.each_sample));
	r.launch = pvr_piece_put(rooms, w, &piece);
	r.shared_code = state->fragment->shared_code;
	r.shared_data_words = pvr_shared_data_words(state->fragment->shared_loads);
	r.shared_registers = fragment->shared_words;
	if (steps != 0) {
		piece = pvr_iterate_piece(w, step, steps);
		r.iterate = pvr_piece_put(rooms, w, &piece);
		r.iterate_data_words = piece.data_words;
	}
	r.coefficients = fragment->fragment.coefficients;
	r.vertex_shares = vertex->shared_words != 0;
	r.decides = fragment->fragment.gives_result;
	r.many = many;
	pvr_record_make(record, &r);
	gpu = pvr_room_put(rooms, PVR_ROOM_RECORDS, record, PVR_RECORD_WORDS, PVR_RECORD_BYTES);
	pipeline->record = pvr_room_offset(PVR_ROOM_RECORDS, gpu) / PVR_RECORD_BYTES;
	return PVR_OK;
}
